#include "pch.h"

#include "Game/Framework/Client/Flow/LoadingScreenSubsystem.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Content/ScopedGameplayFrame.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/BorderPanel.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw
{
    /** @brief 팁 파일의 `<Tip>` 한 줄입니다. */
    REFLECT()
    struct LoadingTipParams
    {
        REFLECT_BODY();
        PROPERTY()
        string _text{};
    };

    namespace
    {
        /**
         * @brief 로딩 화면입니다 — Back 으로 닫히지 않고(로드가 끝나야 닫힌다), 떠 있는 동안 게임 시간을 멈춘다(문서와 상관없이 이 형식이 정한다).
         * @details 멈추지 않으면 월드가 로딩 화면 뒤에서 돌아, 화면이 걷혔을 때 월드가 몇 틱 지났는지가 로드 시간 · 최소 표시 시간에 달린다 — 같은 씬을 기동에서 열 때와
         *          실행 중에 열 때가 다르고, 디스크가 느린 PC 에서 첫 장면이 다르다. 멈추면 플레이어 · 시나리오가 보는 첫 프레임이 늘 월드의 첫 틱이다.
         */
        class LoadingScreen final : public UIScreen
        {
        public:
            LoadingScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
                : UIScreen{ makePausingDesc( desc ), std::move( root ) }
                , _syncReadAllowance{}
            {
            }

            bool onBack() override { return true; }

        private:
            static UIScreenDef makePausingDesc( const UIScreenDef& desc )
            {
                UIScreenDef pausing  = desc;
                pausing._bPausesGame = true;
                return pausing;
            }

        private:
            ScopedSyncReadAllowance _syncReadAllowance; ///< 화면이 가려져 있고 월드가 서 있어 읽기가 프레임을 멈춰도 보이지 않는다
        };

        /** @struct TipList @brief 팁 파일의 표 읽기 대상입니다(`XMLElementReadResult`, 모르는 원소도 읽기 오류다). */
        struct TipList
        {
            vector<string> _listTip;

            /** @brief `<Tip text="원문"/>` 하나를 읽습니다. `text` 가 없거나 빈 팁은 읽기 오류입니다(조용히 건너뛰지 않는다). */
            bool readTip( const XMLNode& node, ValidationContext& context )
            {
                auto [tip, bRead] = XMLFields::readProperties<LoadingTipParams>( node, context );
                if ( tip._text.empty() )
                {
                    context.addError( "LoadingScreen.TipNeedsNonEmpty", "<Tip> needs a non-empty text" );
                    return false;
                }
                if ( bRead )
                    _listTip.push_back( std::move( tip._text ) );
                return bRead;
            }
        };

        struct LoadingScreenSubsystemInternal
        {
            /** @brief 팁 파일 @p document 의 루트 @p root 를 읽습니다. 틀린 원소가 하나라도 있으면 목록을 비우고 false 입니다. */
            [[nodiscard]] static bool readTips( const XMLDocument& document, const XMLNode& root, ValidationContext& context, vector<string>& outListTip )
            {
                TipList list;
                using Element                          = XMLCatalogElement<TipList>;
                static constexpr Element kArrElement[] = {
                    Element::of<&TipList::readTip>( "Tip" ).uncounted(), // 팁이 없는 파일도 맞다 — 팁 위젯을 접는다
                };
                if ( XMLCatalogLoader::readInDocumentOrder( list, XMLCatalogRoot{ document, root }, context, kArrElement ).isClean() == false )
                    return false;
                outListTip = std::move( list._listTip );
                return true;
            }

            /** @brief 실패 알림(다시 시도 · 취소)을 엽니다. 제목 · 글은 현지화 키다 — 바인딩이 지금 문화권으로 푼다(원문은 engine.strings.xml). */
            static UIOwnedScreen openRetryDialog( UISubsystem& ui, const utf8* pTitleKey, const utf8* pMessageKey, const ConfirmDialogScreen::ResultDelegate& onResult )
            {
                ConfirmDialogDesc desc{};
                desc._title      = pTitleKey;
                desc._message    = pMessageKey;
                desc._acceptText = SW_LOCKEYREF( "SceneLoad", "Retry" );
                desc._cancelText = SW_LOCKEYREF( "UIMenu", "Cancel" );
                return UIOwnedScreen( ui, ConfirmDialogScreen::open( ui, desc, onResult ) );
            }
        };
    } // namespace

    /**
     * @brief 팁 파일을 읽은 그대로를 쥐어 두는 캐시 종류입니다. 게임 인스턴스가 다시 설 때 파일을 다시 읽지 않고 베낍니다(`loadTipsFromAsset`).
     * @details 읽은 파일이 바뀌면 `SharedAssetCache::loadRetained` 가 새로 읽는다.
     */
    struct SW_GAME_API LoadingTipsRead
    {
        /** @brief 이 에셋 종류입니다(파일 규칙 없이 공유 캐시로만 찾는다). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeCacheOnly( "LoadingTipsRead", {} );

        vector<string> _listTip{};

        /** @brief @p assetID 의 팁 파일을 읽습니다. 읽지 못하면 오류를 남기고 false 이며 캐시는 값을 두지 않는다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID )
        {
            return DataDocumentUtil::loadAssetDocument( assetID, "LoadingTips", [this]( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
            { return LoadingScreenSubsystemInternal::readTips( document, root, context, _listTip ); } );
        }
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, LoadingTipsRead );
    SW_MODULE_SHARED_ASSET_CACHE( LoadingTipsRead, LoadingTipsRead, SW_GAME_API, LoadingTipsRead::kAssetType.withLoader( AssetTypeLoader::of<LoadingTipsRead>( MemoryTag::Game ) ) );

    LoadingScreenSubsystem::LoadingScreenSubsystem()
        : _loadingScreenPort{ *this }
        , _settings{}
        , _currentTip{}
        , _pUISubsystem{ nullptr }
        , _viewModel{}
        , _loadingScreen{}
        , _fadeScreen{}
        , _loadFailureDialog{}
        , _saveFailureDialog{}
        , _shownSeconds{ 0.0f }
        , _loadedFrameCount{ 0 }
        , _sceneLoadSubscription{}
        , _saveSavedSubscription{}
        , _saveLoadedSubscription{}
        , _tipRandom{ DeterministicRandom32::kDefaultSeed }
        , _spinnerAngle{ 0.0f }
    {
    }

    SubsystemInitResult LoadingScreenSubsystem::initializeSubsystem()
    {
        // 게임 인스턴스가 초기화 앞에 gamesettings 를 게임 범위에 건다. 없으면(테스트 범위) 문서 기본값을 둔다.
        if ( const GameSettings* pSettings = GameInstanceSubsystem::findSubsystem<GameSettings>() )
        {
            Settings settings      = _settings;
            settings._documentPath = pSettings->_loadingScreen; // 칸이 없으면 로딩 화면 없음(`_documentPath.isSet()`)
            settings._listTip.clear();
            // 팁 파일을 적었는데 읽지 못하면 기동을 멈춘다 — 적지 않은 것(팁 없음)과 깨진 것을 섞지 않는다.
            if ( pSettings->_loadingTips.isSet() && loadTipsFromAsset( AssetID{ pSettings->_loadingTips.get() }, settings._listTip ) == false )
                return SubsystemInitResult::Failed;
            setSettings( settings );
        }
        UISubsystem* pUISystem = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        linkUISystem( pUISystem != nullptr && pUISystem->isInitialized() ? pUISystem : nullptr );
        // 버스가 없는 범위(도구 · 테스트)는 받을 이벤트도 없다.
        EventDispatcherSubsystem* const pDispatcher = GameInstanceSubsystem::findSubsystem<EventDispatcherSubsystem>();
        if ( pDispatcher == nullptr )
            return SubsystemInitResult::Succeeded;
        _sceneLoadSubscription  = pDispatcher->subscribe<SceneLoadCompletedEvent, &LoadingScreenSubsystem::onSceneLoadCompleted>( GameEventUtil::getChannel(), this );
        _saveSavedSubscription  = pDispatcher->subscribe<SaveGameSavedEvent, &LoadingScreenSubsystem::onSaveGameSaved>( GameEventUtil::getChannel(), this );
        _saveLoadedSubscription = pDispatcher->subscribe<SaveGameLoadedEvent, &LoadingScreenSubsystem::onSaveGameLoaded>( GameEventUtil::getChannel(), this );
        return SubsystemInitResult::Succeeded;
    }

    void LoadingScreenSubsystem::shutdownSubsystem()
    {
        _sceneLoadSubscription.reset();
        _saveSavedSubscription.reset();
        _saveLoadedSubscription.reset();
        linkUISystem( nullptr );
    }

    void LoadingScreenSubsystem::onSceneLoadCompleted( const SceneLoadCompletedEvent& event )
    {
        _loadFailureDialog.reset();
        const SceneSubsystem* const pSceneManager    = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        const bool                  bSuperseded      = pSceneManager != nullptr && pSceneManager->isTransitioning(); // 뒤 요청에 밀렸다 — 그 로드의 끝이 온다
        const bool                  bNothingToReport = event._bSuccess || bSuperseded;
        if ( bNothingToReport || isUIReady() == false )
            return;
        // 글을 값으로 캡처하면 인라인 버퍼(40 B)를 넘는다 — 공유 사본으로 넘긴다(아래 둘도 같다).
        const shared_ptr<const string> pLevelName = sw::make_shared<const string>( event._levelName );
        _loadFailureDialog                        = LoadingScreenSubsystemInternal::openRetryDialog( *_pUISubsystem, SW_LOCKEYREF( "SceneLoad", "FailedTitle" ), SW_LOCKEYREF( "SceneLoad", "FailedMessage" ),
                                                                                                     SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pLevelName]( ConfirmDialogResult result )
        {
            SceneSubsystem* const pScenes = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
            const bool            bRetry  = result == ConfirmDialogResult::Accepted && pScenes != nullptr;
            if ( bRetry && pScenes->loadSceneAsync( *pLevelName, SceneLoadType::Travel ).isValid() == false )
                SW_LOG_ERROR_ID( "LoadingScreen.RetryNotRequested", "The scene '%#' could not be requested again", pLevelName->c_str() );
        } ) );
    }

    bool LoadingScreenSubsystem::isShowingLoadFailure() const
    {
        return _loadFailureDialog.find() != nullptr;
    }

    void LoadingScreenSubsystem::onSaveGameSaved( const SaveGameSavedEvent& event )
    {
        _saveFailureDialog.reset();
        if ( event._bSuccess || isUIReady() == false )
            return;
        const shared_ptr<const string> pSlot = sw::make_shared<const string>( event._slot );
        _saveFailureDialog                   = LoadingScreenSubsystemInternal::openRetryDialog( *_pUISubsystem, SW_LOCKEYREF( "SaveGame", "SaveFailedTitle" ), SW_LOCKEYREF( "SaveGame", "SaveFailedMessage" ),
                                                                                                SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pSlot]( ConfirmDialogResult result )
        {
            SaveGameSubsystem* const pSlots = GameInstanceSubsystem::findSubsystem<SaveGameSubsystem>();
            if ( result == ConfirmDialogResult::Accepted && pSlots != nullptr )
                (void)pSlots->save( *pSlot ); // 또 지면 그 이벤트가 다시 알린다
        } ) );
    }

    void LoadingScreenSubsystem::onSaveGameLoaded( const SaveGameLoadedEvent& event )
    {
        _saveFailureDialog.reset();
        // 세이브의 씬이 열리지 않아 진 것은 씬 로드 실패 알림이 이미 말한다.
        const bool bNothingToReport = event._bSuccess || event._bSuperseded || isShowingLoadFailure();
        if ( bNothingToReport || isUIReady() == false )
            return;
        const shared_ptr<const string> pSlot = sw::make_shared<const string>( event._slot );
        _saveFailureDialog                   = LoadingScreenSubsystemInternal::openRetryDialog( *_pUISubsystem, SW_LOCKEYREF( "SaveGame", "LoadFailedTitle" ), SW_LOCKEYREF( "SaveGame", "LoadFailedMessage" ),
                                                                                                SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pSlot]( ConfirmDialogResult result )
        {
            SaveGameSubsystem* const pSlots = GameInstanceSubsystem::findSubsystem<SaveGameSubsystem>();
            if ( result == ConfirmDialogResult::Accepted && pSlots != nullptr )
                (void)pSlots->load( *pSlot ); // 맡기지 못하면 `load` 가 알린다
        } ) );
    }

    bool LoadingScreenSubsystem::isShowingSaveFailure() const
    {
        return _saveFailureDialog.find() != nullptr;
    }

    LoadingScreenSubsystem::~LoadingScreenSubsystem() = default;

    bool LoadingScreenSubsystem::isUIReady() const
    {
        return _pUISubsystem != nullptr && _pUISubsystem->isInitialized();
    }

    void LoadingScreenSubsystem::linkUISystem( UISubsystem* pUISystem )
    {
        if ( _pUISubsystem == pUISystem )
            return;
        closeScreens();
        _pUISubsystem = pUISystem;
    }

    void LoadingScreenSubsystem::setSettings( const Settings& settings )
    {
        _settings = settings;
        _tipRandom.setSeed( settings._tipSeed );
    }

    bool LoadingScreenSubsystem::beginLoading()
    {
        _shownSeconds     = 0.0f;
        _loadedFrameCount = 0;
        if ( isUIReady() == false || _settings._documentPath.isSet() == false )
            return false; // 문서를 적지 않은 게임은 로딩 화면이 없다(gamesettings 의 `loadingScreen`)
        if ( findLoadingScreen() != nullptr )
            return true;
        _loadingScreen    = UIOwnedScreen( *_pUISubsystem, _pUISubsystem->openScreen<LoadingScreen>( _settings._documentPath.get() ) );
        UIScreen* pScreen = findLoadingScreen();
        if ( pScreen == nullptr )
        {
            SW_LOG_WARNING_ID( "LoadingScreen.LoadingScreenCouldNot", "The loading screen '%#' could not be opened - loading continues without it", _settings._documentPath.c_str() );
            return false;
        }
        if ( pScreen->getDesc()._layer != UILayer::Loading )
            SW_LOG_WARNING_ID( "LoadingScreen.LoadingScreenNotLoading", "The loading screen '%#' is not on the Loading layer - it does not cover the other screens", _settings._documentPath.c_str() );
        pScreen->setViewModel( &_viewModel );
        _viewModel.setProgress( nullopt );
        _spinnerAngle = 0.0f;
        applyTip();
        return true;
    }

    void LoadingScreenSubsystem::update( float32 deltaSeconds, bool bLoading, optional<float32> loadProgress, ScreenTransitionSubsystem& transition )
    {
        UIScreen* pScreen = findLoadingScreen();
        if ( pScreen != nullptr )
        {
            _shownSeconds += deltaSeconds;
            _viewModel.setProgress( loadProgress );
            // 새 씬의 첫 프레임들은 PSO 를 만드는 동안 물체 · 조명이 빠진다. 그 답은 렌더 스레드가 그 씬을 그린 뒤에 오므로 밀린 패킷 수만큼 먼저 기다린다.
            // 언리얼에서 로딩 화면이 `FShaderPipelineCache::NumPrecompilesRemaining` 을 보는 자리다. 만들기는 끝나거나 실패로 끝나 시한을 두지 않는다.
            _loadedFrameCount         = bLoading ? 0u : _loadedFrameCount + 1u;
            const bool bSceneNotDrawn = _loadedFrameCount <= CaptureReadiness::getAnswerDelayFrames();
            const bool bSceneNotReady = bSceneNotDrawn || CaptureReadiness::isCompilingShaders( SceneKey::makeActive() );
            const bool bMinimumLeft   = _shownSeconds < _settings._minimum.toSecondsFloat32();
            const bool bSkipHold      = DeterministicRunUtil::getRunPolicy().shouldSkipLoadingScreenMinimum(); // 자동화는 PSO 를 같은 프레임에 끝내므로 기다릴 것도 없다
            const bool bHold          = bSkipHold == false && ( bSceneNotReady || bMinimumLeft );
            if ( bLoading || bHold )
            {
                _spinnerAngle = MathUtil::fmod( _spinnerAngle + kSpinnerRadiansPerSecond * deltaSeconds, MathUtil::kPi * 2.0f );
                static const hashed_string s_spinnerName( kSpinnerWidgetName );
                Widget*                    pSpinner = pScreen->getTree().findWidgetByName( s_spinnerName );
                if ( pSpinner != nullptr )
                {
                    WidgetRenderTransform transform = pSpinner->getRenderTransform();
                    transform._angle                = Radians::fromRadians( _spinnerAngle );
                    pSpinner->setRenderTransform( transform );
                }
            }
            else
            {
                // 닫고 검은 화면에서 씬으로 돌아온다 — 페이드는 Overlay 층이라 입력을 막지 않는다. 화면을 덮은 전환이 있으면 그 전환이 제 효과로 드러낸다.
                _loadingScreen.reset();
                transition.fadeInFromBlack( ScreenEffectDef{} );
            }
        }
        syncFadeOverlay( transition );
    }

    bool LoadingScreenSubsystem::loadTipsFromAsset( const AssetID& assetID, vector<string>& outListTip )
    {
        outListTip.clear();
        const shared_ptr<const LoadingTipsRead> pRead = SharedAssetCache<LoadingTipsRead>::loadRetained( assetID.view() ).snapshot();
        if ( pRead == nullptr )
            return false; // 읽기가 까닭을 남겼다
        outListTip = pRead->_listTip;
        return true;
    }

    bool LoadingScreenSubsystem::loadTipsFromDetachedText( string_view xmlText, string_view sourceName, vector<string>& outListTip )
    {
        outListTip.clear();
        return DataDocumentUtil::loadDetachedDocument( xmlText, sourceName, "LoadingTips", [&outListTip]( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
        { return LoadingScreenSubsystemInternal::readTips( document, root, context, outListTip ); } );
    }

    bool LoadingScreenSubsystem::isShowing() const
    {
        return findLoadingScreen() != nullptr;
    }

    UIScreen* LoadingScreenSubsystem::findLoadingScreen() const
    {
        return _loadingScreen.find();
    }

    UIScreen* LoadingScreenSubsystem::findFadeScreen() const
    {
        return _fadeScreen.find();
    }

    void LoadingScreenSubsystem::closeScreens()
    {
        _loadFailureDialog.reset();
        _saveFailureDialog.reset();
        _loadingScreen.reset();
        _fadeScreen.reset();
    }

    void LoadingScreenSubsystem::syncFadeOverlay( const ScreenTransitionSubsystem& transition )
    {
        const ScreenTransitionSubsystem::Fade& fade    = transition.getFade();
        const float32                          alpha   = fade.getOverlayAlpha();
        UIScreen*                              pScreen = findFadeScreen();
        if ( alpha <= 0.0f )
        {
            _fadeScreen.reset();
            return;
        }
        if ( pScreen == nullptr )
        {
            if ( isUIReady() == false )
                return;
            _fadeScreen = UIOwnedScreen( *_pUISubsystem, _pUISubsystem->openScreen<UIScreen>( _pUISubsystem->getEngineDefaultAssets()._uiScreenFade.get() ) );
            pScreen     = findFadeScreen();
            if ( pScreen == nullptr )
                return;
        }
        BorderPanel* const pPanel = TypeCastUtil::castTo<BorderPanel>( pScreen->getTree().getRoot() );
        if ( pPanel == nullptr )
            return;
        const ScreenEffectDef& effect     = fade.getEffect();
        UIBrush                background = pPanel->getBackground();
        background._color                 = effect._color;
        pPanel->setBackground( background );

        // 와이프는 덮을 때 왼쪽 끝을, 드러낼 때 오른쪽 끝을 붙들고 너비를 바꾼다 — 판이 한 방향으로 지나간다.
        const bool            bWipe = effect._type == ScreenEffectType::Wipe;
        WidgetRenderTransform transform{};
        if ( bWipe )
        {
            transform._scale._x = MathUtil::saturate( alpha );
            transform._pivot._x = fade.getPhase() == FadePhase::FadingIn ? 1.0f : 0.0f;
        }
        pPanel->setRenderTransform( transform );
        pPanel->setOpacity( bWipe ? 1.0f : MathUtil::saturate( alpha ) );
    }

    void LoadingScreenSubsystem::applyTip()
    {
        _currentTip.clear();
        if ( _settings._listTip.empty() == false )
        {
            const int32 index = _tipRandom.nextInt( 0, static_cast<int32>( _settings._listTip.size() ) - 1 );
            _currentTip       = _settings._listTip[static_cast<size_t>( index )];
        }
        _viewModel.setTip( _currentTip );
    }
} // namespace sw

#include "LoadingScreenSubsystem.cpp.gen.inl"
