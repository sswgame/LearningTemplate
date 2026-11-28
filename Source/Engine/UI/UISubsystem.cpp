#include "pch.h"

#include "Engine/UI/UISubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Foundation/DeterministicRunSubsystem.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Presentation/UIViewModel.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Serialization/Compose/AssetTags.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/GlyphAtlas.h"
#include "Engine/Text/GlyphCache.h"
#include "Engine/Text/TextLayoutEngine.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Binding/UIBindingConverterRegistrySubsystem.h"
#include "Engine/UI/Binding/UIBindingSet.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Layout/ScrollPanel.h"
#include "Engine/UI/Menu/PauseMenuScreen.h"
#include "Engine/UI/Overlay/UISubtitleSubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenSwitches.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleSet.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/Style/UIStyleSheetCacheSubsystem.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"
#include "Engine/UserSettings/UserSettingsVariables.h"

/** @brief UI 안전 영역 비율입니다(정의와 설명은 `UIScale.cpp`). */
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_uiSafeZone );

// UILayoutDump — 이 파일만 쓴다(한 파일 전용 도우미는 따로 헤더를 두지 않는다)
namespace sw
{
    class WidgetTree;

    /**
     * @struct UILayoutDump
     * @brief 트리를 문서 순서로 한 줄씩 씁니다. 한 줄의 형식은 `<깊이 × 공백 둘><이름> <x> <y> <w> <h>` 이며, 소수 둘째 자리까지 쓰고 렌더 변환 전의 레이아웃 사각형입니다.
     * @details 이름이 없는 위젯은 리플렉션 타입 이름을 쓴다. Collapsed 위젯은 `<이름> collapsed` 한 줄이고 자식은 쓰지 않는다.
     */
    struct UILayoutDump
    {
        /**
         * @brief 덤프 텍스트를 만듭니다.
         * @param physicalScale 곱할 배율입니다. 1 이면 UI 단위이고, UI 배율을 넘기면 물리 픽셀 사각형입니다.
         */
        static string makeDump( const WidgetTree& tree, float32 physicalScale = 1.0f );
    };
} // namespace sw

namespace sw
{
    namespace
    {
        void appendWidget( const Widget& widget, uint32 depth, float32 physicalScale, string& inoutText )
        {
            for ( uint32 level = 0; level < depth; ++level )
            {
                inoutText += "  ";
            }
            const TypeInfo* pType = widget.getTypeInfo();
            const utf8*     pName = widget.getName().empty() == false ? widget.getName().c_str() : ( pType != nullptr ? pType->_name.c_str() : "Widget" );
            inoutText += pName;
            if ( widget.getVisibility() == WidgetVisibility::Collapsed )
            {
                inoutText += " collapsed\n";
                return;
            }
            const WidgetGeometry&                   geometry = widget.getGeometry();
            fixed_string<constant::buffer::kMax128> line{};
            formatstring( line.data(), line.capacity(), " %.2f %.2f %.2f %.2f\n", geometry._position._x * physicalScale, geometry._position._y * physicalScale,
                          geometry._size._x * physicalScale, geometry._size._y * physicalScale );
            inoutText += line.c_str();

            for ( const unique_ptr<Widget>& child : widget.getChildren() )
            {
                appendWidget( *child, depth + 1, physicalScale, inoutText );
            }
        }
    } // namespace
} // namespace sw

namespace sw
{
    string UILayoutDump::makeDump( const WidgetTree& tree, float32 physicalScale )
    {
        string text;
        if ( tree.getRoot() != nullptr )
            appendWidget( *tree.getRoot(), 0, physicalScale, text );
        return text;
    }
} // namespace sw

namespace sw
{
    /// 한 프레임에 새 글리프를 만드는 데 쓸 시간(마이크로초, 0=제한 없음)입니다. 글리프 하나가 2 ms 안팎이라(한글, FreeType sdf) 4 ms 면 두 개 안팎이 프레임마다 나옵니다.
    /// 예산이 차면 나머지 글리프는 다음 프레임에 그립니다(`GlyphCache::getOrCreateGlyph`, 글리프 래스터화 히치 G2).
    SW_GLOBAL_VARIABLE( int32, gv_uiGlyphRasterBudgetMicros, 4000, "프레임당 새 글리프 래스터화 시간 예산(마이크로초, 0=제한 없음) — 넘으면 글리프가 다음 프레임에 나타난다" );

    namespace
    {
        struct UISystemInternal
        {
            /** @brief 그리기 순서의 앞뒤를 비교합니다. 레이어가 먼저이고, 같은 레이어면 쌓인 순서입니다. */
            static bool isDrawnBefore( const UIScreen& lhs, const UIScreen& rhs )
            {
                if ( lhs.getDesc()._layer != rhs.getDesc()._layer )
                    return static_cast<uint8>( lhs.getDesc()._layer ) < static_cast<uint8>( rhs.getDesc()._layer );
                return false; // 같은 레이어면 뒤에 올린 것이 위이므로, 끼워 넣을 위치는 같은 레이어의 끝이다
            }

            /** @brief vtable 이 범위 안에 있는 화면이나 위젯이 하나라도 있으면 true 입니다. */
            /** @brief @p pType 이 @p moduleName 의 타입이면 true 입니다. */
            static bool isTypeOfModule( const TypeInfo* pType, string_view moduleName )
            {
                return pType != nullptr && string_view( pType->_moduleName.c_str() ) == moduleName;
            }

