#include "pch.h"

#include "Engine/UI/Screen/UIOffscreenScreensSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/UI/Animation/UIAnimationPlayer.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Screen/UIScreenDocuments.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    namespace
    {
        struct UIOffscreenScreensSubsystemInternal
        {
            static constexpr float32 kClearColorRed   = 0.06f; ///< 오프스크린 화면의 바탕색
            static constexpr float32 kClearColorGreen = 0.07f;
            static constexpr float32 kClearColorBlue  = 0.09f;

            /** @brief 핸들 @p handle 의 화면 항목입니다(없으면 nullptr). 상수 목록이면 상수 포인터다. */
            template <typename TList>
            static auto findEntry( TList& list, UIScreenHandle handle )
            {
                return VectorUtil::findIf( list, [handle]( const UIOffscreenScreen& offscreen )
                { return offscreen._screen->getHandle() == handle; } );
            }
        };
    } // namespace

    UIOffscreenScreensSubsystem::UIOffscreenScreensSubsystem()
        : _listOffscreen{}
        , _pUI{ nullptr }
        , _updateSubscription{}
    {
    }

    UIOffscreenScreensSubsystem::~UIOffscreenScreensSubsystem() = default;

    SubsystemInitResult UIOffscreenScreensSubsystem::initializeSubsystem()
    {
        _pUI                = &engine::EngineScopeUtil::getSubsystem<UISubsystem>();
        _updateSubscription = _pUI->onUpdateAfterLayout().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UIOffscreenScreensSubsystem::update, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void UIOffscreenScreensSubsystem::shutdownSubsystem()
    {
        _updateSubscription.reset();
        for ( const UIOffscreenScreen& offscreen : _listOffscreen )
        {
            _pUI->getScreenDocuments().unregisterExternalScreen( *offscreen._screen );
        }
        _listOffscreen.clear(); // 종료 누수 보고는 이 서브시스템의 소멸보다 먼저다 — 화면 트리와 그리기 목록을 지금 놓는다
        _pUI = nullptr;
    }

    span<const utf8* const> UIOffscreenScreensSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { UISubsystem::kSubsystemName };
        return kArrDependency;
    }

    UIScreenHandle UIOffscreenScreensSubsystem::open( string_view documentPath, string_view targetPath )
    {
        unique_ptr<UIScreen> screen = _pUI->getScreenDocuments().createScreen( documentPath );
        if ( screen == nullptr )
            return kInvalidUIScreenHandle; // 오류는 문서 생성 단계가 남겼다
        // 애니메이션은 등록만 됐다 — 스택 밖 화면은 `Open` 을 틀지 않아 문서 값 그대로다(미리보기가 고른 것만 튼다).
        _pUI->getScreenDocuments().registerExternalScreen( *screen ); // 문서 · 시트 다시 읽기, 위젯 겉모습 · 테마 바뀜을 스택 화면과 같은 길로 받는다
        UIOffscreenScreen& offscreen = _listOffscreen.emplace_back();
        offscreen._screen            = std::move( screen );
        offscreen._targetPath        = hashed_string( targetPath );
        return offscreen._screen->getHandle();
    }

    void UIOffscreenScreensSubsystem::remove( UIScreenHandle handle )
    {
        const UIOffscreenScreen* pOffscreen = UIOffscreenScreensSubsystemInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen != nullptr )
            _pUI->getScreenDocuments().unregisterExternalScreen( *pOffscreen->_screen );
        VectorUtil::removeIf( _listOffscreen, [handle]( const UIOffscreenScreen& offscreen )
        { return offscreen._screen->getHandle() == handle; } );
    }

    UIScreen* UIOffscreenScreensSubsystem::findScreen( UIScreenHandle handle ) const
    {
        const UIOffscreenScreen* pOffscreen = UIOffscreenScreensSubsystemInternal::findEntry( _listOffscreen, handle );
        return pOffscreen != nullptr ? pOffscreen->_screen.get() : nullptr;
    }

    void UIOffscreenScreensSubsystem::setView( UIScreenHandle handle, const UIViewport& viewport, float32 textScale, const hashed_string& theme )
    {
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensSubsystemInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen == nullptr )
            return;
        UIOffscreenScreen& offscreen = *pOffscreen;
        offscreen._viewport          = viewport;
        offscreen._textScale         = textScale > 0.0f ? textScale : 1.0f;
        // 테마는 이 화면에만 건다(게임 UI 의 테마는 그대로다). 화면 태그(`screen` · `orientation`)도 이 화면의 뷰포트로 정해 이 화면의 문서 변형에만 건다
        // — 게임 UI 와 같은 규칙(`UIScaleSettings::makeScreenTags`)이고 엔진 태그는 그대로다.
        UIScreenDocuments& documents = _pUI->getScreenDocuments();
        (void)documents.setThemeOverride( *offscreen._screen, theme );
        const optional<AssetTagSet> screenTags = _pUI->getScaleSettings().makeScreenTags( viewport );
        if ( screenTags.has_value() )
            (void)documents.setAssetTagOverride( *offscreen._screen, *screenTags );
    }

    void UIOffscreenScreensSubsystem::setLocalization( UIScreenHandle handle, const LocalizationSubsystem* pLocalization )
    {
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensSubsystemInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen == nullptr )
            return;
        pOffscreen->_pLocalization = pLocalization;
        // 문화권이나 그 텍스트가 바뀌었다 — 텍스트 위젯이 글을 다시 해석하고, 흐름 방향(RTL)이 바뀔 수 있으므로 루트부터 다시 맞춘다.
        WidgetTree&     tree = pOffscreen->_screen->getTree();
        vector<Widget*> listWidget;
        tree.collectWidgetsInDocumentOrder( listWidget );
        for ( Widget* pWidget : listWidget )
        {
            pWidget->onTextRevisionChanged();
        }
        UILayoutPass::invalidateAllLayout( tree );
    }

    void UIOffscreenScreensSubsystem::setTargetPath( UIScreenHandle handle, const hashed_string& targetPath )
    {
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensSubsystemInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen == nullptr )
            return;
        pOffscreen->_targetPath = targetPath;
        pOffscreen->_output.bumpRevision(); // 새 대상은 내용을 처음부터 받아야 한다
    }

    void UIOffscreenScreensSubsystem::setNavigationMode( UIScreenHandle handle, bool bNavigationMode )
    {
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensSubsystemInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen == nullptr || pOffscreen->_bNavigationMode == bNavigationMode )
            return;
        pOffscreen->_bNavigationMode = bNavigationMode;
        // `:focus-visible` 은 입력 방식을 따르므로 포커스 위젯의 스타일을 다시 맞춘다(게임 UI 의 `UIInputRouter::setInputMode` 와 같다).
        WidgetTree& tree     = pOffscreen->_screen->getTree();
        Widget*     pFocused = tree.findWidgetByID( tree.getFocusedWidget() );
        if ( pFocused != nullptr )
            pFocused->invalidate( WidgetDirty::Style );
    }

    void UIOffscreenScreensSubsystem::updateAnimations( float32 deltaSeconds )
    {
        for ( UIOffscreenScreen& offscreen : _listOffscreen )
        {
            UIAnimationPlayer& player = offscreen._screen->getAnimationPlayer();
            if ( player.isAnyPlaying() )
                player.update( deltaSeconds );
        }
    }

    void UIOffscreenScreensSubsystem::update( RealSeconds unscaledDeltaTime )
    {
        if ( _listOffscreen.empty() )
            return;
        updateAnimations( unscaledDeltaTime.count() );
        paintScreens( _pUI->makeLayoutContext(), _pUI->makePaintContext() );
    }

    void UIOffscreenScreensSubsystem::paintScreens( const UILayoutContext& baseLayout, const UIPaintContext& basePaint )
    {
        for ( UIOffscreenScreen& offscreen : _listOffscreen )
        {
            const UIViewport& viewport = offscreen._viewport;
            if ( viewport._physicalSize._x <= 0.0f || viewport._physicalSize._y <= 0.0f )
                continue;
            UIScreen&   screen = *offscreen._screen;
            WidgetTree& tree   = screen.getTree();
            if ( screen.findStyleResolver() != nullptr )
                (void)UIStylePass::update( tree, *screen.findStyleResolver(), offscreen._bNavigationMode );
            // 미리보기는 애니메이션 단계를 돌지 않으므로, 방금 시작한 스타일 전환을 끝 값으로 바로 맞춘다(옛 값에 멈추지 않게).
            (void)UIStyleTransitionState::update( tree, MathUtil::kMaxFloat );
            // 화면 UI 와 같은 컨텍스트에서 이 화면의 뷰포트와 글자 배율만 바꿔 쓴다(배율이나 글자 배율이 바뀌면 루트부터 다시 측정한다. 트리가 지난 값을 보관하기 때문이다).
            UILayoutContext layout = baseLayout;
            layout._viewportSize   = viewport._size;
            layout._safeInsets     = viewport._safeInsets;
            layout._uiScale        = viewport._uiScale;
            layout._textScale      = offscreen._textScale;
            UIPaintContext paint   = basePaint;
            paint._uiScale         = viewport._uiScale;
            paint._textScale       = offscreen._textScale;
            if ( offscreen._pLocalization != nullptr )
            {
                // 이 화면만 다른 문화권(다른 언어 · 의사 문화권)으로 본다 — 글 해석, 텍스트 버전, 흐름 방향을 그 문화권으로 건다.
                const uint32 textRevision = offscreen._pLocalization->getTextRevision();
                layout._pLocalization     = offscreen._pLocalization;
                layout._textRevision      = textRevision;
                layout._cultureDirection  = UILayoutPass::getCultureDirection( offscreen._pLocalization );
                paint._pLocalization      = offscreen._pLocalization;
                paint._textRevision       = textRevision;
            }
            const uint32 measuredCount = UILayoutPass::update( tree, layout );
            offscreen._output.paintTree( tree, measuredCount, paint, viewport._physicalSize );
        }
    }

    void UIOffscreenScreensSubsystem::appendCanvases( vector<CanvasTargetDrawList>& inoutListTarget ) const
    {
        // 오프스크린 화면(에디터 미리보기)은 불투명 바탕으로 지운다(ImGui 이미지가 알파를 섞지 않게 하기 위해서다).
        for ( const UIOffscreenScreen& offscreen : _listOffscreen )
        {
            if ( offscreen._viewport._physicalSize._x <= 0.0f || offscreen._viewport._physicalSize._y <= 0.0f )
                continue;
            CanvasTargetDrawList& target = inoutListTarget.emplace_back();
            target._targetPath           = offscreen._targetPath;
            target._pList                = offscreen._output.getSharedCanvas(); // 칠할 때 대상 크기를 이 뷰포트로 정했다(`beginPaint`)
            target._clearColor           = float4{ UIOffscreenScreensSubsystemInternal::kClearColorRed, UIOffscreenScreensSubsystemInternal::kClearColorGreen, UIOffscreenScreensSubsystemInternal::kClearColorBlue, 1.0f };
            target._contentRevision      = offscreen._output.getRevision();
        }
    }

    // 화면 스택 밖 화면(에디터 UI 미리보기) — UI 갱신의 레이아웃 뒤 칸에 건다.
    SW_ENGINE_SUBSYSTEM_SLOT( UIOffscreenScreensSubsystem );
    SW_ENGINE_SUBSYSTEM( UIOffscreenScreensSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
