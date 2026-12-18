#include "pch.h"

#include "Engine/UI/Screen/UIOffscreenScreensSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/UI/Animation/UIAnimationPlayer.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Screen/UIScreenDocuments.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    namespace
    {
        struct UIOffscreenScreensInternal
        {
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
        , _pThemes{ nullptr }
        , _updateSubscription{}
        , _documentReloadedSubscription{}
        , _styleSheetReloadedSubscription{}
        , _widgetSkinChangedSubscription{}
        , _themeChangedSubscription{}
    {
    }

    UIOffscreenScreensSubsystem::~UIOffscreenScreensSubsystem() = default;

    SubsystemInitResult UIOffscreenScreensSubsystem::initializeSubsystem()
    {
        _pUI                                = &engine::getSubsystem<UISubsystem>();
        _pThemes                            = &engine::getSubsystem<UIThemeSubsystem>();
        _updateSubscription                 = _pUI->onUpdateAfterPaint().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UIOffscreenScreensSubsystem::update, this ) );
        UIDocumentCacheSubsystem& documents = engine::getSubsystem<UIDocumentCacheSubsystem>();
        _documentReloadedSubscription       = documents.onDocumentReloaded().add( SW_DELEGATE_METHOD( UIAssetReloadedDelegate, &UIOffscreenScreensSubsystem::onDocumentReloaded, this ) );
        _styleSheetReloadedSubscription     = documents.onStyleSheetReloaded().add( SW_DELEGATE_METHOD( UIAssetReloadedDelegate, &UIOffscreenScreensSubsystem::onStyleSheetReloaded, this ) );
        _widgetSkinChangedSubscription      = engine::getSubsystem<UIWidgetSkinSubsystem>().onSkinChanged().add( SW_DELEGATE_METHOD( Delegate<void()>, &UIOffscreenScreensSubsystem::onWidgetSkinChanged, this ) );
        _themeChangedSubscription           = _pThemes->onThemeChanged().add( SW_DELEGATE_METHOD( Delegate<void()>, &UIOffscreenScreensSubsystem::onThemeChanged, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void UIOffscreenScreensSubsystem::shutdownSubsystem()
    {
        _themeChangedSubscription.reset();
        _widgetSkinChangedSubscription.reset();
        _styleSheetReloadedSubscription.reset();
        _documentReloadedSubscription.reset();
        _updateSubscription.reset();
        _listOffscreen.clear(); // 종료 누수 보고는 이 서브시스템의 소멸보다 먼저다 — 화면 트리와 그리기 목록을 지금 놓는다
        _pThemes = nullptr;
        _pUI     = nullptr;
    }

    span<const utf8* const> UIOffscreenScreensSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { UISubsystem::kSubsystemName, UIThemeSubsystem::kSubsystemName, UIDocumentCacheSubsystem::kSubsystemName, UIWidgetSkinSubsystem::kSubsystemName };
        return kArrDependency;
    }

    UIScreenHandle UIOffscreenScreensSubsystem::open( string_view documentPath, string_view targetPath )
    {
        unique_ptr<UIScreen> screen = _pUI->getScreenDocuments().createScreen( documentPath );
        if ( screen == nullptr )
            return kInvalidUIScreenHandle; // 오류는 문서 생성 단계가 남겼다
        // 애니메이션은 등록만 됐다 — 스택 밖 화면은 `Open` 을 틀지 않아 문서 값 그대로다(미리보기가 고른 것만 튼다).
        UIOffscreenScreen& offscreen = _listOffscreen.emplace_back();
        offscreen._screen            = std::move( screen );
        offscreen._targetPath        = hashed_string( targetPath );
        return offscreen._screen->getHandle();
    }

    void UIOffscreenScreensSubsystem::remove( UIScreenHandle handle )
    {
        VectorUtil::removeIf( _listOffscreen, [handle]( const UIOffscreenScreen& offscreen )
        { return offscreen._screen->getHandle() == handle; } );
    }

    UIScreen* UIOffscreenScreensSubsystem::findScreen( UIScreenHandle handle ) const
    {
        const UIOffscreenScreen* pOffscreen = UIOffscreenScreensInternal::findEntry( _listOffscreen, handle );
        return pOffscreen != nullptr ? pOffscreen->_screen.get() : nullptr;
    }

    void UIOffscreenScreensSubsystem::setView( UIScreenHandle handle, const UIViewport& viewport, float32 textScale, const hashed_string& theme )
    {
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen == nullptr )
            return;
        UIOffscreenScreen& offscreen = *pOffscreen;
        offscreen._viewport          = viewport;
        offscreen._textScale         = textScale > 0.0f ? textScale : 1.0f;
        const bool bThemeChanged     = offscreen._theme != theme;
        offscreen._theme             = theme;
        // 화면 태그(`screen` · `orientation`)는 이 화면의 뷰포트로 정해 이 화면의 문서 변형에만 건다 — 게임 UI 와 같은 규칙(`UIScaleSettings::makeScreenTags`)이고 엔진 태그는 그대로다.
        const optional<AssetTagSet> screenTags = _pUI->getScaleSettings().makeScreenTags( viewport );
        const bool                  bRebuilt   = screenTags.has_value() && _pUI->getScreenDocuments().setAssetTagOverride( *offscreen._screen, *screenTags );
        // 다시 지었으면(지금 테마로 맞췄다) 또는 테마가 바뀌었으면 그 화면의 스타일 시트만 이 화면의 테마로 다시 적용한다(게임 UI 의 테마는 그대로다).
        if ( bRebuilt || bThemeChanged )
            _pThemes->rebuildStyleResolver( *offscreen._screen, theme );
    }

    void UIOffscreenScreensSubsystem::setLocalization( UIScreenHandle handle, const LocalizationSubsystem* pLocalization )
    {
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensInternal::findEntry( _listOffscreen, handle );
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
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen == nullptr )
            return;
        pOffscreen->_targetPath = targetPath;
        ++pOffscreen->_revision; // 새 대상은 내용을 처음부터 받아야 한다
    }

    void UIOffscreenScreensSubsystem::setNavigationMode( UIScreenHandle handle, bool bNavigationMode )
    {
        UIOffscreenScreen* const pOffscreen = UIOffscreenScreensInternal::findEntry( _listOffscreen, handle );
        if ( pOffscreen == nullptr || pOffscreen->_bNavigationMode == bNavigationMode )
            return;
        pOffscreen->_bNavigationMode = bNavigationMode;
        // `:focus-visible` 은 입력 방식을 따르므로 포커스 위젯의 스타일을 다시 맞춘다(게임 UI 의 `UIInputRouter::setInputMode` 와 같다).
        WidgetTree& tree     = pOffscreen->_screen->getTree();
        Widget*     pFocused = tree.findWidgetByID( tree.getFocusedWidget() );
        if ( pFocused != nullptr )
            pFocused->invalidate( WidgetDirty::kStyle );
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

    void UIOffscreenScreensSubsystem::onDocumentReloaded( string_view documentPath )
    {
        uint32 rebuiltCount = 0;
        for ( UIOffscreenScreen& offscreen : _listOffscreen )
        {
            UIScreen& screen = *offscreen._screen;
            if ( _pUI->getScreenDocuments().isDocumentUsing( screen, documentPath ) && _pUI->getScreenDocuments().rebuildScreen( screen ) )
            {
                _pThemes->rebuildStyleResolver( screen, offscreen._theme ); // 다시 짓기는 지금 테마로 맞췄다 — 이 화면의 테마로 되돌린다
                ++rebuiltCount;
            }
        }
        if ( rebuiltCount > 0 )
            SW_LOG_INFO_ID( "UIOffscreenScreensSubsystem.ReloadedOffscreenScreen", "[UI] Reloaded %# offscreen screen(s) for %#", rebuiltCount, documentPath );
    }

    void UIOffscreenScreensSubsystem::onStyleSheetReloaded( string_view sheetPath )
    {
        for ( UIOffscreenScreen& offscreen : _listOffscreen )
        {
            const UIStyleResolver* pStyleResolver = offscreen._screen->getStyleResolver();
            if ( pStyleResolver == nullptr )
                continue;
            bool bUses = false;
            for ( const shared_ptr<const UIStyleSheetAsset>& sheet : pStyleResolver->getSheets() )
            {
                bUses = bUses || ( sheet != nullptr && sheet->_path == sheetPath );
            }
            if ( bUses )
                _pThemes->rebuildStyleResolver( *offscreen._screen, offscreen._theme );
        }
    }

    void UIOffscreenScreensSubsystem::onWidgetSkinChanged()
    {
        for ( UIOffscreenScreen& offscreen : _listOffscreen )
        {
            if ( _pUI->getScreenDocuments().rebuildScreen( *offscreen._screen ) )
                _pThemes->rebuildStyleResolver( *offscreen._screen, offscreen._theme ); // 다시 짓기는 지금 테마로 맞췄다 — 이 화면의 테마로 되돌린다
        }
    }

    void UIOffscreenScreensSubsystem::onThemeChanged()
    {
        for ( UIOffscreenScreen& offscreen : _listOffscreen )
        {
            _pThemes->rebuildStyleResolver( *offscreen._screen, offscreen._theme );
        }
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
            if ( screen.getStyleResolver() != nullptr )
                (void)UIStylePass::update( tree, *screen.getStyleResolver(), offscreen._bNavigationMode );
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
            (void)UILayoutPass::update( tree, layout );
            offscreen._scratch.clear();
            offscreen._scratch._targetSize = viewport._physicalSize;
            CanvasPainter painter( offscreen._scratch, viewport._uiScale );
            (void)UIPaintContext::paint( tree, paint, painter, offscreen._scratch );
            if ( offscreen._scratch.isSameContent( offscreen._canvas ) )
                continue;
            std::swap( offscreen._canvas, offscreen._scratch );
            ++offscreen._revision;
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
            target._list                 = offscreen._canvas;
            target._list._targetSize     = offscreen._viewport._physicalSize;
            target._clearColor           = float4{ 0.06f, 0.07f, 0.09f, 1.0f };
            target._contentRevision      = offscreen._revision;
        }
    }
} // namespace sw

namespace sw
{
    // 화면 스택 밖 화면(에디터 UI 미리보기) — UI 갱신의 그리기 뒤 칸에 건다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( UIOffscreenScreensSubsystem, HostOnly, Process, Startup, (), SW_ENGINE_DEFAULT_FACTORY( UIOffscreenScreensSubsystem ) );
} // namespace sw