            /** @brief 화면 클래스나 그 트리의 위젯 가운데 @p moduleName 의 타입이 있으면 true 입니다. */
            static bool usesTypeOfModule( const UIScreen& screen, string_view moduleName )
            {
                if ( isTypeOfModule( screen.getTypeInfo(), moduleName ) )
                    return true;
                vector<Widget*> listWidget;
                screen.getTree().collectWidgetsInDocumentOrder( listWidget );
                for ( const Widget* pWidget : listWidget )
                {
                    if ( isTypeOfModule( pWidget->getTypeInfo(), moduleName ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    UIEngineDocuments UIEngineDocuments::makeFromDefaultAssets( const EngineDefaultAssets& assets )
    {
        UIEngineDocuments documents;
        documents._optionsMenu          = assets._uiOptionsMenu.get();
        documents._optionsRowBool       = assets._uiOptionsRowBool.get();
        documents._optionsRowInt        = assets._uiOptionsRowInt.get();
        documents._optionsRowFloat      = assets._uiOptionsRowFloat.get();
        documents._optionsRowEnum       = assets._uiOptionsRowEnum.get();
        documents._optionsRowEnumPad    = assets._uiOptionsRowEnumPad.get();
        documents._optionsRowKeyBinding = assets._uiOptionsRowKeyBinding.get();
        documents._optionsRowString     = assets._uiOptionsRowString.get();
        documents._settingsConfirm      = assets._uiSettingsConfirm.get();
        documents._settingsUnsaved      = assets._uiSettingsUnsaved.get();
        documents._confirmDialog        = assets._uiConfirmDialog.get();
        documents._screenFade           = assets._uiScreenFade.get();
        documents._objectiveMarker      = assets._uiObjectiveMarker.get();
        documents._quantityDialog       = assets._uiQuantityDialog.get();
        documents._mainMenu             = assets._uiMainMenu.get();
        documents._keyRebind            = assets._uiKeyRebind.get();
        documents._notifications        = assets._uiNotifications.get();
        documents._notificationEntry    = assets._uiNotificationEntry.get();
        documents._subtitles            = assets._uiSubtitles.get();
        documents._tooltip              = assets._uiTooltip.get();
        documents._debugHUD             = assets._uiDebugHUD.get();
        return documents;
    }

    UISubsystem::UISubsystem()
        : _inputCaptureQuery{ *this }
        , _layerVisibility{ *this }
        , _engineUIDriver{ *this }
        , _listScreen{}
        , _pDocumentCache{ nullptr }
        , _pStyleSheetCache{ nullptr }
        , _documentReloadedSubscription{}
        , _styleSheetReloadedSubscription{}
        , _widgetSkinChangedSubscription{}
        , _pThemes{ nullptr }
        , _themeChangedSubscription{}
        , _listReopenDocument{}
        , _onUpdateBeforeScreens{}
        , _onUpdateAfterScreens{}
        , _onUpdateBeforeLayout{}
        , _onUpdateAfterPaint{}
        , _onPointerProcessed{}
        , _actionGlyphs{}
        , _input{}
        , _pFontSubsystem{ nullptr }
        , _pLocalization{ nullptr }
        , _pUserSettings{ nullptr }
        , _textLayout{}
        , _scaleSettings{}
        , _viewport{}
        , _screenTags{}
        , _paintState{}
        , _activeScreen{ kInvalidUIScreenHandle }
        , _listTickScratch{}
        , _listSwitchScreen{}
        , _engineDocuments{}
        , _optionsMenuDocument{}
        , _pauseMenuDocument{}
        , _nextScreenHandle{ 1 }
        , _nextPushOrder{ 0 }
        , _textRevision{ 0 }
        , _converterRevision{ 0 }
        , _glyphRevision{ 0 }
        , _glyphBindingRevision{ 0 }
        , _glyphStyle{ InputGlyphStyle::KeyboardMouse }
        , _bPendingClose{ SW_FALSE }
        , _bTextRevisionKnown{ SW_FALSE }
        , _bGlyphStyleKnown{ SW_FALSE }
        , _bOnScreenSuppressed{ SW_FALSE }
        , _pauseRequest{}
        , _screenCloseSubscriptions{ make_unique<SubscriptionList<>>( SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &UISubsystem::releaseOwnedScreen, this ) ) }
        , _layerHideSubscriptions{ make_unique<SubscriptionList<>>( SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &UISubsystem::releaseLayerHideRequest, this ) ) }
    {
    }

    UISubsystem::~UISubsystem()
    {
        shutdown();
    }

    bool UISubsystem::initialize( InputSubsystem& inputManager, FontSubsystem* pFontSubsystem, const AssetID& assetID )
    {
        _pFontSubsystem                 = pFontSubsystem;
        _actionGlyphs._pInput           = &inputManager;
        _actionGlyphs._pUIInputMap      = nullptr;
        _pDocumentCache                 = &engine::getSubsystem<UIDocumentCacheSubsystem>();
        _pStyleSheetCache               = &engine::getSubsystem<UIStyleSheetCacheSubsystem>();
        _documentReloadedSubscription   = _pDocumentCache->onReloaded().add( SW_DELEGATE_METHOD( UIAssetReloadedDelegate, &UISubsystem::onDocumentReloaded, this ) );
        _styleSheetReloadedSubscription = _pStyleSheetCache->onReloaded().add( SW_DELEGATE_METHOD( UIAssetReloadedDelegate, &UISubsystem::onStyleSheetReloaded, this ) );
        _widgetSkinChangedSubscription  = engine::getSubsystem<UIWidgetSkinSubsystem>().onSkinChanged().add( SW_DELEGATE_METHOD( Delegate<void()>, &UISubsystem::onWidgetSkinChanged, this ) );
        _pThemes                        = &engine::getSubsystem<UIThemeSubsystem>();
        _themeChangedSubscription       = _pThemes->onThemeChanged().add( SW_DELEGATE_METHOD( Delegate<void()>, &UISubsystem::onThemeChanged, this ) );
        _textLayout                     = pFontSubsystem != nullptr ? make_unique<TextLayoutEngine>( *pFontSubsystem ) : nullptr;
        if ( _input.initialize( inputManager, assetID ) == false )
            return false; // 오류는 UIInputRouter::initialize 가 남겼다
        _actionGlyphs._pUIInputMap = _input.getUIInputMap();
        _input.syncInputLayers( getActiveScreen(), _pauseMenuDocument.empty() == false );
        return true;
    }

    void UISubsystem::shutdown()
    {
        _listSwitchScreen.clear();
        _input.getFocusManager().clearFocus();
        while ( _listScreen.empty() == false )
        {
            destroyScreenAt( static_cast<uint32>( _listScreen.size() ) - 1 );
        }
        _bPendingClose = SW_FALSE;
        _listReopenDocument.clear();
        _documentReloadedSubscription.reset();
        _styleSheetReloadedSubscription.reset();
        _widgetSkinChangedSubscription.reset();
        _themeChangedSubscription.reset();
        refreshActiveScreen();
        _input.shutdown();
        _paintState.releasePaintScratch(); // 종료 누수 보고는 이 시스템의 소멸보다 먼저다 — 기동 뒤 자란 스크래치를 지금 놓는다
        _textLayout.reset();
        _pFontSubsystem = nullptr;
    }

    span<const utf8* const> UISubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { FontSubsystem::kSubsystemName, InputSubsystem::kSubsystemName, PackEngineSettingsSubsystem::kSubsystemName,
                                                          UserSettingsSubsystem::kSubsystemName, UIBindingConverterRegistrySubsystem::kSubsystemName,
                                                          UIDocumentCacheSubsystem::kSubsystemName, UIStyleSheetCacheSubsystem::kSubsystemName, UIThemeSubsystem::kSubsystemName, UIWidgetSkinSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult UISubsystem::initializeSubsystem()
    {
        // UI 배율 규칙 — 팩 설정(`<Engine _uiScaleSettings>`)이 덮어쓰면 그것, 아니면 엔진 기본(engine/ui/uiscale.xml). 모르는 키는 기동 오류다.
        const EngineDefaultAssets& defaultAssets = engine::getSubsystem<EngineDefaultAssets>();
        const PackEngineSettings&  packSettings  = engine::getSubsystem<PackEngineSettings>();
        UIScaleSettings            scaleSettings{};
        if ( scaleSettings.loadFromAsset( AssetID{ PackEngineSettings::resolve( packSettings._uiScaleSettings, defaultAssets._uiScaleSettings ) } ) == false )
            return SubsystemInitResult::Failed;
        setScaleSettings( scaleSettings );
        // UI 행동 맵(탐색 · 확인 · 뒤로)을 못 읽으면 메뉴를 패드로 다룰 수 없다 — 데이터 오류라 기동 실패다.
        if ( initialize( engine::getSubsystem<InputSubsystem>(), &engine::getSubsystem<FontSubsystem>(), AssetID{ defaultAssets._uiInputMap.get() } ) == false )
            return SubsystemInitResult::Failed;
        // 문화권 · 설정 출처는 기동 때 한 번 받아 든다(언리얼 `InitializeDependency`) — 프레임마다 전역 표로 물러나 찾지 않는다.
        UserSettingsSubsystem& userSettings = engine::getSubsystem<UserSettingsSubsystem>();
        setLocalization( &engine::getSubsystem<LocalizationSubsystem>() );
        setUserSettings( &userSettings );
        // UI 행동(일시정지 · 확인 · 뒤로 …)도 키 바인딩 설정의 대상이다 — 사용자 파일의 UI 키를 지금 넣고, 옵션 메뉴가 바꿀 수 있게 한다.
        if ( InputMap* pUIInputMap = _input.getUIInputMap(); pUIInputMap != nullptr )
            _uiKeyBindingRegistration = userSettings.addKeyBindingInputMap( *pUIInputMap );
        // 엔진 UI 문서(행 견본 · 확인 창 · 알림 · 자막 · 디버그 HUD)는 엔진 기본 에셋 표가 기준이다.
        // 엔진 기본 메뉴(옵션 · 일시정지) — 팩 설정이 문서를 덮어쓴다. 일시정지 메뉴는 게임이 켤 때만.
        setEngineDocuments( UIEngineDocuments::makeFromDefaultAssets( defaultAssets ) );
        setOptionsMenuDocument( PackEngineSettings::resolve( packSettings._uiOptionsMenu, defaultAssets._uiOptionsMenu ) );
        if ( packSettings._bUIPauseMenu )
            setPauseMenuDocument( PackEngineSettings::resolve( packSettings._uiPauseMenu, defaultAssets._uiPauseMenu ) );
        // 모듈을 내리기 전에 그 모듈 타입의 화면을 닫는다(타입의 모듈 이름으로 고른다 — 코드 주소가 아니다).
        _moduleUnloadingSubscription = engine::getSubsystem<TypeRegistry>().subscribeModuleUnloading(
            SW_DELEGATE_METHOD( TypeRegistry::ModuleUnloadingDelegate, &UISubsystem::onModuleUnloadingNotification, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void UISubsystem::shutdownSubsystem()
    {
        _moduleUnloadingSubscription.reset();
        _uiKeyBindingRegistration.reset();
        shutdown();
        _pDocumentCache   = nullptr;
        _pStyleSheetCache = nullptr;
        _pThemes          = nullptr;
        setLocalization( nullptr );
        setUserSettings( nullptr );
    }

    void UISubsystem::processInput( const RealSeconds unscaledDeltaTime )
    {
        const float32         deltaSeconds = unscaledDeltaTime.count();
        const ScopedMemoryTag uiMemoryTag{ MemoryTag::UI };
        if ( _input.getInputManager() == nullptr )
            return;
        _input.update( deltaSeconds );
        UIInputMode mode = _input.getInputMode();
        if ( _input.pollInputMode( mode ) )
            setInputMode( mode );
        if ( _bOnScreenSuppressed == SW_FALSE )
        {
            _input.processPointer( _listScreen, _viewport );
            _onPointerProcessed.broadcast( unscaledDeltaTime ); // World 위젯 광선(위젯 컴포넌트 서비스)
        }
        // 액션: 화면이 없으면 일시정지 메뉴를 먼저 연다. 활성 화면은 여기서 한 번 정하며, 방금 연 메뉴는 다음 프레임부터 액션을 받는다.
        UIScreen* pActive = getActiveScreen();
        if ( pActive == nullptr && _input.pollPauseAction( _pauseMenuDocument.empty() == false ) )
            (void)openScreen<PauseMenuScreen>( _pauseMenuDocument ); // 실패는 문서 생성 단계가 로그에 남긴다
        _input.processActions( pActive, deltaSeconds );
        applyPendingCloses();
        _input.updateKeyboardFocus( _viewport );
    }

    void UISubsystem::update( const RealSeconds unscaledDeltaTime, const UIViewport& viewport )
    {
        const float32         deltaSeconds = unscaledDeltaTime.count();
        const ScopedMemoryTag uiMemoryTag{ MemoryTag::UI }; // 그리기 캐시, 그리기 목록, 텍스트 배치, 글리프 아틀라스가 프레임 안에서 커진다
        _viewport = viewport;
        syncScreenTags( viewport );
        _pThemes->syncSetting(); // 사용자 설정의 테마를 따라간다 — 바뀌면 `onThemeChanged` 가 모든 화면을 다시 맞춘다
        syncScreenSwitches();
        reopenClosedScreens();
        _onUpdateBeforeScreens.broadcast( unscaledDeltaTime ); // 자막 · 툴팁(서브시스템 — 기동에서 건 순서)
        updateScreens( deltaSeconds );
        _onUpdateAfterScreens.broadcast( unscaledDeltaTime ); // 알림
        applyPendingCloses();
        updateBindings();
        // 애니메이션: 문서 애니메이션과 트윈이 프로퍼티를 쓴다(스타일과 레이아웃 앞이라, 쓴 필드의 무효화를 이번 프레임에 처리한다). 실제 프레임 시간을 쓴다(일시정지 메뉴도 움직인다).
        {
            SW_PROFILE_SCOPE( "GT.UI.Animate" );
            for ( size_t index = 0; index < _listScreen.size(); ++index )
            {
                _listScreen[index]->_animationPlayer.update( deltaSeconds );
                (void)UIStyleTransitionState::update( _listScreen[index]->getTree(), deltaSeconds ); // 스타일 전환: 새로 바뀐 것은 아래 스타일 단계가 시작한다
            }
            applyPendingCloses(); // 닫기 애니메이션이 끝난 화면을 지운다
        }
        refreshInputGlyphs();
        // 스타일: 스타일이 더티한 위젯만 계산된 스타일을 다시 정한다(레이아웃 앞이다. 여백과 글꼴이 크기를 바꾸기 때문이다).
        {
            SW_PROFILE_SCOPE( "GT.UI.Style" );
            const bool bNavigation   = _input.getInputMode() == UIInputMode::Navigation;
            uint32     restyledCount = 0;
            for ( const unique_ptr<UIScreen>& screen : _listScreen )
            {
                if ( screen->_styleSet != nullptr )
                    restyledCount += UIStylePass::update( screen->getTree(), *screen->_styleSet, bNavigation );
            }
            SW_PROFILE_COUNT( "UI.StyleWidgets", restyledCount );
        }
        // 레이아웃 앞 칸: 화면 마커가 게임 틱과 트랜스폼 적용 뒤의 월드 점을 이번 뷰포트로 투영한다(같은 프레임에 배치된다).
        _onUpdateBeforeLayout.broadcast( unscaledDeltaTime );
        // 레이아웃: 화면 트리마다 더티한 루트만 다시 측정한다. 화면마다 뷰포트 전체가 루트 사각형이다.
        {
            SW_PROFILE_SCOPE( "GT.UI.Layout" );
            const UILayoutContext context       = makeLayoutContext();
            uint32                measuredCount = 0;
            for ( const unique_ptr<UIScreen>& screen : _listScreen )
            {
                measuredCount += UILayoutPass::update( screen->getTree(), context );
            }
            SW_PROFILE_COUNT( "UI.LayoutWidgets", measuredCount );
        }
        // 그리기: 더티한 위젯만 다시 칠하고 화면마다 캐시를 이어 붙인다(스타일 순회(5-2) 전까지는 그리기가 kStyle 도 비운다).
        paintScreens();
        _onUpdateAfterPaint.broadcast( unscaledDeltaTime ); // 화면 마커 앵커 · World 위젯 렌더 텍스처 · 스택 밖 화면(오프스크린 — 에디터 미리보기)
    }

    UIScreenHandle UISubsystem::openScreen( string_view documentPath )
    {
        return openScreen<UIScreen>( documentPath );
    }

    UIScreenHandle UISubsystem::pushScreen( unique_ptr<UIScreen> screen )
    {
        if ( screen == nullptr )
            return kInvalidUIScreenHandle;
        SW_ASSERT( screen->_pUISystem == nullptr );
        screen->_pUISystem = this;
        rebuildStyleSet( *screen );
        screen->_handle    = UIScreenHandle{ _nextScreenHandle++ };
        screen->_pushOrder = _nextPushOrder++;
        screen->_bClosing  = SW_FALSE;
        // 숨김 요청이 걸린 레이어에 열리는 화면도 숨긴다(포토 모드 중에 뜬 알림이 그려지지 않게).
        screen->_bHiddenByLayer = hasUILayer( _paintState.getHiddenLayers(), screen->_desc._layer ) ? SW_TRUE : SW_FALSE;
        if ( screen->_animationPlayer.findAnimation( hashed_string( UIAnimation::kOpenName ) ) != nullptr )
            (void)screen->_animationPlayer.play( hashed_string( UIAnimation::kOpenName ) );
        // 같은 레이어의 끝(그 레이어에서 맨 위)에 끼운다.
        uint32 at = static_cast<uint32>( _listScreen.size() );
        while ( at > 0 && UISystemInternal::isDrawnBefore( *screen, *_listScreen[at - 1] ) )
        {
            --at;
        }
        const UIScreenHandle handle = screen->_handle;
        _listScreen.insert( _listScreen.begin() + at, std::move( screen ) );
        refreshActiveScreen();
        return handle;
    }

    void UISubsystem::closeScreen( UIScreenHandle handle )
    {
        UIScreen* pScreen = findScreen( handle );
        if ( pScreen == nullptr || pScreen->_bClosing == SW_TRUE )
            return;
        pScreen->_bClosing = SW_TRUE;
        _bPendingClose     = SW_TRUE;
        // 닫기 애니메이션은 끝날 때까지 지우지 않는다(`applyPendingCloses`). 여는 애니메이션은 멈춘다.
        UIAnimationPlayer& player = pScreen->_animationPlayer;
        if ( player.findAnimation( hashed_string( UIAnimation::kCloseName ) ) != nullptr )
        {
            player.stop( hashed_string( UIAnimation::kOpenName ) );
            (void)player.play( hashed_string( UIAnimation::kCloseName ) );
        }
    }

    Subscription UISubsystem::ownScreen( UIScreenHandle handle )
    {
        return _screenCloseSubscriptions->issue( handle.getValue() );
    }

    void UISubsystem::releaseOwnedScreen( uint64 handle )
    {
        closeScreen( UIScreenHandle{ static_cast<uint32>( handle ) } );
    }

    unique_ptr<Widget> UISubsystem::instantiateDocument( string_view documentPath, const AssetTagSet& tagOverride, UIScreenDef& outDesc, vector<UIBindingDef>& outListBinding,
                                                         vector<string>& outListStyleSheet )
    {
        unique_ptr<Widget>                                root;
        const expected<shared_ptr<const UIDocumentAsset>> loaded = _pDocumentCache->acquire( documentPath, tagOverride );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentNotLoaded", "[UI] Screen document is not loaded: %# (%#)", loaded.error().message(), loaded.error().detail() );
            return root;
        }
        const shared_ptr<const UIDocumentAsset>& document = *loaded;
        expected<unique_ptr<Widget>>             built    = ( *document ).instantiate( *_pDocumentCache, tagOverride, outListBinding );
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentCannotBuilt", "[UI] Screen document cannot be built: %# (%#)", built.error().message(), built.error().detail() );
            return root;
        }
        root    = std::move( *built );
        outDesc = document->_screenDesc;
        // 스타일 시트: 문서의 것 다음에 조각의 것(너비 우선, 이미 본 문서와 시트는 건너뛴다). 조각은 생성 단계에서 이미 캐시에 올라가 있다.
        vector<string> listDocument{ document->_path };
        for ( size_t index = 0; index < listDocument.size(); ++index )
        {
            const expected<shared_ptr<const UIDocumentAsset>> current = _pDocumentCache->acquire( listDocument[index], tagOverride );
            if ( current.has_value() == false )
                continue;
            for ( const string& sheet : ( *current )->_listStyleSheet )
            {
                VectorUtil::addUnique( outListStyleSheet, sheet );
            }
            for ( const string& fragment : ( *current )->_listFragment )
            {
                VectorUtil::addUnique( listDocument, fragment );
            }
        }
        return root;
    }

    UIScreenHandle UISubsystem::pushDocumentScreen( unique_ptr<UIScreen> screen, string_view documentPath, vector<UIBindingDef> listBinding, vector<string> listStyleSheet )
    {
        screen->_documentPath   = PathText::normalizePath( documentPath ).str();
        screen->_listBinding    = std::move( listBinding );
        screen->_listStyleSheet = std::move( listStyleSheet );
        applyDocumentAnimations( *screen );
        return pushScreen( std::move( screen ) );
    }

    void UISubsystem::applyDocumentAnimations( UIScreen& screen )
    {
        // 애니메이션은 문서의 것을 쓴다(방금 만들었으므로 캐시에 이미 있다).
        screen._animationPlayer.stopAll();
        const expected<shared_ptr<const UIDocumentAsset>> document = _pDocumentCache->acquire( screen._documentPath, screen._assetTagOverride );
        screen._animationPlayer.setAnimations( document.has_value() ? ( *document )->_listAnimation : vector<UIAnimation>{} );
    }

    void UISubsystem::onDocumentReloaded( string_view documentPath )
    {
        uint32 rebuiltCount = 0;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->_documentPath.empty() || isDocumentUsing( *screen, documentPath ) == false )
                continue;
            if ( rebuildScreenFromDocument( *screen ) )
                ++rebuiltCount;
        }
        if ( rebuiltCount > 0 )
            SW_LOG_INFO_ID( "UISubsystem.ReloadedScreen", "[UI] Reloaded %# screen(s) for %#", rebuiltCount, documentPath );
    }

    void UISubsystem::onStyleSheetReloaded( string_view sheetPath )
    {
        // 스타일 세트는 테마 시트와 문서 시트를 모두 가진다. 그 경로의 시트를 가진 화면만 새 시트로 다시 적용한다.
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->_styleSet == nullptr )
                continue;
            bool bUses = false;
            for ( const shared_ptr<const UIStyleSheetAsset>& sheet : screen->_styleSet->getSheets() )
            {
                bUses = bUses || ( sheet != nullptr && sheet->_path == sheetPath );
            }
            if ( bUses )
                rebuildStyleSet( *screen );
        }
    }

