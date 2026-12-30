#include "pch.h"

#include "Engine/UI/UISubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/GlyphAtlas.h"
#include "Engine/Text/GlyphCache.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/TextLayoutEngine.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Binding/UIBindingConverterRegistrySubsystem.h"
#include "Engine/UI/Binding/UIBindingManager.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Menu/PauseMenuScreen.h"
#include "Engine/UI/Overlay/UISubtitleSubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/Screen/UIScreenSwitches.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/TypeInfo.h"

/** @brief UI 안전 영역 비율입니다(정의와 설명은 `UIScaleSettings.cpp`). */
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_uiSafeZone );

namespace sw
{
    /// 한 프레임에 새 글리프를 만드는 데 쓸 시간(마이크로초, 0=제한 없음)입니다. 글리프 하나가 2 ms 안팎이라(한글, FreeType sdf) 4 ms 면 두 개 안팎이 프레임마다 나옵니다.
    /// 예산이 차면 나머지 글리프는 다음 프레임에 그립니다(`GlyphCache::getOrCreateGlyph`, 글리프 래스터화 히치).
    SW_GLOBAL_VARIABLE( int32, gv_uiGlyphRasterBudgetMicros, 4000, "프레임당 새 글리프 래스터화 시간 예산(마이크로초, 0=제한 없음) — 넘으면 글리프가 다음 프레임에 나타난다" );

    namespace
    {
        struct UISubsystemInternal
        {
            /**
             * @brief 위젯과 자손을 문서 순서로 한 줄씩 씁니다(`makeLayoutDump`). 한 줄은 `<깊이 × 공백 둘><이름> <x> <y> <w> <h>` 이고 소수 둘째 자리까지, 렌더 변환 전의 레이아웃 사각형입니다.
             * @details 이름이 없는 위젯은 리플렉션 타입 이름을 쓴다. Collapsed 위젯은 `<이름> collapsed` 한 줄이고 자식은 쓰지 않는다. @p physicalScale 이 UI 배율이면 물리 픽셀 사각형이다.
             */
            static void appendLayoutDump( const Widget& widget, uint32 depth, float32 physicalScale, StringBuilder<constant::buffer::kMax4096>& inoutText )
            {
                for ( uint32 level = 0; level < depth; ++level )
                {
                    inoutText.append( "  " );
                }
                const TypeInfo* pType = widget.getTypeInfo();
                inoutText.append( widget.getName().empty() == false ? string_view( widget.getName().c_str() ) : ( pType != nullptr ? string_view( pType->_name.c_str() ) : string_view( "Widget" ) ) );
                if ( widget.getVisibility() == WidgetVisibility::Collapsed )
                {
                    inoutText.append( " collapsed\n" );
                    return;
                }
                const WidgetGeometry& geometry = widget.getGeometry();
                inoutText.appendFormat( " %.2f %.2f %.2f %.2f\n", geometry._position._x * physicalScale, geometry._position._y * physicalScale, geometry._size._x * physicalScale,
                                        geometry._size._y * physicalScale );
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    appendLayoutDump( *child, depth + 1, physicalScale, inoutText );
                }
            }

            /** @brief 글자 배율입니다(`gv_uiTextScale`, 0 이하면 1). 칠하기 · 레이아웃 문맥이 같은 값을 받는다. */
            static float32 getTextScale() { return gv_uiTextScale > 0.0f ? static_cast<float32>( gv_uiTextScale ) : 1.0f; }

            /** @brief 지금 텍스트 버전입니다(언어 · 표를 바꾸면 오른다). 지역화가 없으면 0 입니다. */
            static uint32 getTextRevision( const LocalizationSubsystem* pLocalization ) { return pLocalization != nullptr ? pLocalization->getTextRevision() : 0; }

