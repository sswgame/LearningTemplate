#include "pch.h"

#include "Dev/Tools/Client/DevOverlay/DevOverlayScreensSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasOverlays.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Screen/UIScreenDocuments.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    namespace
    {
        /** @brief 캔버스 겹치기 순서입니다. 디버그 드로우(순서 0)보다 먼저라 그 선 · 글자가 개발 화면 위에 놓인다. */
        constexpr int32 kDevScreensOrder = -10;

        /** @brief 캔버스 겹치기: 개발 화면을 개발 겹치기 층에 칠한다. */
        void paintDevScreens( const CanvasOverlayContext& /*context*/, CanvasOverlayTarget& target )
        {
            const DevOverlayScreensSubsystem* const pScreens = engine::EngineScopeUtil::findSubsystem<DevOverlayScreensSubsystem>();
            if ( pScreens != nullptr )
                pScreens->paint( target );
        }
    } // namespace

    SW_CANVAS_OVERLAY( DevScreens, "DevScreens", kDevScreensOrder, CanvasOverlayLayer::DevOverlay, &paintDevScreens );

    DevOverlayOwnedScreen::DevOverlayOwnedScreen( DevOverlayScreensSubsystem& owner, Subscription release, uint64 key ) noexcept
        : _release{ std::move( release ) }
        , _pOwner{ &owner }
        , _key{ key }
    {
    }

    UIScreen* DevOverlayOwnedScreen::find() const
    {
        return _release.isActive() ? _pOwner->findScreen( _key ) : nullptr;
    }

    DevOverlayScreensSubsystem::DevOverlayScreensSubsystem( UISubsystem& ui )
        : _pUI{ &ui }
        , _listScreen{}
        , _updateSubscription{}
        , _listTickScratch{}
        , _screenSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &DevOverlayScreensSubsystem::releaseScreen, this ) }
    {
    }

    DevOverlayScreensSubsystem::~DevOverlayScreensSubsystem() = default;

    SubsystemInitResult DevOverlayScreensSubsystem::initializeSubsystem()
    {
        // 화면 틱(`onTick`)이 씬 · 화면 스택을 건드릴 수 있어 그리기를 띄우기 전 칸에 건다.
        _updateSubscription = _pUI->onUpdateAfterScreens().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &DevOverlayScreensSubsystem::update, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void DevOverlayScreensSubsystem::shutdownSubsystem()
    {
        _updateSubscription.reset();
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            _pUI->getScreenDocuments().unregisterExternalScreen( *screen );
        }
        _screenSubscriptionTarget.detachAll(); // 소유 값이 서브시스템보다 오래 살 수 있다 — 구독을 무효로 만들어 이후 `find` 가 nullptr 이고 소멸이 아무것도 하지 않게 한다
        _listScreen.clear();                   // 종료 누수 보고는 이 서브시스템의 소멸보다 먼저다 — 화면 트리를 지금 놓는다
        _pUI = nullptr;
    }

    span<const utf8* const> DevOverlayScreensSubsystem::getSubsystemDependencies() const
    {
        // 화면의 스타일 세트 · 레이아웃 · 칠하기 컨텍스트가 UI 에서 온다 — 화면을 문서 묶음에서 떼려면 UI 가 살아 있어야 한다.
        static constexpr const utf8* kArrDependency[] = { UISubsystem::kSubsystemName };
        return kArrDependency;
    }

    DevOverlayOwnedScreen DevOverlayScreensSubsystem::open( unique_ptr<UIScreen> screen )
    {
        if ( screen == nullptr || _pUI == nullptr )
            return DevOverlayOwnedScreen{};
        UIScreenDocuments& documents = _pUI->getScreenDocuments();
        documents.getThemes().rebuildStyleResolver( *screen ); // `UISubsystem::pushScreen` 과 같은 길이다
        documents.registerExternalScreen( *screen );           // 테마 · 시트 바뀜을 스택 화면과 같은 길로 받는다. 핸들이 없는 화면에는 핸들도 낸다
        const uint64 key = screen->getHandle().getValue();
        _listScreen.push_back( std::move( screen ) );
        return DevOverlayOwnedScreen{ *this, _screenSubscriptionTarget.makeSubscription( key ), key };
    }

    void DevOverlayScreensSubsystem::paint( CanvasOverlayTarget& target ) const
    {
        if ( _listScreen.empty() || _pUI->isOnScreenSuppressed() )
            return;
        const UIPaintContext paintContext = _pUI->makePaintContext();
        CanvasDrawList&      canvas       = target.getOrCreateDrawList();
        CanvasPainter        painter( canvas, paintContext._uiScale );
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            (void)UIPaintContext::paint( screen->getTree(), paintContext, painter, canvas );
        }
        // shortcut: 내용 번호를 "모른다"(0)로 올려 화면이 떠 있는 동안 개발 겹치기 구간을 프레임마다 다시 올린다(`CanvasQuadBuffer::upload` 는 번호 0 인 구간을 늘 올린다).
        // 개발 도구가 떠 있을 때만 드는 비용이다. 측정에서 거슬리면 `CanvasOverlayTarget` 에 내용 번호 칸을 더해 `UICanvasOutput` 처럼 지난 목록과 견준다.
        target.markContentChanged();
    }

    void DevOverlayScreensSubsystem::update( RealSeconds unscaledDeltaTime )
    {
        if ( _listScreen.empty() )
            return;
        const float32         deltaSeconds = unscaledDeltaTime.count();
        const UILayoutContext layout       = _pUI->makeLayoutContext();
        // 틱이 개발 화면을 열고 지울 수 있다(자기 자신 · 앞선 화면 포함) — 열쇠를 먼저 모으고 화면마다 틱 뒤에 다시 찾는다(스택의 `UISubsystem::updateScreens` 와 같다).
        _listTickScratch.clear();
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            _listTickScratch.push_back( screen->getHandle().getValue() );
        }
        for ( const uint64 key : _listTickScratch )
        {
            UIScreen* pScreen = findScreen( key );
            if ( pScreen == nullptr )
                continue;
            pScreen->onTick( deltaSeconds );
            pScreen = findScreen( key ); // 틱이 이 화면을 지웠을 수 있다
            if ( pScreen == nullptr )
                continue;
            UIScreen&   screen = *pScreen;
            WidgetTree& tree   = screen.getTree();
            (void)UIStyleTransitionState::update( tree, deltaSeconds );
            if ( screen.findStyleResolver() != nullptr )
                (void)UIStylePass::update( tree, *screen.findStyleResolver(), false ); // 입력을 받지 않아 탐색 방식(`:focus-visible`)이 아니다
            (void)UILayoutPass::update( tree, layout );
        }
    }

    void DevOverlayScreensSubsystem::releaseScreen( uint64 key )
    {
        UIScreen* const pScreen = findScreen( key );
        if ( pScreen == nullptr )
            return; // 서브시스템이 이미 화면을 지웠다
        _pUI->getScreenDocuments().unregisterExternalScreen( *pScreen );
        (void)VectorUtil::removeIf( _listScreen, [pScreen]( const unique_ptr<UIScreen>& screen )
        { return screen.get() == pScreen; } );
    }

    UIScreen* DevOverlayScreensSubsystem::findScreen( uint64 key ) const
    {
        const unique_ptr<UIScreen>* pScreen = VectorUtil::findIf( _listScreen, [key]( const unique_ptr<UIScreen>& screen )
        { return screen->getHandle().getValue() == key; } );
        return pScreen != nullptr ? pScreen->get() : nullptr;
    }
} // namespace sw