    void UISubsystem::onWidgetSkinChanged()
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->_documentPath.empty() == false )
                (void)rebuildScreenFromDocument( *screen ); // 못 지으면 오류를 남기고 옛 트리를 쓴다
        }
    }

    unique_ptr<UIScreen> UISubsystem::createDocumentScreen( string_view documentPath )
    {
        UIScreenDef          desc{};
        vector<UIBindingDef> listBinding{};
        vector<string>       listStyleSheet{};
        unique_ptr<Widget>   root = instantiateDocument( documentPath, AssetTagSet{}, desc, listBinding, listStyleSheet );
        if ( root == nullptr )
            return nullptr;
        unique_ptr<UIScreen> screen = sw::make_unique<UIScreen>( desc, std::move( root ) );
        screen->_documentPath       = PathText::normalizePath( documentPath ).str();
        screen->_listBinding        = std::move( listBinding );
        screen->_listStyleSheet     = std::move( listStyleSheet );
        screen->_handle             = UIScreenHandle{ _nextScreenHandle++ };
        applyDocumentAnimations( *screen ); // 등록만 한다 — `Open` 은 스택에 올릴 때(`pushScreen`) 튼다
        rebuildStyleSet( *screen );
        return screen;
    }

    bool UISubsystem::isDocumentUsing( const UIScreen& screen, string_view usedPath )
    {
        vector<string> listDocument{ screen._documentPath };
        for ( size_t index = 0; index < listDocument.size(); ++index )
        {
            if ( listDocument[index] == usedPath )
                return true;
            const expected<shared_ptr<const UIDocumentAsset>> document = _pDocumentCache->acquire( listDocument[index], screen._assetTagOverride );
            if ( document.has_value() == false )
                continue;
            for ( const string& fragment : ( *document )->_listFragment )
            {
                VectorUtil::addUnique( listDocument, fragment );
            }
        }
        return false;
    }

    bool UISubsystem::setAssetTagOverride( UIScreen& screen, const AssetTagSet& tagOverride )
    {
        if ( screen._assetTagOverride == tagOverride )
            return false;
        screen._assetTagOverride = tagOverride;
        // 문서가 없는 화면(코드로 만든 것)은 다시 지을 것이 없다 — 태그만 든다.
        return screen._documentPath.empty() == false && rebuildScreenFromDocument( screen );
    }

    bool UISubsystem::rebuildScreenFromDocument( UIScreen& screen )
    {
        UIScreenDef          desc{};
        vector<UIBindingDef> listBinding{};
        vector<string>       listStyleSheet{};
        unique_ptr<Widget>   root = instantiateDocument( screen._documentPath, screen._assetTagOverride, desc, listBinding, listStyleSheet );
        if ( root == nullptr )
            return false; // 기존 트리를 유지한다. 오류는 instantiateDocument 가 남겼다

        // 이름으로 이어 갈 것: 포커스 위젯, 덮였을 때의 포커스, 스크롤 오프셋.
        UIFocusManager&       focus         = _input.getFocusManager();
        WidgetTree&           tree          = screen.getTree();
        const bool            bHadFocus     = focus.getFocusedTree() == &tree;
        const Widget*         pFocused      = bHadFocus ? tree.findWidgetByID( focus.getFocusedWidget() ) : nullptr;
        const Widget*         pLastFocused  = tree.findWidgetByID( screen._lastFocused );
        const hashed_string   focusedName   = pFocused != nullptr ? pFocused->getName() : hashed_string{};
        const hashed_string   lastFocusName = pLastFocused != nullptr ? pLastFocused->getName() : hashed_string{};
        vector<Widget*>       listOldWidget;
        vector<hashed_string> listScrollName;
        vector<float2>        listScrollOffset;
        tree.collectWidgetsInDocumentOrder( listOldWidget );
        for ( const Widget* pWidget : listOldWidget )
        {
            const ScrollPanel* pScroll = castTo<const ScrollPanel>( pWidget );
            if ( pScroll == nullptr || pWidget->getName().empty() )
                continue;
            listScrollName.push_back( pWidget->getName() );
            listScrollOffset.push_back( pScroll->getScrollOffset() );
        }

        tree.setRoot( std::move( root ) );
        screen._listBinding    = std::move( listBinding );
        screen._listStyleSheet = std::move( listStyleSheet );
        screen._lastFocused    = kInvalidWidgetID;
        // 뷰모델은 화면이 그대로 가진다. 식이 새 위젯 번호를 가리키므로 다음 바인딩 단계가 다시 연결하고 모든 필드를 쓴다.
        screen._bindingSet->markRebind();
        screen.onTreeRebuilt();
        applyDocumentAnimations( screen ); // 고친 문서의 애니메이션을 등록한다. 재생 중이던 것(닫기 포함)은 멈춘다
        rebuildStyleSet( screen );
        // 스크롤 오프셋은 내용 크기 안으로 제한되므로, 새 트리를 지금 한 번 측정해 배치한 뒤에 복원한다.
        if ( screen._styleSet != nullptr )
            (void)UIStylePass::update( tree, *screen._styleSet, _input.getInputMode() == UIInputMode::Navigation );
        (void)UILayoutPass::update( tree, makeLayoutContext() );

        for ( size_t index = 0; index < listScrollName.size(); ++index )
        {
            ScrollPanel* pScroll = tree.findWidget<ScrollPanel>( listScrollName[index] );
            if ( pScroll != nullptr )
                pScroll->setScrollOffset( listScrollOffset[index] );
        }
        const Widget* pNewLast = lastFocusName.empty() ? nullptr : tree.findWidgetByName( lastFocusName );
        if ( pNewLast != nullptr )
            screen._lastFocused = pNewLast->getID();
        if ( bHadFocus )
        {
            const Widget* pNewFocus = focusedName.empty() ? nullptr : tree.findWidgetByName( focusedName );
            if ( pNewFocus == nullptr || focus.setFocus( tree, pNewFocus->getID() ) == false )
                _input.restoreFocus( screen );
        }
        return true;
    }

    void UISubsystem::reopenClosedScreens()
    {
        if ( _listReopenDocument.empty() )
            return;
        vector<string> listDocument;
        listDocument.swap( _listReopenDocument );
        for ( const string& documentPath : listDocument )
        {
            if ( openScreen( documentPath ) == kInvalidUIScreenHandle )
                SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentCouldNot", "[UI] Screen document could not be reopened after module reload: %#", documentPath );
        }
    }

    void UISubsystem::onThemeChanged()
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            rebuildStyleSet( *screen );
        }
    }

    void UISubsystem::rebuildStyleSet( UIScreen& screen, const hashed_string& themeName )
    {
        _pThemes->rebuildStyleSet( screen, themeName );
    }

    UIScreen* UISubsystem::findScreen( UIScreenHandle handle ) const
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->_handle == handle )
                return screen.get();
        }
        return nullptr;
    }

    string UISubsystem::makeLayoutDump() const
    {
        StringBuilder<constant::buffer::kMax4096> text;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            text.appendFormat( "## %#\n", screen->_documentPath.empty() ? string_view( "(code)" ) : string_view( screen->_documentPath ) );
            text.append( UILayoutDump::makeDump( screen->getTree(), _viewport._uiScale ) );
        }
        return string( text.view() );
    }

    UIScreen* UISubsystem::getActiveScreen() const
    {
        return findScreen( _activeScreen );
    }

    bool UISubsystem::isGameInputCaptured() const
    {
        return isInitialized() && isGameInputBlocked();
    }

    bool UISubsystem::isActionCaptured( const InputMap& inputMap, const hashed_string& action ) const
    {
        return isInitialized() && getInputRouter().isActionConsumed( inputMap, action );
    }

    bool UISubsystem::shouldShowCursor() const
    {
        return isInitialized() && needsCursor();
    }

    bool UISubsystem::isGameInputBlocked() const
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->isClosing() == false && screen->shouldBlockLowerInput() )
                return true;
        }
        return false;
    }

    bool UISubsystem::isLoadingScreenShown() const
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->isClosing() == false && screen->getDesc()._layer == UILayer::Loading )
                return true;
        }
        return false;
    }

    bool UISubsystem::needsCursor() const
    {
        const UIScreen* pActive = getActiveScreen();
        return pActive != nullptr && pActive->getDesc()._bShowCursor;
    }

    void UISubsystem::setInputMode( UIInputMode mode )
    {
        if ( _input.setInputMode( mode ) == false )
            return;
        UIScreen*  pActive                 = getActiveScreen();
        const bool bRestoreNavigationFocus = mode == UIInputMode::Navigation && pActive != nullptr && _input.getFocusManager().getFocusedTree() != &pActive->getTree();
        if ( bRestoreNavigationFocus )
        {
            _input.restoreFocus( *pActive );
            _input.holdNavigationThisFrame(); // 바꾼 그 입력은 기본 포커스를 보이는 데만 쓴다
        }
    }

    uint32 UISubsystem::closeScreensOfModule( string_view moduleName )
    {
        uint32 closedCount = 0;
        for ( uint32 index = static_cast<uint32>( _listScreen.size() ); index > 0; --index )
        {
            if ( UISystemInternal::usesTypeOfModule( *_listScreen[index - 1], moduleName ) == false )
                continue;
            const UIScreen& screen = *_listScreen[index - 1];
            SW_LOG_WARNING_ID( "UI.ScreenClosedForModuleReload", "[UI] Screen %# closed for module reload - it holds types of module %#", screen._handle.getValue(), moduleName );
            // 문서로 연 기본 화면은 문서 경로로 다시 연다(새 이미지의 위젯 타입으로). 화면 클래스가 모듈의 것이면 다시 열 수 없다.
            const bool bScreenClassInModule = UISystemInternal::isTypeOfModule( screen.getTypeInfo(), moduleName );
            if ( screen._documentPath.empty() == false && bScreenClassInModule == false )
                _listReopenDocument.push_back( screen._documentPath );
            destroyScreenAt( index - 1 );
            ++closedCount;
        }
        if ( closedCount > 0 )
            refreshActiveScreen();
        return closedCount;
    }

    void UISubsystem::updateBindings()
    {
        SW_PROFILE_SCOPE( "GT.UI.Bind" );
        UIBindingContext context{};
        context._pLocalization                                = findLocalization();
        const UIBindingConverterRegistrySubsystem& converters = engine::getSubsystem<UIBindingConverterRegistrySubsystem>();
        context._pConverters                                  = &converters;
        context._pSettings                                    = findUserSettings();
        // 텍스트 버전: 언어를 바꾸거나 테이블을 다시 읽으면 오른다. 정수 하나 비교라 매 프레임 확인한다(언리얼 FTextLocalizationManager 의 TextRevision 에 해당).
        const uint32 textRevision = context._pLocalization != nullptr ? context._pLocalization->getTextRevision() : 0;
        if ( _bTextRevisionKnown == SW_TRUE && textRevision != _textRevision )
        {
            if ( _pFontSubsystem != nullptr && _pFontSubsystem->isInitialized() )
                _pFontSubsystem->invalidateFaceChains(); // 문화권의 대체 폰트 패밀리가 바뀐다
            context._bTextRevisionChanged = true;        // 위젯에는 트리마다의 레이아웃이 알린다(`UILayoutPass::update`)
        }
        _textRevision       = textRevision;
        _bTextRevisionKnown = SW_TRUE;
        // 바인딩은 변환기를 값(함수 포인터)으로 복사한다 — 표가 바뀌면(등록 · 구독 해제) 모든 화면을 다시 묶는다.
        if ( converters.getRevision() != _converterRevision )
        {
            _converterRevision = converters.getRevision();
            for ( const unique_ptr<UIScreen>& screen : _listScreen )
            {
                screen->getBindingSet().markRebind();
            }
        }
        uint32 polledCount = 0;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            UIBindingSet& bindingSet = screen->getBindingSet();
            bindingSet.update( screen->getBindings(), context );
            polledCount += bindingSet.getPolledCount();
        }
        SW_PROFILE_COUNT( "UI.PollBindings", polledCount );
    }

    void UISubsystem::setUserSettings( UserSettingsSubsystem* pSettings )
    {
        _pUserSettings = pSettings;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            screen->getBindingSet().markRebind();
        }
    }

    const LocalizationSubsystem* UISubsystem::findLocalization() const
    {
        return _pLocalization;
    }

    void UISubsystem::refreshInputGlyphs()
    {
        const InputSubsystem* pInput = _input.getInputManager();
        if ( pInput == nullptr )
            return;
        const InputGlyphStyle style           = pInput->getActiveGlyphStyle();
        const InputMap* const pUIInputMap     = _input.getUIInputMap();
        const uint32          bindingRevision = pInput->getInputMap().getBindingRevision() + ( pUIInputMap != nullptr ? pUIInputMap->getBindingRevision() : 0u );
        if ( _bGlyphStyleKnown == SW_TRUE && ( style != _glyphStyle || bindingRevision != _glyphBindingRevision ) )
            ++_glyphRevision; // 트리마다의 레이아웃이 위젯에 알린다(`UILayoutPass::update`)
        _glyphStyle           = style;
        _glyphBindingRevision = bindingRevision;
        _bGlyphStyleKnown     = SW_TRUE;
    }

    void UISubsystem::applyPendingCloses()
    {
        if ( _bPendingClose == SW_FALSE )
            return;
        _bPendingClose = SW_FALSE;
        for ( uint32 index = static_cast<uint32>( _listScreen.size() ); index > 0; --index )
        {
            UIScreen& screen = *_listScreen[index - 1];
            if ( screen._bClosing == SW_FALSE )
                continue;
            // 닫기 애니메이션이 도는 화면은 끝날 때까지 남긴다(다음에 다시 본다).
            if ( screen._animationPlayer.isPlaying( hashed_string( UIAnimation::kCloseName ) ) )
            {
                _bPendingClose = SW_TRUE;
                continue;
            }
            destroyScreenAt( index - 1 );
        }
        refreshActiveScreen();
    }

    void UISubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary != GameInstanceBoundary::Ended )
            return;
        // 겹치기 · 로딩 층은 든 쪽(알림 · 자막 · 로딩 화면 · 화면 전환)이 닫는다 — 타이틀 복귀는 지금 로딩 화면을 띄우는 중이다. 이미 닫히는 화면은 층과 무관하게 애니메이션을 끊는다.
        // 위젯 이벤트 안에서도 불리므로 지우지 않고 표시만 한다 — 다음 그리기 앞(`applyPendingCloses`)에 사라진다.
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            const UILayer layer      = screen->getDesc()._layer;
            const bool    bGameOwned = screen->isDevOverlay() == false && layer != UILayer::Overlay && layer != UILayer::Loading;
            if ( bGameOwned == false && screen->_bClosing == SW_FALSE )
                continue;
            screen->_bClosing = SW_TRUE;
            screen->_animationPlayer.stopAll();
            _bPendingClose = SW_TRUE;
        }
        _listReopenDocument.clear();
        syncPauseRequest();
    }

    const utf8* UISubsystem::findGameInstanceState() const
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->isDevOverlay() == false && screen->isClosing() == false )
                return "an open screen";
        }
        return _paintState.getHiddenLayers() == UILayerMask{} ? nullptr : "a layer hide request";
    }

    void UISubsystem::updateScreens( float32 deltaSeconds )
    {
        // 틱이 화면을 올리고 닫을 수 있으므로(확인 창, 키 바인딩 창) 번호로 돌며 매번 다시 찾는다.
        _listTickScratch.clear();
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->_bClosing == SW_FALSE )
                _listTickScratch.push_back( screen->_handle );
        }
        for ( const UIScreenHandle handle : _listTickScratch )
        {
            UIScreen* pScreen = findScreen( handle );
            if ( pScreen != nullptr && pScreen->isClosing() == false )
                pScreen->onTick( deltaSeconds );
        }
    }

    void UISubsystem::destroyScreenAt( uint32 index )
    {
        unique_ptr<UIScreen> screen = std::move( _listScreen[index] );
        _listScreen.erase( _listScreen.begin() + index );
        _input.removeScreen( *screen ); // 포인터와 포커스가 트리를 놓는다(트리가 지워질 때 포커스 매니저에게 알릴 일이 없다)
        screen->_pUISystem = nullptr;
    }

    void UISubsystem::refreshActiveScreen()
    {
        // 활성 화면은 맨 위에서 포커스를 받는 화면이다. 입력을 막는 화면(모달, 로딩)을 지나 내려가지 않는다.
        UIScreen* pNewActive = nullptr;
        for ( uint32 index = static_cast<uint32>( _listScreen.size() ); index > 0; --index )
        {
            UIScreen* pScreen = _listScreen[index - 1].get();
            if ( pScreen->isClosing() )
                continue;
            if ( pScreen->canTakeFocus() )
            {
                pNewActive = pScreen;
                break;
            }
            if ( pScreen->shouldBlockLowerInput() )
                break;
        }

        UIScreen* pOldActive = findScreen( _activeScreen );
        if ( pNewActive != pOldActive )
        {
            UIFocusManager& focus = _input.getFocusManager();
            if ( pOldActive != nullptr && focus.getFocusedTree() == &pOldActive->getTree() )
            {
                pOldActive->_lastFocused = focus.getFocusedWidget();
                focus.clearFocus();
            }
            _activeScreen = pNewActive != nullptr ? pNewActive->_handle : kInvalidUIScreenHandle;
            if ( pNewActive != nullptr )
                _input.restoreFocus( *pNewActive );
        }

        // UI 액션은 활성 화면이 있을 때만 받는다. HUD 만 있으면 패드 A 는 게임의 것이다(UI 맵이 없으면 아무것도 하지 않는다).
        _input.syncInputLayers( pNewActive, _pauseMenuDocument.empty() == false );
        syncPauseRequest();
    }

    void UISubsystem::syncPauseRequest()
    {
        bool bPause = false;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            bPause = bPause || ( screen->isClosing() == false && screen->getDesc()._bPausesGame );
        }
        if ( bPause == false )
            _pauseRequest.reset();
        else if ( _pauseRequest.isActive() == false )
            _pauseRequest = engine::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Player );
    }

    UIPaintContext UISubsystem::makePaintContext() const
    {
        UIPaintContext context{};
        context._pScratch      = _paintState.getPaintScratch();
        context._pTextLayout   = _textLayout.get();
        context._uiScale       = _viewport._uiScale > 0.0f ? _viewport._uiScale : 1.0f;
        context._textScale     = gv_uiTextScale > 0.0f ? static_cast<float32>( gv_uiTextScale ) : 1.0f;
        context._pLocalization = findLocalization();
        context._textRevision  = context._pLocalization != nullptr ? context._pLocalization->getTextRevision() : 0;
        context._pActionGlyphs = &_actionGlyphs;
        if ( _pFontSubsystem != nullptr && _pFontSubsystem->isInitialized() )
        {
            context._pGlyphCache = &_pFontSubsystem->getGlyphCache();
            context._frameIndex  = context._pGlyphCache->getFrameIndex(); // 글리프 캐시의 시계다(프로파일러 프레임 수는 꺼지면 늘 0 이라 예산이 되살아나지 않는다)
            // 예산은 벽시계로 잰다. 결정적 실행은 예산 없이 그 프레임에 다 굽는다(셀 짓기와 같은 규칙) — 예산이 있으면 글리프가 나타나는 프레임이 실행마다 갈린다.
            const bool bFinishEachFrame = engine::areEngineSubsystemsBound() && engine::getSubsystem<DeterministicRunSubsystem>().getPolicy()._bFinishAssetJobsEachFrame == SW_TRUE;
            context._pGlyphCache->setRasterBudgetNanoseconds( bFinishEachFrame ? 0 : static_cast<int64>( gv_uiGlyphRasterBudgetMicros ) * constant::time::kNanosecondsPerMicrosecond );
            context._atlasGeneration = context._pGlyphCache->getAtlas().getGeneration();
        }
        return context;
    }

    void UISubsystem::syncScreenSwitches()
    {
        const uint32 switchCount = UIScreenSwitches::getCount();
        for ( uint32 index = 0; index < switchCount; ++index )
        {
            const UIScreenSwitchRegistration* pRegistration = UIScreenSwitches::getAt( index );
            const string_view                 name{ pRegistration->_pName };
            size_t                            stateIndex = 0;
            while ( stateIndex < _listSwitchScreen.size() && string_view{ _listSwitchScreen[stateIndex]._name } != name )
            {
                ++stateIndex;
            }
            if ( stateIndex == _listSwitchScreen.size() )
                _listSwitchScreen.push_back( SwitchScreen{ string( name ), kInvalidUIScreenHandle } );
            // 스위치 함수가 화면을 올리고 닫아도 이 목록은 건드리지 않지만, 번호로 다시 집어 쓴다(참조를 함수 호출 너머로 들지 않는다).
            const UIScreenHandle screen           = pRegistration->_pFunction( *this, _listSwitchScreen[stateIndex]._screen );
            _listSwitchScreen[stateIndex]._screen = screen;
        }
    }

    void UISubsystem::setPauseMenuDocument( string_view documentPath )
    {
        _pauseMenuDocument = documentPath;
        _input.syncInputLayers( getActiveScreen(), _pauseMenuDocument.empty() == false );
    }

    UserSettingsSubsystem* UISubsystem::findUserSettings() const
    {
        return _pUserSettings;
    }

    void UISubsystem::processFrameInput( const RealSeconds unscaledDeltaTime )
    {
        if ( isInitialized() )
            processInput( unscaledDeltaTime ); // 정지 메뉴의 탐색 반복은 실제 시간
    }

    void UISubsystem::updateFrame( const EngineUIFrame& frame )
    {
        if ( isInitialized() == false )
            return;
        // 뷰포트 0 은 "백버퍼 전체"(게임 창 — 패킷 · 캔버스 테스트 그림과 같은 규칙)다.
        UIViewport viewport     = computeViewport( float2{ static_cast<float32>( frame._width ), static_cast<float32>( frame._height ) }, frame._contentScale, frame._safeInsets );
        viewport._pointerOrigin = frame._pointerOrigin; // 백버퍼면 빈 출력이라 0 이다
        // 음성 이벤트의 자막 — 오디오 스레드가 시작한 클립의 자막 키를 쌓아 두고, 가져가는 곳은 여기 하나다.
        AudioSubsystem* const pAudio      = engine::findSubsystem<AudioSubsystem>();
        const bool            bAudioReady = pAudio != nullptr && pAudio->isInitialized();
        UISubtitleSubsystem&  subtitles   = engine::getSubsystem<UISubtitleSubsystem>();
        if ( bAudioReady )
        {
            vector<AudioSubtitleCue> listCue;
            pAudio->getEngine().takeSubtitleCues( listCue );
            subtitles.postAudioCues( listCue );
        }
        // 음성이 낸 줄은 그 음성이 끝날 때까지 남는다 — 오디오가 내려갔으면 모두 끝난 것으로 본다(줄이 영원히 남지 않는다).
        subtitles.refreshVoiceState( bAudioReady ? &pAudio->getEngine() : nullptr );
        subtitles.setGamePaused( frame._bGamePaused );
        update( frame._unscaledDeltaTime, viewport ); // 애니메이션 · 알림은 정지 메뉴 아래서도 흐른다. 자막은 게임 소리와 같이 선다
    }

    Subscription UISubsystem::addLayerHideRequest( UILayerMask layers )
    {
        if ( layers == UILayerMask::None )
            return Subscription{};
        _paintState.addLayerHideRequest( layers );
        refreshHiddenLayers();
        return _layerHideSubscriptions->issue( static_cast<uint64>( layers ) );
    }

    void UISubsystem::releaseLayerHideRequest( uint64 layers )
    {
        _paintState.removeLayerHideRequest( static_cast<UILayerMask>( layers ) );
        refreshHiddenLayers();
    }

    void UISubsystem::refreshHiddenLayers()
    {
        const UILayerMask hidden = _paintState.getHiddenLayers();
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            screen->_bHiddenByLayer = hasUILayer( hidden, screen->_desc._layer ) ? SW_TRUE : SW_FALSE;
        }
    }

    uint32 UISubsystem::getGameScreenCount() const
    {
        uint32 count = 0;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            count += screen->isDevOverlay() ? 0u : 1u;
        }
        return count;
    }

    uint32 UISubsystem::getMenuStackDepth() const
    {
        uint32 count = 0;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            count += screen->isDevOverlay() == false && screen->isClosing() == false && screen->canTakeFocus() ? 1u : 0u;
        }
        return count;
    }

    void UISubsystem::paintDevOverlayScreens( const UIPaintContext& context )
    {
        // 개발 겹치기 화면(디버그 HUD)은 따로 칠한다 — 렌더러가 사진 캡처를 읽은 뒤 화면에 합치므로 사진 · 골든 · 에디터 UI 캡처에 들지 않는다.
        // 겹치기가 있는 프레임마다 다시 칠한다(재사용 판정 없음, 내용이 같으면 번호를 올리지 않아 렌더러가 다시 올리지 않는다).
        UICanvasOutput& output = _paintState.getDevOverlay();
        if ( getGameScreenCount() == _listScreen.size() && output.getCanvas().isEmpty() )
            return; // 겹치기 화면이 없고 낸 목록도 비었다 — 칠할 것이 없다
        CanvasDrawList& target = output.beginPaint( _viewport._physicalSize );
        CanvasPainter   painter( target, context._uiScale );
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            const bool bSkip = screen->isDevOverlay() == false || screen->isHiddenByLayer() || _bOnScreenSuppressed == SW_TRUE;
            if ( bSkip == false )
                (void)UIPaintContext::paint( screen->getTree(), context, painter, target );
        }
        output.endPaint();
    }

    void UISubsystem::paintScreens()
    {
        SW_PROFILE_SCOPE( "GT.UI.Paint" );
        const UIPaintContext context = makePaintContext();
        paintDevOverlayScreens( context );
        // 지난 프레임과 같은 화면이 같은 순서이고 트리마다 지난 출력을 그대로 낼 수 있으며 포커스 테두리가 없으면, 목록은 지난 것과 같다 —
        // 이어 붙이기와 같은 내용 비교(사각형 수 × 144 바이트씩)를 건너뛴다. 움직이는 화면 마커만 있는 프레임이 이 길이다(앵커만 바뀐다).
        // 판정 순서(프레임 조건 → 트리마다 같은 트리인지 → `canReuseOutput`)를 바꾸지 않는다 — 재사용을 잘못 고르면 화면이 깜박인다.
        // 개발 겹치기 화면은 이 목록에 들지 않는다(위에서 따로 칠했다) — 재사용 판정에서도 뺀다.
        const bool bFocusRingMode = _input.getInputMode() == UIInputMode::Navigation && _input.getFocusManager().getFocusedTree() != nullptr;
        const bool bReusableFrame = bFocusRingMode == false && _bOnScreenSuppressed == SW_FALSE;
        bool       bUnchanged     = _paintState.canReuseLastCanvas( bReusableFrame, getGameScreenCount(), _viewport._physicalSize );
        size_t     paintedIndex   = 0;
        for ( size_t index = 0; bUnchanged && index < _listScreen.size(); ++index )
        {
            if ( _listScreen[index]->isDevOverlay() )
                continue;
            const WidgetTree& tree = _listScreen[index]->getTree();
            bUnchanged             = _paintState.isPaintedTree( paintedIndex, tree ) && UIPaintContext::canReuseOutput( tree, context, _viewport._physicalSize );
            ++paintedIndex;
        }
        if ( bUnchanged )
        {
            _paintState.markLastCanvasReused();
            SW_PROFILE_COUNT( "UI.PaintWidgets", 0 );
            SW_PROFILE_COUNT( "UI.CanvasQuads", _paintState.getCanvas()._listQuad.size() );
            return;
        }
        CanvasDrawList& target = _paintState.beginPaint( bReusableFrame, _viewport._physicalSize );
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->isDevOverlay() == false )
                _paintState.addPaintedTree( screen->getTree() );
        }
        CanvasPainter painter( target, context._uiScale );
        uint32        paintedCount = 0;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( _bOnScreenSuppressed == SW_TRUE )
                break; // 그리기 목록을 비운다. 아래 같은 내용 확인이 바뀐 것으로 보고 번호를 올린다
            if ( screen->isHiddenByLayer() || screen->isDevOverlay() )
                continue; // 레이어 숨김 요청(`addLayerHideRequest`)이 가린 화면 · 따로 칠한 개발 겹치기 화면 — 포커스 테두리도 그리지 않는다
            WidgetTree& tree = screen->getTree();
            paintedCount += UIPaintContext::paint( tree, context, painter, target );
            // 포커스 테두리는 패드나 키보드로 다룰 때만 그린다(언리얼 CommonUI, 콘솔 게임과 같다). 그 화면 위, 위 화면 아래에 놓는다.
            if ( _input.getInputMode() != UIInputMode::Navigation || _input.getFocusManager().getFocusedTree() != &tree )
                continue;
            const Widget* pFocused = tree.findWidgetByID( _input.getFocusManager().getFocusedWidget() );
            if ( pFocused != nullptr && pFocused->isVisible() )
                UIPaintContext::paintFocusRing( *pFocused, painter );
        }
        SW_PROFILE_COUNT( "UI.PaintWidgets", paintedCount );
        SW_PROFILE_COUNT( "UI.CanvasQuads", target._listQuad.size() );
        _paintState.endPaint( painter.getDeferredGlyphCount() );
    }

    void UISubsystem::syncScreenTags( const UIViewport& viewport )
    {
        const optional<AssetTagSet> tags = _scaleSettings.makeScreenTags( viewport );
        if ( tags.has_value() == false || *tags == _screenTags )
            return; // 최소화는 등급을 바꾸지 않는다(돌아오면 같은 등급이라 다시 읽지 않는다)
        if ( engine::getSubsystem<AssetTags>().setAxisTags( *tags ) )
            _screenTags = *tags;
    }

    UIViewport UISubsystem::computeViewport( const float2& physicalSize, float32 contentScale, const float4& platformSafeInsets ) const
    {
        return UIScaleSettings::makeViewport( _scaleSettings, physicalSize, gv_uiScale, contentScale, platformSafeInsets, gv_uiSafeZone );
    }

    UILayoutContext UISubsystem::makeLayoutContext() const
    {
        UILayoutContext context{};
        context._pTextLayout   = _textLayout.get();
        context._safeInsets    = _viewport._safeInsets;
        context._viewportSize  = _viewport._size;
        context._uiScale       = _viewport._uiScale;
        context._textScale     = gv_uiTextScale > 0.0f ? static_cast<float32>( gv_uiTextScale ) : 1.0f;
        context._pLocalization = findLocalization();
        context._bRightToLeft  = UILayoutPass::isCultureRightToLeft( context._pLocalization ); // 운영 경로는 기동 때 받은 엔진 서비스의 문화권이다
        context._textRevision  = context._pLocalization != nullptr ? context._pLocalization->getTextRevision() : 0;
        context._glyphRevision = _glyphRevision;
        context._pActionGlyphs = &_actionGlyphs;
        return context;
    }
} // namespace sw

namespace sw
{
    // 화면 스택 — 위의 UI 서비스가 이것에 의존하고 UI 갱신의 칸(`onUpdateBeforeScreens` · `onUpdateAfterScreens` …)에 건다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( UISubsystem, GameVisible, GameInstance, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        UISubsystem& uiSystem = scope.emplaceSubsystem<UISubsystem>();
        (void)build;
        const bool bExposed = scope.exposeMember<IInputCaptureQuery>( uiSystem, uiSystem.getInputCaptureQuery() ) && scope.exposeMember<IUILayerVisibility>( uiSystem, uiSystem.getUILayerVisibility() ) &&
                              scope.exposeMember<IEngineUIDriver>( uiSystem, uiSystem.getEngineUIDriver() );
        SW_ASSERT( bExposed );
        (void)bExposed;
    } );
} // namespace sw