            /** @brief 모든 화면의 바인딩을 다음 갱신에 다시 묶게 합니다(변환기 표 · 사용자 설정이 바뀐 뒤). */
            static void markRebindAll( const vector<unique_ptr<UIScreen>>& listScreen )
            {
                for ( const unique_ptr<UIScreen>& screen : listScreen )
                {
                    screen->getBindingManager().markRebind();
                }
            }
        };
    } // namespace

    UISubsystem::UISubsystem()
        : _inputCaptureQuery{ *this }
        , _engineUI{ *this }
        , _screens{ make_unique<UIScreenStack>( *this ) }
        , _documents{ make_unique<UIScreenDocuments>( *this, *_screens ) }
        , _onUpdateBeforeScreens{}
        , _onUpdateAfterScreens{}
        , _onUpdateBeforeLayout{}
        , _onUpdateAfterLayout{}
        , _onPointerProcessed{}
        , _actionGlyphs{}
        , _input{ make_unique<UIInputRouter>() }
        , _pFontSubsystem{ nullptr }
        , _pLocalization{ nullptr }
        , _pUserSettings{ nullptr }
        , _textLayout{}
        , _scaleSettings{}
        , _viewport{}
        , _screenTags{}
        , _screenTagInput{}
        , _paintState{}
        , _listSwitchScreen{}
        , _pEngineDefaultAssets{ nullptr }
        , _optionsMenuDocument{}
        , _pauseMenuDocument{}
        , _textRevision{ 0 }
        , _converterRevision{ 0 }
        , _glyphRevision{ 0 }
        , _glyphBindingRevision{ 0 }
        , _glyphStyle{ InputGlyphStyle::KeyboardMouse }
        , _bTextRevisionKnown{ SW_FALSE }
        , _bGlyphStyleKnown{ SW_FALSE }
        , _bOnScreenSuppressed{ SW_FALSE }
        , _bScreenTagInputKnown{ SW_FALSE }
    {
    }

    UISubsystem::~UISubsystem()
    {
        shutdown();
    }

    bool UISubsystem::isInitialized() const
    {
        return _input->getInputSubsystem() != nullptr;
    }

    InputSubsystem* UISubsystem::getInputSubsystem() const
    {
        return _input->getInputSubsystem();
    }

    bool UISubsystem::initialize( InputSubsystem& inputManager, FontSubsystem* pFontSubsystem, const AssetID& assetID )
    {
        _pFontSubsystem            = pFontSubsystem;
        _actionGlyphs._pInput      = &inputManager;
        _actionGlyphs._pUIInputMap = nullptr;
        _documents->bind( engine::EngineScopeUtil::getSubsystem<UIDocumentCacheSubsystem>(), engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>(), engine::EngineScopeUtil::getSubsystem<UIThemeSubsystem>() );
        _textLayout           = pFontSubsystem != nullptr ? make_unique<TextLayoutEngine>( *pFontSubsystem ) : nullptr;
        _pEngineDefaultAssets = &engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>(); // 확인 창 · 알림 문서의 표 — 창 없이 세우는 테스트도 같은 문서를 연다
        if ( _input->initialize( inputManager, assetID ) == false )
            return false; // 오류는 UIInputRouter::initialize 가 남겼다
        _actionGlyphs._pUIInputMap = _input->getUIInputMap();
        _input->syncInputLayers( _screens->getActiveScreen(), hasPauseMenu() );
        return true;
    }

    void UISubsystem::shutdown()
    {
        completePaint(); // 그리기가 트리를 읽는 동안 화면을 지우지 않는다
        _listSwitchScreen.clear();
        _input->getFocusManager().clearFocus();
        _screens->clear();
        _documents->unbind();
        _input->shutdown();
        _paintState.releasePaintScratch(); // 종료 누수 보고는 이 시스템의 소멸보다 먼저다 — 기동 뒤 자란 스크래치를 지금 놓는다
        _textLayout.reset();
        _pFontSubsystem = nullptr;
    }

    span<const utf8* const> UISubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { FontSubsystem::kSubsystemName, InputSubsystem::kSubsystemName, PackEngineSettingsSubsystem::kSubsystemName,
                                                          UserSettingsSubsystem::kSubsystemName, UIBindingConverterRegistrySubsystem::kSubsystemName,
                                                          UIDocumentCacheSubsystem::kSubsystemName, UIThemeSubsystem::kSubsystemName, UIWidgetSkinSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult UISubsystem::initializeSubsystem()
    {
        // UI 배율 규칙은 팩 설정(`<Engine _uiScaleSettings>`, 필수)이 가리킨다. 모르는 키는 기동 오류다.
        const EngineDefaultAssets& defaultAssets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
        const PackEngineSettings&  packSettings  = engine::EngineScopeUtil::getSubsystem<PackEngineSettings>();
        UIScaleSettings            scaleSettings{};
        if ( scaleSettings.loadFromAsset( AssetID{ packSettings._uiScaleSettings.get() } ) == false )
            return SubsystemInitResult::Failed;
        setScaleSettings( scaleSettings );
        // UI 행동 맵(탐색 · 확인 · 뒤로)을 못 읽으면 메뉴를 패드로 다룰 수 없다 — 데이터 오류라 기동 실패다.
        if ( initialize( engine::EngineScopeUtil::getSubsystem<InputSubsystem>(), &engine::EngineScopeUtil::getSubsystem<FontSubsystem>(), AssetID{ defaultAssets._uiInputMap.get() } ) == false )
            return SubsystemInitResult::Failed;
        // 문화권 · 설정 출처는 기동 때 한 번 받아 든다(언리얼 `InitializeDependency`) — 프레임마다 전역 표로 물러나 찾지 않는다.
        UserSettingsSubsystem& userSettings = engine::EngineScopeUtil::getSubsystem<UserSettingsSubsystem>();
        setLocalization( &engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>() );
        setUserSettings( &userSettings );
        // UI 행동(일시정지 · 확인 · 뒤로 …)도 키 바인딩 설정의 대상이다 — 사용자 파일의 UI 키를 지금 넣고, 옵션 메뉴가 바꿀 수 있게 한다.
        InputMap* pUIInputMap = _input->getUIInputMap();
        if ( pUIInputMap != nullptr )
            _uiKeyBindingRegistration = userSettings.addKeyBindingInputMap( *pUIInputMap );
        // 엔진 UI 문서(행 견본 · 확인 창 · 알림 · 자막 · 디버그 HUD)는 엔진 기본 에셋 표가 기준이다.
        // 메뉴(옵션 · 일시정지)는 팩 설정이 고른다. 일시정지 메뉴는 팩이 문서를 적었을 때만 연다.
        setOptionsMenuDocument( packSettings._uiOptionsMenu.get() );
        if ( packSettings._uiPauseMenu.isSet() )
            setPauseMenuDocument( packSettings._uiPauseMenu.get() );
        // 모듈을 내리기 전에 그 모듈 타입의 화면을 닫는다(타입의 모듈 이름으로 고른다 — 코드 주소가 아니다).
        _moduleUnloadingSubscription = engine::EngineScopeUtil::getSubsystem<ModuleRegistrationHostSubsystem>().subscribeModulePhase(
            ModulePhase::Unloading, SW_DELEGATE_METHOD( ModuleRegistrationHostSubsystem::ModulePhaseDelegate, &UIScreenStack::closeScreensOfModule, _screens.get() ) );
        return SubsystemInitResult::Succeeded;
    }

    void UISubsystem::shutdownSubsystem()
    {
        _moduleUnloadingSubscription.reset();
        _uiKeyBindingRegistration.reset();
        shutdown();
        setLocalization( nullptr );
        setUserSettings( nullptr );
    }

    void UISubsystem::processInput( const RealSeconds unscaledDeltaTime )
    {
        const float32         deltaSeconds = unscaledDeltaTime.count();
        const ScopedMemoryTag uiMemoryTag{ MemoryTag::UI };
        if ( _input->getInputSubsystem() == nullptr )
            return;
        completePaint(); // 입력은 포커스와 화면 트리를 고친다
        _input->update( deltaSeconds );
        UIInputMode mode = _input->getInputMode();
        if ( _input->pollInputMode( mode ) )
            setInputMode( mode );
        if ( _bOnScreenSuppressed == SW_FALSE )
        {
            _input->processPointer( _screens->getScreens(), _viewport );
            _onPointerProcessed.broadcast( unscaledDeltaTime ); // World 위젯 광선(위젯 컴포넌트 서비스)
        }
        // 액션: 화면이 없으면 일시정지 메뉴를 먼저 연다. 활성 화면은 여기서 한 번 정하며, 방금 연 메뉴는 다음 프레임부터 액션을 받는다.
        UIScreen* const pActive = _screens->getActiveScreen();
        if ( pActive == nullptr && _input->pollPauseAction( hasPauseMenu() ) )
            (void)openScreen<PauseMenuScreen>( _pauseMenuDocument ); // 실패는 문서 생성 단계가 로그에 남긴다
        _input->processActions( pActive, deltaSeconds );
        _screens->applyPendingCloses();
        _input->updateKeyboardFocus( _viewport );
    }

    void UISubsystem::update( const RealSeconds unscaledDeltaTime, const UIViewport& viewport )
    {
        beginUpdate( unscaledDeltaTime, viewport );
        completePaint();
    }

    void UISubsystem::beginUpdate( const RealSeconds unscaledDeltaTime, const UIViewport& viewport )
    {
        completePaint(); // 앞 그리기가 읽는 트리를 고치지 않는다(프레임 안에서는 이미 합류했다)
        const float32         deltaSeconds = unscaledDeltaTime.count();
        const ScopedMemoryTag uiMemoryTag{ MemoryTag::UI }; // 그리기 캐시, 그리기 목록, 텍스트 배치, 글리프 아틀라스가 프레임 안에서 커진다
        _viewport = viewport;
        syncScreenTags( viewport );
        _documents->getThemes().syncSetting(); // 사용자 설정의 테마를 따라간다 — 바뀌면 문서 묶음이 모든 화면을 다시 맞춘다
        syncScreenSwitches();
        _screens->reopenClosedScreens();
        _onUpdateBeforeScreens.broadcast( unscaledDeltaTime ); // 자막 · 툴팁(서브시스템 — 기동에서 건 순서)
        _screens->updateScreens( deltaSeconds );
        _onUpdateAfterScreens.broadcast( unscaledDeltaTime ); // 알림
        _screens->applyPendingCloses();
        updateBindings();
        // 애니메이션: 문서 애니메이션과 트윈이 프로퍼티를 쓴다(스타일과 레이아웃 앞이라, 쓴 필드의 무효화를 이번 프레임에 처리한다). 실제 프레임 시간을 쓴다(일시정지 메뉴도 움직인다).
        {
            SW_PROFILE_SCOPE( "GT.UI.Animate" );
            // NOLINTNEXTLINE(modernize-loop-convert): 화면 열기는 그 자리에서 목록에 끼운다(`UIScreenStack`) — 애니메이션이 부른 코드가 화면을 열어 목록이 자라도 색인은 유효하다
            for ( size_t index = 0; index < _screens->getScreens().size(); ++index )
            {
                _screens->getScreens()[index]->getAnimationPlayer().update( deltaSeconds );
                (void)UIStyleTransitionState::update( _screens->getScreens()[index]->getTree(), deltaSeconds ); // 스타일 전환: 새로 바뀐 것은 아래 스타일 단계가 시작한다
            }
            _screens->applyPendingCloses(); // 닫기 애니메이션이 끝난 화면을 지운다
        }
        refreshInputGlyphs();
        // 스타일: 스타일이 더티한 위젯만 계산된 스타일을 다시 정한다(레이아웃 앞이다. 여백과 글꼴이 크기를 바꾸기 때문이다).
        {
            SW_PROFILE_SCOPE( "GT.UI.Style" );
            const bool bNavigation   = _input->getInputMode() == UIInputMode::Navigation;
            uint32     restyledCount = 0;
            for ( const unique_ptr<UIScreen>& screen : _screens->getScreens() )
            {
                restyledCount += UIStylePass::update( screen->getTree(), *screen->findStyleResolver(), bNavigation ); // 올릴 때 세웠다(`pushScreen`)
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
            for ( const unique_ptr<UIScreen>& screen : _screens->getScreens() )
            {
                measuredCount += UILayoutPass::update( screen->getTree(), context );
            }
            SW_PROFILE_COUNT( "UI.LayoutWidgets", measuredCount );
            // 가상 목록의 줄은 이 배치에서 생긴다 — 화면을 올릴 때(`pushScreen`) 받을 위젯이 없었으면 여기서 첫 포커스를 세운다.
            UIScreen* const pActive       = measuredCount > 0 && _input->getInputMode() == UIInputMode::Navigation ? _screens->getActiveScreen() : nullptr;
            const bool      bMissingFocus = pActive != nullptr && _input->hasFocusIn( *pActive ) == false;
            if ( bMissingFocus )
                _input->restoreFocus( *pActive );
        }
        // 레이아웃 뒤 칸: 화면 마커 앵커 · World 위젯 렌더 텍스처 · 스택 밖 화면(오프스크린 — 에디터 미리보기). 게임 델리게이트를 부를 수 있고 글리프 캐시 · 스크래치를 함께 써서
        // 그리기를 띄우기 전에 게임 스레드에서 돈다. 글리프 래스터화 예산은 이 칸이 화면 UI 보다 먼저 쓴다.
        _onUpdateAfterLayout.broadcast( unscaledDeltaTime );
        // 그리기: 더티한 위젯만 다시 칠하고 화면마다 캐시를 이어 붙인다. 태스크로 띄워 씬 패킷 짓기와 겹친다. 기다리기는 결과를 읽는 `UICanvasPaintState` 가 한다.
        // 레이아웃은 여기 남는다 — 가상 목록의 배치가 게임의 줄 만들기 · 묶기 델리게이트를 부른다(`ListViewWidget::arrangeChildren`).
        // 그동안 게임 스레드의 합류 대기가 메인 스레드 태스크를 돌릴 수 있으나 `TaskThreadAffinity::MainThread` 로 내는 코드는 지금 없다(Core 밖 0 곳). 생기면 화면 트리를 쓰지 않아야 한다.
        const UIPaintContext context = makePaintContext();
        _paintState.launchPaint( _screens->getScreens(), *_input, context, _viewport._physicalSize, _screens->getHiddenLayers(), _bOnScreenSuppressed == SW_TRUE );
    }

    void UISubsystem::completePaint()
    {
        _paintState.waitPaint();
    }

    UIScreenHandle UISubsystem::pushScreen( unique_ptr<UIScreen> screen )
    {
        if ( screen == nullptr )
            return kInvalidUIScreenHandle;
        _documents->applyStyle( *screen );
        return _screens->push( std::move( screen ) );
    }

    IUILayerVisibility& UISubsystem::getUILayerVisibility()
    {
        return *_screens;
    }

    string UISubsystem::makeLayoutDump() const
    {
        StringBuilder<constant::buffer::kMax4096> text;
        for ( const unique_ptr<UIScreen>& screen : _screens->getScreens() )
        {
            text.appendFormat( "## %#\n", screen->getDocumentPath().empty() ? string_view( "(code)" ) : string_view( screen->getDocumentPath() ) );
            if ( screen->getTree().getRoot() != nullptr )
                UISubsystemInternal::appendLayoutDump( *screen->getTree().getRoot(), 0, _viewport._uiScale, text );
        }
        return text.toString();
    }

    bool UISubsystem::InputCaptureQuery::isGameInputCaptured() const
    {
        return _owner.isInitialized() && _owner._screens->isGameInputBlocked();
    }

    bool UISubsystem::InputCaptureQuery::isActionCaptured( const InputMap& inputMap, const hashed_string& action ) const
    {
        return _owner.isInitialized() && _owner.getInputRouter().isActionConsumed( inputMap, action );
    }

    bool UISubsystem::InputCaptureQuery::shouldShowCursor() const
    {
        return _owner.isInitialized() && _owner._screens->needsCursor();
    }

    void UISubsystem::setInputMode( UIInputMode mode )
    {
        completePaint(); // 그리기가 입력 방식과 포커스를 읽는다
        if ( _input->setInputMode( mode ) == false )
            return;
        UIScreen*  pActive                 = _screens->getActiveScreen();
        const bool bRestoreNavigationFocus = mode == UIInputMode::Navigation && pActive != nullptr && _input->hasFocusIn( *pActive ) == false;
        if ( bRestoreNavigationFocus )
        {
            _input->restoreFocus( *pActive );
            _input->suppressNavigationThisFrame(); // 바꾼 그 입력은 기본 포커스를 보이는 데만 쓴다
        }
    }

    void UISubsystem::updateBindings()
    {
        SW_PROFILE_SCOPE( "GT.UI.Bind" );
        UIBindingManager::Context context{};
        context._pLocalization                                = findLocalization();
        const UIBindingConverterRegistrySubsystem& converters = engine::EngineScopeUtil::getSubsystem<UIBindingConverterRegistrySubsystem>();
        context._pConverters                                  = &converters;
        context._pSettings                                    = findUserSettings();
        // 텍스트 버전: 언어를 바꾸거나 테이블을 다시 읽으면 오른다. 정수 하나 비교라 매 프레임 확인한다(언리얼 FTextLocalizationManager 의 TextRevision 에 해당).
        const uint32 textRevision = UISubsystemInternal::getTextRevision( context._pLocalization );
        if ( _bTextRevisionKnown == SW_TRUE && textRevision != _textRevision )
        {
            if ( _pFontSubsystem != nullptr && _pFontSubsystem->isInitialized() )
                _pFontSubsystem->invalidateFallbackChains(); // 문화권의 대체 폰트 패밀리가 바뀐다
            context._bTextRevisionChanged = true;            // 위젯에는 트리마다의 레이아웃이 알린다(`UILayoutPass::update`)
        }
        _textRevision       = textRevision;
        _bTextRevisionKnown = SW_TRUE;
        // 바인딩은 변환기를 값(함수 포인터)으로 복사한다 — 표가 바뀌면(등록 · 구독 해제) 모든 화면을 다시 묶는다.
        if ( converters.getRevision() != _converterRevision )
        {
            _converterRevision = converters.getRevision();
            UISubsystemInternal::markRebindAll( _screens->getScreens() );
        }
        uint32 polledCount = 0;
        for ( const unique_ptr<UIScreen>& screen : _screens->getScreens() )
        {
            UIBindingManager& bindingManager = screen->getBindingManager();
            bindingManager.update( screen->getBindings(), context );
            polledCount += bindingManager.getPolledCount();
        }
        SW_PROFILE_COUNT( "UI.PollBindings", polledCount );
    }

    void UISubsystem::setUserSettings( UserSettingsSubsystem* pSettings )
    {
        _pUserSettings = pSettings;
        completePaint();
        UISubsystemInternal::markRebindAll( _screens->getScreens() );
    }

    const LocalizationSubsystem* UISubsystem::findLocalization() const
    {
        return _pLocalization;
    }

    void UISubsystem::refreshInputGlyphs()
    {
        const InputSubsystem* pInput = _input->getInputSubsystem();
        if ( pInput == nullptr )
            return;
        const InputGlyphStyle style           = pInput->getActiveGlyphStyle();
        const InputMap* const pUIInputMap     = _input->getUIInputMap();
        const uint32          bindingRevision = pInput->getInputMap().getBindingRevision() + ( pUIInputMap != nullptr ? pUIInputMap->getBindingRevision() : 0u );
        const bool            bGlyphChanged   = style != _glyphStyle || bindingRevision != _glyphBindingRevision;
        if ( _bGlyphStyleKnown == SW_TRUE && bGlyphChanged )
            ++_glyphRevision; // 트리마다의 레이아웃이 위젯에 알린다(`UILayoutPass::update`)
        _glyphStyle           = style;
        _glyphBindingRevision = bindingRevision;
        _bGlyphStyleKnown     = SW_TRUE;
    }

    void UISubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            _screens->closeGameScreens();
    }

    const utf8* UISubsystem::findGameInstanceStateName() const
    {
        for ( const unique_ptr<UIScreen>& screen : _screens->getScreens() )
        {
            if ( screen->isClosing() == false )
                return "an open screen";
        }
        return _screens->getHiddenLayers() == UILayerMask::None ? nullptr : "a layer hide request";
    }

    UIPaintContext UISubsystem::makePaintContext() const
    {
        UIPaintContext context{};
        context._pScratch      = _paintState.getPaintScratch();
        context._pTextLayout   = _textLayout.get();
        context._uiScale       = _viewport._uiScale > 0.0f ? _viewport._uiScale : 1.0f;
        context._textScale     = UISubsystemInternal::getTextScale();
        context._pLocalization = findLocalization();
        context._textRevision  = UISubsystemInternal::getTextRevision( context._pLocalization );
        context._pActionGlyphs = &_actionGlyphs;
        if ( _pFontSubsystem != nullptr && _pFontSubsystem->isInitialized() )
        {
            context._pGlyphCache = &_pFontSubsystem->getGlyphCache();
            context._frameIndex  = context._pGlyphCache->getFrameIndex(); // 글리프 캐시의 시계다(프로파일러 프레임 수는 꺼지면 늘 0 이라 예산이 되살아나지 않는다)
            // 결정적 실행이면 글리프 캐시의 `FrameTimeBudget` 이 이 예산을 무제한으로 바꾼다.
            context._pGlyphCache->setRasterBudgetNanoseconds( static_cast<int64>( gv_uiGlyphRasterBudgetMicros ) * constant::time::kNanosecondsPerMicrosecond );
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
        _input->syncInputLayers( _screens->getActiveScreen(), hasPauseMenu() );
    }

    UserSettingsSubsystem* UISubsystem::findUserSettings() const
    {
        return _pUserSettings;
    }

    void UISubsystem::updateFrame( const EngineUIFrame& frame )
    {
        if ( isInitialized() == false )
            return;
        // 뷰포트 0 은 "백버퍼 전체"(게임 창 — 패킷 · 캔버스 테스트 그림과 같은 규칙)다.
        UIViewport viewport     = computeViewport( float2{ static_cast<float32>( frame._width ), static_cast<float32>( frame._height ) }, frame._contentScale, frame._safeInsets );
        viewport._pointerOrigin = frame._pointerOrigin; // 백버퍼면 빈 출력이라 0 이다
        engine::EngineScopeUtil::getSubsystem<UISubtitleSubsystem>().setGamePaused( frame._bGamePaused );
        beginUpdate( frame._unscaledDeltaTime, viewport ); // 애니메이션 · 알림은 정지 메뉴 아래서도 흐른다. 자막은 게임 소리와 같이 선다
    }

    void UISubsystem::syncScreenTags( const UIViewport& viewport )
    {
        // 태그는 글 집합이라 프레임마다 만들지 않는다 — 가르는 값(물리 너비 · UI 크기 · 창 배율)이 그대로면 지난 결과가 그대로다.
        const float4 input{ viewport._physicalSize._x, viewport._size._x, viewport._size._y, viewport._contentScale };
        if ( _bScreenTagInputKnown == SW_TRUE && input == _screenTagInput )
            return;
        const optional<AssetTagSet> tags = _scaleSettings.makeScreenTags( viewport );
        if ( tags.has_value() == false )
            return; // 최소화는 등급을 바꾸지 않는다(돌아오면 같은 등급이라 다시 읽지 않는다)
        if ( *tags != _screenTags && engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisTags( *tags ) == false )
            return; // 올리지 못했으면 다음 프레임에 다시 해 본다
        _screenTags           = *tags;
        _screenTagInput       = input;
        _bScreenTagInputKnown = SW_TRUE;
    }

    UIViewport UISubsystem::computeViewport( const float2& physicalSize, float32 contentScale, const float4& platformSafeInsets ) const
    {
        return UIScaleSettings::makeViewport( _scaleSettings, physicalSize, gv_uiScale, contentScale, platformSafeInsets, gv_uiSafeZone );
    }

    UILayoutContext UISubsystem::makeLayoutContext() const
    {
        UILayoutContext context{};
        context._pTextLayout      = _textLayout.get();
        context._safeInsets       = _viewport._safeInsets;
        context._viewportSize     = _viewport._size;
        context._uiScale          = _viewport._uiScale;
        context._textScale        = UISubsystemInternal::getTextScale();
        context._pLocalization    = findLocalization();
        context._cultureDirection = UILayoutPass::getCultureDirection( context._pLocalization ); // 운영 경로는 기동 때 받은 엔진 서비스의 문화권이다
        context._textRevision     = UISubsystemInternal::getTextRevision( context._pLocalization );
        context._glyphRevision    = _glyphRevision;
        context._pActionGlyphs    = &_actionGlyphs;
        return context;
    }

    // 화면 스택 — 위의 UI 서비스가 이것에 의존하고 UI 갱신의 칸(`onUpdateBeforeScreens` · `onUpdateAfterScreens` …)에 건다.
    SW_ENGINE_SUBSYSTEM( UISubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        UISubsystem&                uiSystem = scope.emplaceSubsystem<UISubsystem>();
        [[maybe_unused]] const bool bExposed = scope.exposeMember<IInputCaptureQuery>( uiSystem, uiSystem.getInputCaptureQuery() ) && scope.exposeMember<IUILayerVisibility>( uiSystem, uiSystem.getUILayerVisibility() ) &&
                                               scope.exposeMember<IEngineUI>( uiSystem, uiSystem.getEngineUI() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
