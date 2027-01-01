#include "pch.h"

#include "Game/Framework/Runtime/Instance/GameInstance.h"

#include "Core/Diagnostics/PhaseTimings.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/ScopedGameplayFrame.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Network/Session/NetMessageChannel.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/IContentConfiguration.h"
#include "Game/Framework/Runtime/Base/Flow/IGameInstanceClientExtension.h"
#include "Game/Framework/Runtime/Base/Flow/ILoadingScreen.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/IGameSettingsOverride.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureComponentSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalStoreBackendDesc.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Subsystem/TickableGameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDataWatcher.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Instance/CarriedState.h"
#include "Game/Framework/Runtime/Online/HTTP/TelemetryUploadSubsystem.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 세션 전 자리를 되살릴 때의 슬롯 이름입니다(`SaveGameLoadedEvent` · 로그). 파일 슬롯이 아니다. */
        constexpr const utf8* kPreSessionName = "session/before";

        /** @brief 플레이어 플랫폼 상태를 두는 폴더의 이름입니다(사용자 설정 파일 옆 `platform/<게임>/`). */
        constexpr const utf8* kPlatformFolderName = "platform";

        /**
         * @brief 플레이어 플랫폼(통계 · 업적 · 진행 파일)의 저장 자리를 열어 @p inoutStats 에 넣습니다. 열지 못하면 오류를 남기고 false 입니다.
         * @details 통계 카탈로그를 적지 않은 게임과 사용자 설정 파일이 없는 호스트는 열지 않고 true 다(플랫폼 없이 선다).
         *          저장 자리를 호스트가 정하므로 서브시스템은 받은 플랫폼만 쓴다 — 테스트가 임시 폴더의 플랫폼을 넣는 입구(`setPlatform`)와 같은 길이다.
         */
        [[nodiscard]] bool openPlayerPlatform( const GameSettings& settings, const GameConfig& gameConfig, PlayerStatsSubsystem& inoutStats )
        {
            const UserSettingsSubsystem* const pUserSettings = GameInstanceSubsystem::findSubsystem<UserSettingsSubsystem>();
            // 전용 서버에는 설정 객체가 있어도 기동 단계(`kClient`)가 돌지 않아 저장 자리가 비어 있다 — 객체의 유무가 아니라 자리로 가른다.
            const bool bUserFile = pUserSettings != nullptr && pUserSettings->getUserFilePath().empty() == false;
            if ( settings._statCatalog.isSet() == false || bUserFile == false )
                return true;
            const string       gameName = gameConfig._gameName;
            const AbsolutePath folder   = pUserSettings->getUserFilePath().getParent().join( kPlatformFolderName ).join( gameName );
            // 플랫폼 상태는 세이브와 다른 자리에 둔다(스토어 계정의 몫, 스팀 클라우드 자리). 봉인 없는 슬롯만 써서 암호 인터페이스를 받지 않는다.
            const LocalStoreBackendDesc::Desc config{ LocalStoreBackendDesc::kFileBackendName, LocalStoreLocation::absolute( folder ) };
            expected<unique_ptr<ILocalStore>> store = LocalStoreBackendDesc::createLocalStore( gameName, config, LocalSealContext{} );
            if ( store.has_value() == false )
            {
                SW_LOG_ERROR_ID( "PlayerStatsSubsystem.PlatformStoreNotOpened", "Player stats: the local platform store in '%#' could not be opened: %#", folder.c_str(), store.error() );
                return false;
            }
            inoutStats.setPlatform( make_unique<LocalPlatformServices>( std::move( *store ) ) );
            return true;
        }
    } // namespace

    struct GameInstance::StateHostPort final : IGameStateHost
    {
        GameInstance& _owner;
        CarriedState  _carried; ///< 월드 이동이 데려가는 중인 상태

        explicit StateHostPort( GameInstance& owner )
            : _owner{ owner }
            , _carried{}
        {
        }

        bool captureSnapshot( SerializePurpose purpose, vector<uint8>& outBytes ) override { return _owner.captureSnapshot( purpose, outBytes ); }
        bool captureSuspendedScene( vector<uint8>& outSnapshot, SaveBody* pOutSaveBody ) override { return _owner.captureSuspendedScene( outSnapshot, pOutSaveBody ); }
        bool restoreSnapshot( SerializePurpose purpose, const vector<uint8>& inBytes, unordered_map<uint64, uint64>* pOutMapObjectID ) override
        {
            return _owner.restoreSnapshot( purpose, inBytes, pOutMapObjectID );
        }
        void                 beginRestore( SerializePurpose purpose, const vector<uint8>& inBytes ) override { _owner.beginRestore( purpose, inBytes ); }
        StateRestoreProgress advanceRestore( const FrameTimeBudget& budget ) override { return _owner.advanceRestore( budget ); }
        bool                 isInServerWorld() const override { return _owner.isInServerWorld(); }
        SaveBlockList&       getSaveBlockList() override { return _owner.getSaveBlockList(); }
        optional<int32>      findGameDay() const override
        {
            const GameStateComponent* const pState = GameStateComponent::findOpen( game::ActiveSceneUtil::findActiveObjectManager() );
            if ( pState == nullptr )
                return nullopt;
            return pState->getClock().getDay();
        }
        // 월드 흐름은 활성 씬이 있을 때만 부른다.
        bool captureCarried( bool bProgress, bool bPlayer ) override { return _carried.capture( *game::ActiveSceneUtil::findActiveObjectManager(), bProgress, bPlayer ); }
        bool applyCarried( TeleportType teleport ) override
        {
            const CarriedState carried = std::move( _carried );
            _carried                   = CarriedState{};
            return carried.apply( *game::ActiveSceneUtil::findActiveObjectManager(), teleport );
        }
        bool placePlayersAt( const GameObject& entrance, const GameObject* pTraveler, TeleportType teleport ) override
        {
            return CarriedState::placePlayersAt( *game::ActiveSceneUtil::findActiveObjectManager(), entrance, pTraveler, teleport );
        }
        bool isRemotePlayer( const GameObject& traveler ) const override
        {
            const PawnComponent* const pPawn = findPawnObject( traveler ).getComponent<PawnComponent>();
            return pPawn != nullptr && pPawn->getInputPeer() != 0;
        }
        void holdView( const GameObject* pTraveler, const CatalogKey<CameraPresetDef>& preset ) override
        {
            CameraViewRules rules;
            rules._preset = preset;
            for ( CameraDirectorComponent* const pDirector : collectViews( pTraveler ) )
            {
                // 붙든 쪽은 디렉터 자신이다 — 디렉터가 사라지면 함께 풀리고, 볼륨 · 좌석이 붙든 것과 섞이지 않는다.
                if ( preset.empty() )
                    pDirector->releaseContext( pDirector->getHandle() );
                else
                    pDirector->holdContext( pDirector->getHandle(), hashed_string{}, rules );
            }
        }
        void selectView( const GameObject* pTraveler, const CatalogKey<CameraPresetDef>& preset ) override
        {
            for ( CameraDirectorComponent* const pDirector : collectViews( pTraveler ) )
            {
                (void)pDirector->selectPreset( preset.key() ); // 없는 프리셋은 그쪽이 알린다. 미니게임이 좁힌 시점은 그대로 둔다
            }
        }

    private:
        /** @brief 이동하는 오브젝트 @p traveler 의 폰 오브젝트입니다 — 조종자면 쥔 폰, 폰이면 그대로다. */
        static const GameObject& findPawnObject( const GameObject& traveler )
        {
            const GameObject* const pPawnObject = PawnComponent::findPawnObject( traveler );
            return pPawnObject != nullptr ? *pPawnObject : traveler;
        }
        static vector<CameraDirectorComponent*> collectViews( const GameObject* pTraveler )
        {
            vector<CameraDirectorComponent*> listDirector;
            const GameObjectManager* const   pManager = game::ActiveSceneUtil::findActiveObjectManager();
            if ( pManager != nullptr )
                CameraDirectorComponent::collectViewDirectors( *pManager, pTraveler != nullptr ? findPawnObject( *pTraveler ).getHandle() : GameObjectHandle{}, listDirector );
            return listDirector;
        }
    };

    GameInstance::GameInstance()
        : GameInstance( make_unique<LocalStoreSubsystem>() )
    {
    }

    GameInstance::GameInstance( unique_ptr<LocalStoreSubsystem> localStore )
        : _gamePack{}
        , _pWindow{ nullptr }
        , _stateSnapshot{}
        , _saveBlockList{}
        , _pStateHost{ make_unique<StateHostPort>( *this ) }
        , _netClientSaveBlock{}
        , _clientSessionOpening{}
        , _windowLifecycle{}
        , _preSessionSave{}
        , _gameScope{}
        , _pItemCatalog{}
        , _pAppearanceDatabase{}
        , _pAppearanceWatcher{}
        , _pAutosave{}
        , _pGameFeatureScope{}
        , _loadedAudioEvents{}
        , _listBoundCatalog{}
        , _listFollowedService{}
        , _bStarted{ SW_FALSE }
        , _bDerivedEntered{ SW_FALSE }
        , _bInputMapLoaded{ SW_FALSE }
        , _bSecuritySet{ SW_FALSE }
    {
        // 인스턴스 서브시스템 — initialize 가 onInitialize 앞에 초기화하고 shutdown 이 onShutdown 뒤에 역순으로 종료한다.
        ScreenTransitionSubsystem& screenTransition = _gameScope.emplaceSubsystem<ScreenTransitionSubsystem>();
        // 로딩 화면은 클라이언트 전용 부분이 세운다 — 그 소스를 짓지 않는 전용 서버에는 없다(`IGameInstanceClientExtension`).
        IGameInstanceClientExtension* const pClientExtension = IGameInstanceClientExtension::find();
        ILoadingScreen* const               pLoadingScreen   = pClientExtension != nullptr ? pClientExtension->emplaceLoadingScreen( _gameScope ) : nullptr;
        // 씬 흐름은 이 인스턴스의 gamesettings(`_gamePack` — 범위보다 먼저 선 멤버)와 두 형제를 빌려 든다.
        const GameSceneSubsystem& sceneFlow = _gameScope.emplaceSubsystem<GameSceneSubsystem>( _gamePack._data, screenTransition, pLoadingScreen, _saveBlockList );
        // 로컬 저장소(세이브 슬롯)는 게임 범위 하나다 - 게임 상태 세이브 · 자동 저장 · 계정 장치 비밀이 함께 쓴다.
        LocalStoreSubsystem& store = _gameScope.addSubsystem( std::move( localStore ) );
        // 연령 등급 · 기기 연령 기록 — 저장소 위에 선다. 기기 주인의 설정이라 전용 서버에는 없다(있으면 서버 기기의 "나이 모름"이 모든 접속자를 막는다).
        if ( pClientExtension != nullptr )
            _gameScope.emplaceSubsystem<ContentRatingSubsystem>( store, _gamePack._data );
        // 게임 상태 세이브 슬롯(저장 · 불러오기 · 깨진 복원의 세이브 막기)은 저장소 · 씬 흐름 위에 선다.
        _gameScope.emplaceSubsystem<SaveGameSubsystem>( *_pStateHost, _gameScope, _gamePack._data, _saveBlockList );
        // 온라인 세션은 키트 클라이언트를 묶을 뿐 연결은 게임이 연다 - 온라인을 쓰지 않는 게임에는 비용이 없다.
        _gameScope.emplaceSubsystem<OnlineSessionSubsystem>( _gamePack._data );
        // 텔레메트리 · 크래시 업로드는 gamesettings 에 끝점이 있을 때만 엔진 업로더에 HTTP 클라이언트를 끼운다 - 없으면 아무 일도 하지 않는다.
        _gameScope.emplaceSubsystem<TelemetryUploadSubsystem>( _gamePack._data );
        // 플레이어 통계 · 업적은 gamesettings 에 통계 카탈로그가 있을 때만 선다 - 플랫폼 서비스(지금은 로컬 구현)까지 잇는다.
        _gameScope.emplaceSubsystem<PlayerStatsSubsystem>( _gamePack._data );
        // 게임 기능이 붙이는 컴포넌트의 규칙 — 기능 범위(게임 · 미니게임)보다 먼저 서고 늦게 사라진다.
        _gameScope.emplaceSubsystem<GameFeatureComponentSubsystem>();
        // 미니게임 흐름은 늘 선다(미니게임을 쓰지 않는 게임에서는 아무 일도 안 한다) — 들어갈 때 게임 기능을 이 게임 범위에 걸고 나올 때 거두며, 종료가 `onShutdown` 뒤에 켜진 것을 끈다.
        _gameScope.emplaceSubsystem<MinigameSubsystem>( _gameScope, _gamePack, *_pStateHost );
        // 월드 이동도 늘 선다(월드 파일이 없는 게임에서는 아무 일도 안 한다) — 떠난 곳의 상태를 인스턴스가 사는 동안 들고, 세이브 봉투의 머리에 실린다.
        _gameScope.emplaceSubsystem<WorldSubsystem>( _gameScope, _gamePack, *_pStateHost );
        // 리플레이 기록 세션(언리얼 `UReplaySubsystem`) — 기록하지 않으면 프레임마다 포인터 하나만 본다.
        ReplaySubsystem& replay = _gameScope.emplaceSubsystem<ReplaySubsystem>( *_pStateHost, sceneFlow );
        // 서버 씨앗은 바닥(`WorldSeed::makeForWorld`)이 이 칸으로 알린다. 바닥은 리플레이 형식을 모른다.
        [[maybe_unused]] const bool bSeedSinkExposed = _gameScope.exposeMember<WorldSeedSink>( replay, replay.getWorldSeedSink() );
        SW_ASSERT( bSeedSinkExposed );
        // 재생 막대는 UI 라 클라이언트 전용 부분이 세운다(전용 서버에는 없다).
        if ( pClientExtension != nullptr )
            pClientExtension->emplaceReplayBarHost( _gameScope, replay );
    }

    IGameStateHost& GameInstance::getStateHost()
    {
        return *_pStateHost;
    }

    GameInstance::~GameInstance()
    {
        // shutdown 을 거치지 않고 지워져도 지금 범위가 지운 범위를 가리키지 않게 한다(범위에 건 자신도 함께 떨어진다).
        detachGameScope();
    }

    void GameInstance::detachGameScope()
    {
        SubsystemCollection* pCurrent = GameInstanceSubsystem::findGameScope();
        if ( pCurrent == &_gameScope )
        {
            // 이어 둔 앞 범위로 되돌린다(테스트가 건 범위). 게임 범위만 상위로 잇므로 그 범위는 SubsystemCollection 이다.
            GameInstanceSubsystem::setGameScope( static_cast<SubsystemCollection*>( const_cast<ISubsystemLocator*>( _gameScope.getParentScope() ) ) );
        }
        else if ( pCurrent != nullptr && pCurrent->getParentScope() == &_gameScope )
        {
            // 이 인스턴스 위에 테스트 범위(`ScopedGameScope`)가 이어졌다 — 지워질 이 범위 대신 이 범위의 상위를 잇게 한다. 인스턴스는 프로세스에 하나라 새 인스턴스가 잇는 일은 없다.
            pCurrent->setParentScope( _gameScope.getParentScope() );
        }
        _gameScope.setParentScope( nullptr );
    }

    void GameInstance::reportScopedSubsystemConflict( uint64 typeHash ) const
    {
        SW_LOG_ERROR_ID( "GameInstance.GameScopedServiceAlready", "Game scoped service %# is already bound to another instance - two kits share one service type", typeHash );
    }

    bool GameInstance::validateEngineSubsystems( const GenericWindow* pWindow )
    {
        // 네트워크 세션은 필수 엔진 서비스다(`SW_SUBSYSTEM_SLOT( NetSessionSubsystem, Required, GameVisible )`, 게임 노출). 없으면 세션 없이 조용히 도는 대신 아무것도 걸기 전에 멈춘다.
        if ( GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>() == nullptr )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameInstanceCannotStart", "Game instance cannot start - the required engine service NetSessionSubsystem is not bound to the game services" );
            return false;
        }
        // UI(입력 포획 창구로 본다) · 사용자 설정은 Client 호스트 서브시스템다. 창이 있는 호스트(클라이언트)에 없으면 호스트의 결함이라 멈춘다 — 타이틀 명령 · 설정 재적용을 조용히 건너뛰지 않는다.
        const bool bClientServiceMissing = GameInstanceSubsystem::findSubsystem<IInputCaptureQuery>() == nullptr || GameInstanceSubsystem::findSubsystem<UserSettingsSubsystem>() == nullptr;
        if ( pWindow != nullptr && bClientServiceMissing )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameInstanceCannotStart2", "Game instance cannot start - a windowed (client) host must bind the engine services UISubsystem and UserSettingsSubsystem to the game services" );
            return false;
        }
        return true;
    }

    bool GameInstance::initialize( GenericWindow* pWindow )
    {
        // 프로세스당 하나다 — 다른 인스턴스가 돌면 아무것도 걸지 않고 멈춘다(앞 인스턴스의 지금 범위 · 서비스를 덮지 않는다).
        // 인스턴스는 기동 때 자기 게임 범위에 자신을 건다 — 도는 인스턴스는 지금 게임 범위에서 찾는다(정적 칸을 두지 않는다. 언리얼 `UGameInstance` 도 월드 문맥이 든다).
        const GameInstance* const pRunning = GameInstanceSubsystem::findSubsystem<GameInstance>();
        if ( pRunning != nullptr && pRunning != this )
        {
            SW_LOG_ERROR_ID( "GameInstance.SecondGameInstance", "Game instance cannot start - another game instance is running in this process (one per process; the host shuts the old one down first)" );
            return false;
        }
        // 필수 엔진 서비스가 없으면 아무것도 걸기 전에 멈춘다. 쓰는 곳(입력 맵 · 세션 명령 · 설정 재적용)은 그 자리에서 게임 창구로 찾는다.
        if ( validateEngineSubsystems( pWindow ) == false )
            return false;
        _pWindow = pWindow;
        if ( startInstance() == false )
        {
            // 되감기는 한 길이다 — 세운 만큼만 거두는 종료가 같은 일을 한다. 호스트는 이 인스턴스를 부순다(`ModuleInstanceUtil::createInstance`).
            SW_LOG_ERROR_ID( "GameInstance.GameInstanceRolledBack", "Game instance did not start - everything it set up is rolled back (see the error above)" );
            shutdown();
            return false;
        }
        _bStarted = SW_TRUE;
        if ( _pWindow != nullptr )
            _windowLifecycle = _pWindow->registerLifecycleListener( SW_DELEGATE_METHOD( WindowLifecycleDelegate, &GameInstance::onWindowLifecycle, this ) );
        // 창이 없는 호스트에는 UI 가 없다 — UI 전역 명령 표도 쓰지 않는다. 파생 초기화 뒤에 건다("타이틀로" 는 첫 씬을 요청한 뒤의 일이다).
        if ( IGameInstanceClientExtension* const pClientExtension = IGameInstanceClientExtension::find() )
        {
            pClientExtension->registerSessionCommands( getSubsystem<GameSceneSubsystem>() );
            pClientExtension->offerRefusedStatsDiscard(); // 기동에서 읽지 못한 통계 · 업적 파일은 묻지 않으면 실행마다 저장되지 않는다
        }

        // 플레이어 설정을 다시 넣는다. 언어 팩과 입력 맵(키 바인딩, 누르기/토글)은 위에서 막 생겼고, 엔진 기동 때의 적용은 그 대상이 없을 때 한 것이다.
        // 액션을 더 늦게(컴포넌트 시작 때) 만드는 게임은 그 뒤에 `UserSettingsSubsystem::reapplyAll` 을 부른다. 창이 없는 호스트(전용 서버 · 테스트 하네스)는 플레이어 설정을
        // 다시 넣을 대상이 없다 — 하네스가 개발자의 저장된 설정을 테스트 프로세스의 변수에 넣지 않게 창으로 가른다.
        UserSettingsSubsystem* const pUserSettings = GameInstanceSubsystem::findSubsystem<UserSettingsSubsystem>();
        if ( _pWindow != nullptr && pUserSettings != nullptr )
            pUserSettings->reapplyAll();
        return true;
    }

    bool GameInstance::startInstance()
    {
        // 자동화는 단계마다 인스턴스를 새로 세운다. 그 0.2 초 남짓을 어느 단계가 쓰는지 한 줄로 남긴다.
        PhaseTimings timings;
        timings.begin();
        configureGamePack( _gamePack );
        const GameConfig* const pGameConfig = GameInstanceSubsystem::findSubsystem<const GameConfig>();
        if ( pGameConfig == nullptr )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameInstanceCannotStart3", "Game instance cannot start - the required engine service GameConfig is missing from the game services" );
            return false;
        }
        _gamePack._packRoot = pGameConfig->_packRoot;
        // *.gamesettings.xml 은 필수다. 못 읽으면 기본값으로 서지 않고 게임 초기화를 멈춘다.
        if ( loadGameSettings() == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameInstanceCannotStart4", "Game instance cannot start - gamesettings could not be loaded from pack '%#'", _gamePack._packRoot.c_str() );
            return false;
        }
        timings.mark( "gameSettings" );
        // 이 인스턴스의 범위를 지금 게임 범위로 건다 — 파생의 onInitialize 가 거는 카탈로그와 이 설정을 게임 서비스가 찾는다.
        // 앞 범위(테스트가 건 범위 · 리로드에서 아직 안 내려간 옛 인스턴스의 범위)를 상위로 이어, 거기 걸린 것도 찾힌다.
        if ( GameInstanceSubsystem::findGameScope() != &_gameScope )
            _gameScope.setParentScope( GameInstanceSubsystem::findGameScope() );
        GameInstanceSubsystem::setGameScope( &_gameScope );
        // 자신도 건다 — 도는 인스턴스는 지금 게임 범위에서 찾는다(`GameInstanceSubsystem::findSubsystem<GameInstance>()`).
        const bool bScopeRegistered = registerScopedSubsystem( this ) && registerScopedSubsystem( &_gamePack._data ) && registerScopedSubsystem( &_saveBlockList );
        if ( bScopeRegistered == false || applyPackConfig() == false )
            return false;
        timings.mark( "localizationAndInputMap" );
        // 플레이어 플랫폼의 저장 자리는 서브시스템 기동 앞에 연다 — `PlayerStatsSubsystem::initializeSubsystem` 이 받은 플랫폼으로 통계를 읽는다.
        if ( openPlayerPlatform( _gamePack._data, *pGameConfig, getSubsystem<PlayerStatsSubsystem>() ) == false )
            return false;
        // 인스턴스 서브시스템을 onInitialize 앞에 세운다(의존 순서: 화면 전환 · 로딩 화면 → 씬 흐름) — 씬 흐름이 씬 로드 받아들임 알림을 걸어 첫 씬 요청(`startFirstScene`)이
        // 로딩 화면을 띄우고, 파생이 네트워크 역할을 보고 키트 처리기를 단다. 하나라도 서지 않으면(로딩 팁 파일을 못 읽었다) 게임을 띄우지 않는다 — 파생 초기화도 부르지 않는다.
        if ( _gameScope.initializeAll( SubsystemHostMask::All ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameInstanceSubsystemsDid", "Game instance subsystems did not all initialize: %#", _gameScope.getError().c_str() );
            return false;
        }
        timings.mark( "subsystems" );
        // 네트워크 세션은 엔진 수명이다 — 처음이면 실행 인자로 열고, 리로드로 다시 선 인스턴스는 열린 세션을 이어받는다(클라이언트가 끊기지 않는다).
        // 서버 · 클라이언트로 띄웠는데 열지 못하면(틀린 인자 · 포트 사용 중) 혼자 하는 게임으로 서지 않는다.
        // 티켓 게임 포트가 쓸 암호 제공자(OpenSSL)는 GameFramework 에 있어 Engine 이 모른다 — 세션을 열기 전에 넣는다.
        // 콘텐츠 구성(켠 모드)은 세션을 열기 전에 정한다 — 그 해시가 와이어 버전에 섞여 구성이 다른 상대가 핸드셰이크에서 갈린다.
        if ( onPrepareContent( ContentPreparationKey{} ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.ContentNotPrepared", "Game instance cannot start - the content configuration (mods) could not be prepared (see the error above)" );
            return false;
        }
        // 복제 타입도 세션을 열기 전에 정한다 — 그 스키마 해시가 같은 함수로 와이어 버전에 섞인다(`NetSessionSubsystem::combineWireContent`).
        NetMessageChannel replicatedChannel;
        if ( onRegisterReplicatedTypes( replicatedChannel ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.ReplicatedTypesNotRegistered", "Game instance cannot start - a replicated type could not be registered (see the error above)" );
            return false;
        }
        const IContentConfiguration* const pContent = GameInstanceSubsystem::findSubsystem<IContentConfiguration>();
        NetSessionWireContent              wireContent;
        wireContent._contentConfigHash    = pContent != nullptr ? pContent->getContentConfigHash() : 0;
        wireContent._replicatedSchemaHash = replicatedChannel.computeSchemaHash();
        NetSessionSubsystem& netSession   = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>(); // `validateEngineSubsystems` 가 있음을 확인했다
        netSession.getConnectSecurity().setProvider( &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() );
        _bSecuritySet         = SW_TRUE;
        _clientSessionOpening = netSession.onClientOpening().add( SW_DELEGATE_METHOD( Delegate<void()>, &GameInstance::onClientSessionOpening, this ) );
        if ( netSession.openFromLaunch( wireContent ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameInstanceCannotStart5", "Game instance cannot start - the net session asked for by the launch arguments or the server config did not open" );
            return false;
        }
        // 열린 세션의 창구 · 라우터 · 역할을 씬 매니저에 건다 — 이 뒤에 받아들이는 씬(월드)마다 넷 링크가 올라 컴포넌트가 자기 씬에서 찾는다. 세션이 없으면 걸지 않는다(혼자 하는 게임).
        if ( netSession.isActive() )
        {
            SceneSubsystem* pLinkSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
            if ( pLinkSceneManager != nullptr )
                pLinkSceneManager->setNetContext( netSession.makeNetLink() );
        }
        timings.mark( "contentAndNetSession" );
        // 사운드 이벤트는 gamesettings 가 기준이다. 적었는데 못 읽으면 게임을 띄우지 않는다(소리 없이 진행하지 않는다). 입력 맵을 적었는데 입력 서비스가 없어도 같다.
        const bool bDataLoaded = loadAudioEvents() && loadDeclaredCharacterData();
        if ( bDataLoaded == false || startAutosave() == false )
            return false;
        timings.mark( "audioAndCharacterData" );
        updateNetSaveBlock();
        _bDerivedEntered = SW_TRUE;
        if ( onInitialize() == false )
            return false;
        timings.mark( "derived" );
        // 게임 범위 기능(gamesettings `gameFeatures`)은 파생 초기화 뒤 · 첫 씬 전에 켠다 — 첫 씬부터 그 카탈로그를 읽는다. 못 켜면 필수 데이터처럼 게임을 띄우지 않는다.
        if ( activateGameFeatures() == false )
            return false;
        timings.mark( "gameFeatures" );
        // 게임 모듈이 이 인스턴스 범위에 등록한 부분(클라이언트 전용 · 개발 전용)은 카탈로그와 게임 기능이 다 선 뒤에 세운다. 첫 씬을 대신할 수 있어 그 요청보다 먼저다.
        if ( GameInstanceSubsystem::getSubsystem<ModuleRegistrationHostSubsystem>().mountGameInstance( _gameScope ) == false )
            return false;
        timings.mark( "moduleSubsystems" );
        // 월드 목록은 첫 씬 전에 읽어 둔다 — 첫 플레이 프레임이 이웃 월드를 찾는다. 모드(`onPrepareContent`)와 게임 기능이 선 뒤라 팩과 조건 플래그가 다 있다.
        if ( getSubsystem<WorldSubsystem>().preloadCatalogs() == false )
            return false;
        timings.mark( "worldCatalogs" );
        bool bOwnFirstScene = false;
        _gameScope.visitMounted<IGameClientSubsystem>( [&bOwnFirstScene]( const IGameClientSubsystem& subsystem )
        { bOwnFirstScene = bOwnFirstScene || subsystem.hasOwnFirstScene(); } );
        if ( bOwnFirstScene == false )
            startFirstScene();
        timings.mark( "firstScene" );
        SW_LOG_INFO_ID( "GameInstance.StartPhases", "게임 인스턴스 시작 단계: %#", timings.describe() );
        return true;
    }

    template <class TVisit>
    void GameInstance::visitTickableSubsystems( TVisit&& visit ) const
    {
        _gameScope.visitMounted<IGameClientSubsystem>( visit );
        _gameScope.visitMounted<IGameDevSubsystem>( visit );
    }

    void GameInstance::startFirstScene()
    {
        // 실행 전역 변수 `gv_firstMinigame` 는 첫 씬(`gv_firstScene` > 타이틀 > 시작 맵)보다 위다 — 그 미니게임의 맵으로 들어간다. 지면 씬 없이 오류로 남는다(다른 씬으로 대신하지 않는다).
        if ( getSubsystem<MinigameSubsystem>().enterFirstMinigame() )
            return;
        (void)getSubsystem<GameSceneSubsystem>().requestFirstScene(); // 실패는 씬 흐름이 알리고, 다시 선 인스턴스는 살아 있는 씬을 쓴다
    }

    void GameInstance::onWindowLifecycle( const WindowLifecycleEvent event )
    {
        if ( event != WindowLifecycleEvent::AppSuspended )
            return;
        // 종료(`shutdown`)가 쓰는 것을 여기서도 쓴다 — 종료 때 쓰는 값을 더하면 두 곳에 건다.
        if ( _pAutosave != nullptr )
            (void)_pAutosave->notifyQuit();
        PlayerStatsSubsystem& stats = getSubsystem<PlayerStatsSubsystem>();
        (void)stats.save();                                                                                           // 통계가 없는 게임 · 호스트는 아무것도 쓰지 않는다
        stats.update();                                                                                               // 플랫폼에 모아 둔 쓰기를 내보낸다
        if ( ContentRatingSubsystem* const pRating = GameInstanceSubsystem::findSubsystem<ContentRatingSubsystem>() ) // 전용 서버에는 없다
            pRating->savePlayTime();
    }

    void GameInstance::shutdown()
    {
        _windowLifecycle.reset();
        // 다 선 인스턴스만 종료 저장을 맡긴다 - 씬이 살아 있는 동안 맡기고 쓰기는 저장소가 끝낸다. 정책이 끄면(`quit`) 맡기지 않는다. 되감기(서다 멈춤)는 저장할 게임이 없다.
        if ( _pAutosave != nullptr && _bStarted == SW_TRUE )
            (void)_pAutosave->notifyQuit();
        _netClientSaveBlock.reset();
        _clientSessionOpening.reset();
        _preSessionSave.clear();
        _stateSnapshot.discardRestore();                                // 나눠 하던 복원은 씬 전환과 함께 버려진다
        getSubsystem<GameSceneSubsystem>().unregisterSessionCommands(); // 걸지 않았으면(창이 없는 호스트 · 타이틀 씬 없음 · 되감기) 빈 구독이다
        // 게임이 세운 것을 보던 부분이라 파생보다 먼저 진다(남길 기록은 그 종료가 쓴다). 서다 멈춘 인스턴스는 매단 것이 없어 할 일이 없다.
        if ( ModuleRegistrationHostSubsystem* const pModuleHost = GameInstanceSubsystem::findSubsystem<ModuleRegistrationHostSubsystem>() )
            pModuleHost->unmountGameInstance( _gameScope );
        if ( _bDerivedEntered == SW_TRUE )
            onShutdown();
        _bDerivedEntered = SW_FALSE;
        _bStarted        = SW_FALSE;
        if ( _loadedAudioEvents.empty() == false )
        {
            GameSound::unloadEvents( _loadedAudioEvents );
            _loadedAudioEvents.clear();
        }
        // 인스턴스 서브시스템(씬 흐름 → 로딩 화면 · 전환)을 onShutdown 뒤에 내린다 — 씬 흐름이 받아들임 알림을 풀고 맡긴 로드를 잊는다.
        // 네트워크 세션은 엔진 수명이라 닫지 않는다(리로드를 넘어 연결을 지킨다).
        _gameScope.shutdownAll();
        // 게임 범위 기능은 미니게임 흐름(서브시스템)이 미니게임을 끈 뒤에 끈다 — 미니게임의 해제 검사는 이것이 켜진 채로 찍었다.
        if ( _pGameFeatureScope != nullptr )
            (void)_pGameFeatureScope->deactivate(); // 남은 것은 해제 검사가 오류로 알렸다
        _pGameFeatureScope.reset();
        // 제공자는 GameFramework 의 것이라 이 인스턴스가 내려가면 거둔다(다시 서는 인스턴스가 다시 넣는다). 열린 세션은 이미 받은 포인터로 계속 돈다.
        NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
        if ( _bSecuritySet == SW_TRUE && pNetSession != nullptr )
            pNetSession->getConnectSecurity().setProvider( nullptr );
        _bSecuritySet                = SW_FALSE;
        InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        if ( _bInputMapLoaded == SW_TRUE && pInput != nullptr )
            pInput->getInputMap().clear();
        _bInputMapLoaded = SW_FALSE;
        detachGameScope();
        // 범위를 뗀 뒤에 놓는다 — 걸어 둔 서비스(외형 · 아이템)를 찾는 쪽이 이제 없다.
        _pAppearanceWatcher.reset();
        _pAppearanceDatabase.reset();
        _pItemCatalog.reset();
        _pAutosave.reset();
        _pWindow = nullptr;
    }

    bool GameInstance::loadGameSettings()
    {
        if ( _gamePack.load() == false )
            return false;
        // 개발 구성의 실행 인자 덮어쓰기(로컬 수신기 · 로컬 서버로 끝점을 돌린다)가 서비스로 걸기 전에 고친다. 배포에는 창구가 없다.
        if ( IGameSettingsOverride* const pOverride = IGameSettingsOverride::find() )
            pOverride->apply( _gamePack._data );
        return true;
    }

    bool GameInstance::applyPackConfig()
    {
        const GameSettings& settings = _gamePack._data;

        // 게임의 로컬라이제이션 프로젝트를 올린다. 엔진 프로젝트는 엔진이 기동 때 올렸다.
        if ( settings._localizationProject.isSet() )
        {
            LocalizationSubsystem* pLocalization = GameInstanceSubsystem::findSubsystem<LocalizationSubsystem>();
            if ( pLocalization == nullptr )
            {
                SW_LOG_ERROR_ID( "GameInstance.GameSettingsLocalizationProjectNeeds", "GameSettings localization project '%#' needs the engine service LocalizationSubsystem, which is not bound to the game services",
                                 settings._localizationProject.c_str() );
            }
            else if ( pLocalization->initialize( AssetID{ settings._localizationProject.get() }, settings._defaultLanguage, settings._fallbackLanguage ) == false )
            {
                SW_LOG_WARNING_ID( "GameInstance.GameSettingsLocalizationProjectCould", "GameSettings localization project '%#' could not be loaded - strings show their keys", settings._localizationProject.c_str() );
            }
        }

        // 게임플레이 입력 맵은 `InputSubsystem::beginFrame` 이 프레임마다 갱신하는 통합 맵이며, `PlayerController` 가 읽는다. gamesettings 가 적은 맵과 미니게임이 적은 맵의 묶음이다(`InputMapSourceList`).
        // 묶음이 깨졌으면 게임을 띄우지 않는다 — 앞 게임의 바인딩을 그대로 들고 도는 것이 가장 찾기 어렵다. 겹침 검사가 여기서 게임 시작 전에 돈다.
        // 묶음은 게임 팩을 읽을 때 만들었다(`GamePack::load` → `GameSettings::_listInputMap`) — 같은 파일을 한 번 더 열지 않는다.
        if ( settings._listInputMap.empty() )
            return true;
        InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameSettingsInputMapNeeds", "GameSettings input maps of '%#' need the engine service InputSubsystem, which is not bound to the game services - the game does not start",
                             _gamePack._packRoot.c_str() );
            return false;
        }
        _bInputMapLoaded = SW_TRUE; // 읽다 만 맵도 이 인스턴스 것이다
        return pInput->getInputMap().loadSources( settings._listInputMap );
    }

    bool GameInstance::loadAudioEvents()
    {
        const DataPath& audioEvents = _gamePack._data._audioEvents;
        if ( audioEvents.isSet() == false )
            return true; // 적지 않은 게임은 사운드 이벤트가 없다
        const string& path = audioEvents.get();
        if ( GameSound::loadEvents( AssetID{ path } ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameSettingsAudioEventsCouldNot", "GameSettings audioEvents '%#' could not be loaded (missing or invalid - see the messages above) - the game does not start", path.c_str() );
            return false;
        }
        _loadedAudioEvents = path;
        return true;
    }

    bool GameInstance::startAutosave()
    {
        const DataPath& settingsPath = _gamePack._data._autosaveSettings;
        if ( settingsPath.isSet() == false )
            return true; // 적지 않은 게임은 자동 저장이 없다
        // 정책은 공유 캐시가 쥐어 둔다 — 인스턴스가 다시 설 때 파일이 그대로면 다시 읽지 않는다. 관리자는 값을 베껴 든다(`AutosaveController::initialize`).
        const shared_ptr<const AutosaveRules> pSettings = SharedAssetCache<AutosaveRules>::loadRetained( settingsPath.get() ).snapshot();
        if ( pSettings == nullptr )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameSettingsAutosaveCouldNot", "GameSettings autosaveSettings '%#' could not be loaded (missing or invalid - see the messages above) - the game does not start", settingsPath.c_str() );
            return false;
        }
        _pAutosave = make_unique<AutosaveController>();
        if ( _pAutosave->initialize( *pSettings, getSubsystem<LocalStoreSubsystem>(), _saveBlockList,
                                     SW_DELEGATE_LAMBDA( AutosaveController::SaveDelegate, [this]( vector<uint8>& outBytes, float64& outPlayTime )
        {
            outPlayTime = getSubsystem<SaveGameSubsystem>().getPlayTime();
            return captureSnapshot( SerializePurpose::SaveGame, outBytes );
        } ),
                                     SW_DELEGATE_LAMBDA( AutosaveController::LoadDelegate, [this]( const string& slot, const AutosaveController::RestoreCompletedFunction& onCompleted )
        { return getSubsystem<SaveGameSubsystem>().load( slot, onCompleted ); } ) ) == false ) // 슬롯 불러오기와 같은 길 — 찍은 씬으로 옮긴 뒤 적용한다(감사 G-7)
            return false;                                                                      // 까닭은 관리자가 남겼다
        return registerScopedSubsystem( _pAutosave.get() );
    }

    bool GameInstance::activateGameFeatures()
    {
        // 게임 모듈의 기능(`SW_GAME_FEATURE`)은 인스턴스를 만들기 전에 붙는다(`GameHostLoop::linkGameAPI` → `ModuleRegistrationUtil::registerModuleTypes` → 등록자 붙이기 → `createGameInstance`).
        // 그래도 없으면 `activateFeatures` 가 모르는 기능으로 알리고 여기서 진다 — 게임을 띄우지 않는다(기능 없이 켜지 않는다).
        InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>(); // 입력 서비스가 없는 호스트(전용 서버)는 입력 레이어를 걸지 않는다
        _pGameFeatureScope           = make_unique<ScopedGameFeature>( _gameScope, GameInstanceSubsystem::getSubsystem<GlobalVariableManager>(), _gamePack, pInput != nullptr ? &pInput->getInputMap() : nullptr,
                                                                       hashed_string( "gameFeatures" ), ScopedGameFeature::CatalogRule::PackData );
        if ( _pGameFeatureScope->activateFeatures( _gamePack._data._listGameFeature ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.GameFeaturesNotActivated", "The game features (GameSettings gameFeatures) could not be activated (see the messages above) - the game does not start" );
            _pGameFeatureScope.reset(); // 그때까지 건 것을 거둔다(해제 검사 포함)
            return false;
        }
        _pGameFeatureScope->finishActivation();
        return true;
    }

    bool GameInstance::loadDeclaredCharacterData()
    {
        const map<string, string>& mapRequired = _gamePack._data._mapRequiredDataPack;
        if ( ContainerUtil::contains( mapRequired, ItemCatalog::kDataType ) && loadRequiredCatalog( _pItemCatalog ) == false )
            return false;
        if ( ContainerUtil::contains( mapRequired, AppearanceDatabase::kDataType ) == false )
            return true;
        // 외형 데이터는 아이템을 가리킨다(장비 · 프리셋의 아이템 id 대조). 아이템 없이 읽는 길은 없다.
        if ( _pItemCatalog.get() == nullptr )
        {
            SW_LOG_ERROR_ID( "GameInstance.AppearanceNeedsItems", "The game declares required data '%#' but not '%#' - the game does not start", AppearanceDatabase::kDataType, ItemCatalog::kDataType );
            return false;
        }
        _pAppearanceDatabase = make_unique<AppearanceDatabase>();
        const bool bLoaded   = loadRequiredData( AppearanceDatabase::kDataType, [this]( const string& folder )
        {
            // 폴더를 읽은 결과는 공유 캐시가 쥐어 둔다 — 인스턴스가 다시 설 때 파일이 그대로면 다시 읽지 않고 베껴 지금 아이템으로 검사만 한다.
            if ( _pAppearanceDatabase->loadFromRetainedFolder( folder, *_pItemCatalog ) == false )
            {
                const ValidationContext& issues = _pAppearanceDatabase->getLoadIssues();
                (void)issues.report();
                SW_LOG_ERROR_ID( "GameInstance.AppearanceDataReport", "Appearance data has %# issues (logged above)", static_cast<uint64>( issues.getIssues().size() ) );
                return false;
            }
            // 고친 외형 파일을 실행 중에 다시 읽는다. 감시 창구(`IDirectoryWatcher`)는 개발 도구가 건다 — 배포 · 팩 데이터(디스크 폴더 없음)는 감시자를 들지 않는다(까닭은 감시자가 알린다).
            unique_ptr<AppearanceDataWatcher> pWatcher = make_unique<AppearanceDataWatcher>();
            if ( pWatcher->initialize( folder ) )
                _pAppearanceWatcher = std::move( pWatcher );
            return true;
        } );
        if ( bLoaded == false )
            return false;
        // 소켓 부품 프리팹을 워커에 미리 읽힌다 — 조립은 스폰할 때 프리팹이 있어야 해, 처음 그 무기를 든 프레임이 게임 스레드에서 읽었다. 캐시가 강하게 쥐므로 핸들은 두지 않는다.
        PrefabCache* const pPrefabs = AssetManager::findAssetCache<PrefabCache>( GameInstanceSubsystem::findSubsystem<AssetManager>() );
        if ( pPrefabs != nullptr )
        {
            vector<hashed_string> listPrefab;
            _pAppearanceDatabase->collectSocketPrefabs( listPrefab );
            for ( const hashed_string& prefab : listPrefab )
            {
                (void)pPrefabs->request( prefab.view() ); // 읽지 못한 것은 스폰이 알린다
            }
        }
        return registerScopedSubsystem( _pAppearanceDatabase.get() );
    }

    bool GameInstance::tryMakeRequiredDataPath( string_view typeLabel, string& outPath ) const
    {
        // 공용 팩에서 읽는 종류는 gamesettings 의 <RequiredData pack> 이 팩을 정한다 — 자리 규칙은 어느 팩이든 등록 줄 하나다(`GamePack::makeOwnedDataPath`, 빈 소유는 팩 공용 줄).
        const expected<void> path = _gamePack.makeOwnedDataPath( {}, typeLabel, outPath );
        if ( path.has_value() )
            return true;
        SW_LOG_ERROR_ID( "GameInstance.RequiredGameDataNo", "Required game data '%#' has no path in pack '%#': %# - the game does not start", typeLabel, _gamePack._packRoot.c_str(),
                         path.error() );
        return false;
    }

    void GameInstance::reportRequiredDataFailure( string_view typeLabel, const AssetID& assetID ) const
    {
        const string& path    = assetID.str();
        const utf8*   pReason = AssetIO::hasAsset( assetID ) ? "the loader rejected it (see the messages above)" : "it is not in the pack or the loader rejected it (see the messages above)";
        SW_LOG_ERROR_ID( "GameInstance.RequiredGameDataCould", "Required game data '%#' (%#) could not be loaded: %# - the game does not start", typeLabel, path.c_str(), pReason );
    }

    void GameInstance::update( GameSeconds deltaTime )
    {
        // 프레임 순서의 정본은 이 몸통이다(계약 테스트 `GameInstanceTest.UpdateOrder`): 다시 읽힌 카탈로그 칸(게임 범위 기능 포함) → 맡긴 미니게임 진입 → 맡긴 월드 이동 → 씬 흐름(페이드 · 로딩 화면 ·
        // 끝난 로드 알림) → 세이브 완료 → 넷 세션 → 온라인 세션 · 통계 · 외형 감시 → 파생 프레임 훅 → 클라이언트 부분 → 개발 부분 → 자동 저장 → 리플레이 키.
        const SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        const ScopedGameplayFrame   gameplayFrame{ pSceneManager != nullptr && pSceneManager->isGameplayRunning() };
        for ( const Delegate<void()>& follow : _listFollowedService )
        {
            follow();
        }
        if ( _pGameFeatureScope != nullptr )
            _pGameFeatureScope->rebindReloadedCatalogs();
        // 단계마다 구간을 건다 — GT.Game.update 의 튀는 프레임(p99 33 ms)이 어느 단계인지 프로파일 덤프가 가른다.
        {
            SW_PROFILE_SCOPE( "GT.Game.update.minigame" );
            getSubsystem<MinigameSubsystem>().update(); // 트리거가 틱 뒤에 맡긴 진입 — 돌아올 씬의 스냅숏은 틱 밖에서 찍는다
        }
        {
            SW_PROFILE_SCOPE( "GT.Game.update.worlds" );
            getSubsystem<WorldSubsystem>().update(); // 떠나는 씬도 틱 밖에서 찍는다. 미니게임이 먼저라 같은 프레임의 진입이 이동을 버린다
        }
        {
            SW_PROFILE_SCOPE( "GT.Game.update.sceneFlow" );
            getSubsystem<GameSceneSubsystem>().update();
        }
        {
            SW_PROFILE_SCOPE( "GT.Game.update.services" );
            getSubsystem<LocalStoreSubsystem>().update(); // 끝난 세이브 · 자동 저장 요청의 콜백(세이브 이벤트)
            // 받은 이벤트와 메시지를 게임 프레임 앞에서 처리기에 나눠 준다. 세션을 열지 않았으면 바로 돌아온다. 필수 서비스라 없으면 멈춘다.
            ContentRatingSubsystem* const pRating = GameInstanceSubsystem::findSubsystem<ContentRatingSubsystem>(); // 전용 서버에는 없다
            if ( pRating != nullptr )
                pRating->update(); // 연령 기록 읽기 · 이용 시간
            // 클라이언트는 나눠 하는 씬 교체가 끝날 때까지 받은 메시지를 큐에 둔다 — 한 번에 교체할 때처럼 반쯤 시작한 씬에 닿지 않는다. 연결 유지는 네트워크 스레드가 하고 큐 상한은 채널마다 1 MB 다.
            // 서버는 미루지 않는다 — 몰아 꺼내면 정상 연결도 한 번에 받는 요청 상한(`NetMessageRouter` 의 poll 당 수)을 넘어 끊긴다.
            NetSessionSubsystem& netSession    = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
            const bool           bHoldsMessage = netSession.getRole() == NetSessionRole::Client && pSceneManager != nullptr && pSceneManager->isStartingActiveScene();
            if ( bHoldsMessage == false )
                netSession.update();
            updateNetSaveBlock();
            getSubsystem<OnlineSessionSubsystem>().update(); // 키트 응답 · 알림을 게임 프레임 앞에서 처리기에 넘긴다
            getSubsystem<PlayerStatsSubsystem>().update();   // 플랫폼에 모아 둔 업적 · 통계 쓰기를 내보낸다(통계가 없는 게임은 바로 돌아온다)
            if ( _pAppearanceWatcher != nullptr )
                _pAppearanceWatcher->update( *_pAppearanceDatabase, *_pItemCatalog );
            getSubsystem<SaveGameSubsystem>().updatePlayTime( deltaTime );
        }
        {
            SW_PROFILE_SCOPE( "GT.Game.update.game" );
            onUpdate( deltaTime );
        }
        {
            SW_PROFILE_SCOPE( "GT.Game.update.moduleSubsystems" );
            visitTickableSubsystems( [deltaTime]( TickableGameInstanceSubsystem& subsystem )
            { subsystem.update( deltaTime ); } );
        }
        if ( _pAutosave != nullptr )
        {
            SW_PROFILE_SCOPE( "GT.Game.update.autosave" );
            _pAutosave->update( deltaTime );
        }
        // 마지막 자리다: 키는 씬 틱 바로 앞의 상태여야 재생이 그 틱부터 같다(호스트가 이 뒤에 같은 dt 로 씬을 돌린다).
        SW_PROFILE_SCOPE( "GT.Game.update.replay" );
        getSubsystem<ReplaySubsystem>().update( deltaTime );
    }

    void GameInstance::updateNetSaveBlock()
    {
        const bool bServerWorld = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getRole() == NetSessionRole::Client || isInServerWorld();
        if ( bServerWorld == false )
            _netClientSaveBlock.reset();
        else if ( _netClientSaveBlock.isActive() == false )
            _netClientSaveBlock = _saveBlockList.block( "net.client" );
    }

    bool GameInstance::isInServerWorld() const
    {
        GameObjectManager* const pManager = game::ActiveSceneUtil::findActiveObjectManager();
        return pManager != nullptr && pManager->getSubsystem<SceneNetContextSubsystem>().isServerWorld();
    }

    void GameInstance::onClientSessionOpening()
    {
        if ( isInServerWorld() )
            return;
        _preSessionSave.clear();
        const SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        const bool                  bInOwnWorld   = pSceneManager != nullptr && pSceneManager->getActiveScene() != nullptr && pSceneManager->isWorldPlaying() && _saveBlockList.isBlocked() == false;
        if ( bInOwnWorld == false )
            return; // 첫 씬 앞(실행 인자)이거나 저장할 수 없는 자리다(타이틀 · 씬을 여는 중 · 연출)
        SaveEnvelope envelope;
        if ( captureSaveEnvelope( envelope ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.PreSessionNotCaptured", "The world before the net session could not be captured (see the messages above) - losing the server returns to the title or entrance scene" );
            return; // 자동 저장도 같은 봉투를 찍으므로 같은 까닭으로 진다 — 마지막 저장이 남는다
        }
        _preSessionSave = envelope._bytes;
        // 자동 저장은 방금 찍은 봉투를 그대로 맡긴다 — 저장 델리게이트도 같은 목적으로 찍어 같은 씬을 두 번 직렬화했다.
        // 맡기지 못했으면(쓰는 중) 마지막 저장이 남는다 — 미니게임에 들어가기 전과 같다.
        if ( _pAutosave != nullptr )
            (void)_pAutosave->saveCaptured( AutosaveTrigger::AreaChanged, hashed_string{}, std::move( envelope ) );
    }

    void GameInstance::leaveServerWorld()
    {
        GameSceneSubsystem& sceneFlow = getSubsystem<GameSceneSubsystem>();
        if ( isInServerWorld() == false || sceneFlow.isTraveling() )
            return;
        if ( _preSessionSave.empty() )
        {
            requestHomeScene();
            return;
        }
        vector<uint8> bytes = std::move( _preSessionSave );
        _preSessionSave.clear();
        SW_LOG_INFO_ID( "GameInstance.LeaveServerWorld", "Leaving the server's world - returning to the place before the net session" );
        getSubsystem<SaveGameSubsystem>().applySlot( string( kPreSessionName ), std::move( bytes ), SW_DELEGATE_LAMBDA( SaveGameSubsystem::AppliedFunction, [this]( bool bRestored )
        {
            if ( bRestored == false && getSubsystem<GameSceneSubsystem>().isTraveling() == false )
                requestHomeScene(); // 까닭은 적용 길이 남겼다
        } ),
                                                     sceneFlow.beginSessionTravel() );
    }

    void GameInstance::requestHomeScene() const
    {
        GameSceneSubsystem& sceneFlow = getSubsystem<GameSceneSubsystem>();
        if ( sceneFlow.hasTitleScene() ? sceneFlow.requestTitleScene() : sceneFlow.requestEntranceScene() )
            return;
        SW_LOG_ERROR_ID( "GameInstance.HomeSceneNotRequested", "Neither the title nor the entrance scene of gamesettings could be requested - the player stays in the server's world (saving stays blocked)" );
    }

    bool GameInstance::serializeState( vector<uint8>& outBytes )
    {
        return captureSnapshot( SerializePurpose::Snapshot, outBytes );
    }

    bool GameInstance::deserializeState( const void* pInBuffer, uint32 size )
    {
        const expected<GameStateSnapshot::SaveHeader, SnapshotRestoreFailure> header = readStateEnvelope( SerializePurpose::Snapshot, pInBuffer, size );
        if ( header.has_value() == false )
            return false;
        // 다시 선 인스턴스(핫 리로드 · 백엔드 교체)는 같은 진행이다 — 플레이 시간을 잇는다. 미니게임에서 돌아오는 복원은 이 길이 아니라 시간을 되감지 않는다.
        getSubsystem<SaveGameSubsystem>().setPlayTime( header->_playTime );
        return true;
    }

    bool GameInstance::captureSnapshot( SerializePurpose purpose, vector<uint8>& outBytes )
    {
        if ( purpose != SerializePurpose::SaveGame )
            return beginStateCapture() && writeSnapshotEnvelope( purpose, outBytes, nullptr );
        SaveEnvelope envelope;
        if ( captureSaveEnvelope( envelope ) == false )
            return false;
        outBytes = std::move( envelope._bytes );
        return true;
    }

    bool GameInstance::writeSnapshotEnvelope( SerializePurpose purpose, vector<uint8>& outBytes, vector<GameStateSnapshot::ObjectWrite>* pInOutListObject )
    {
        // 같은 실행 안의 스냅숏은 흐름이 살아 있어 미니게임 칸 스택을 담지 않는다
        return _stateSnapshot.writeEnvelope( purpose, getStateTypeInfo(), static_cast<const GameInstance*>( this )->getStateInstance(), getSubsystem<SaveGameSubsystem>().getPlayTime(), vector<uint8>{},
                                             outBytes, pInOutListObject );
    }

    bool GameInstance::captureSuspendedScene( vector<uint8>& outSnapshot, SaveBody* pOutSaveBody )
    {
        if ( pOutSaveBody != nullptr && _saveBlockList.isBlocked() )
        {
            SW_LOG_WARNING_ID( "GameInstance.SaveBlocked", "Saving is blocked ('%#') - nothing is written", _saveBlockList.findBlockReason()->c_str() );
            return false;
        }
        vector<GameStateSnapshot::ObjectWrite> listObject; // 세이브 본문이 목적에 상관없는 오브젝트의 바이트를 다시 쓴다
        if ( beginStateCapture() == false || writeSnapshotEnvelope( SerializePurpose::Snapshot, outSnapshot, &listObject ) == false )
            return false;
        if ( pOutSaveBody == nullptr )
            return true;
        SW_PROFILE_SCOPE( GameInstance::kSaveCaptureScopeName );
        return _stateSnapshot.writeSaveBody( getStateTypeInfo(), static_cast<const GameInstance*>( this )->getStateInstance(), *pOutSaveBody, &listObject );
    }

    bool GameInstance::captureSaveEnvelope( SaveEnvelope& outEnvelope )
    {
        SaveBody body;
        if ( captureSaveBody( body ) == false )
            return false;
        // 세이브는 어느 미니게임 안인지(칸 스택)를 머리에 담는다 — 불러오기가 그 미니게임을 켠 뒤 그 맵을 연다.
        vector<uint8> minigameBytes;
        if ( getSubsystem<MinigameSubsystem>().writeSaveState( minigameBytes ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.SaveMinigameStackWriteFailed", "The minigame stack could not be written - nothing is saved (a save without it would reopen the wrong map)" );
            return false;
        }
        vector<uint8> worldBytes;
        if ( getSubsystem<WorldSubsystem>().writeSaveState( worldBytes ) == false )
        {
            SW_LOG_ERROR_ID( "GameInstance.SaveWorldsWriteFailed", "떠난 월드의 상태를 쓰지 못해 저장하지 않습니다(그 상태 없는 세이브는 들른 곳을 처음으로 되돌린다)" );
            return false;
        }
        outEnvelope = GameStateSnapshot::wrapSaveEnvelope( getSubsystem<SaveGameSubsystem>().getPlayTime(), minigameBytes, worldBytes, body );
        return true;
    }

    bool GameInstance::captureSaveBody( SaveBody& outBody )
    {
        if ( _saveBlockList.isBlocked() )
        {
            SW_LOG_WARNING_ID( "GameInstance.SaveBlocked", "Saving is blocked ('%#') - nothing is written", _saveBlockList.findBlockReason()->c_str() );
            return false;
        }
        // 세이브 찍기만 잰다 — 되감기 · 미니게임 스냅샷(`Snapshot`)은 프레임마다 돌 수 있어 구간을 흐린다.
        SW_PROFILE_SCOPE( GameInstance::kSaveCaptureScopeName );
        if ( beginStateCapture() == false )
            return false;
        return _stateSnapshot.writeSaveBody( getStateTypeInfo(), static_cast<const GameInstance*>( this )->getStateInstance(), outBody );
    }

    bool GameInstance::beginStateCapture()
    {
        if ( _stateSnapshot.beginCapture() )
            return true;
        SW_LOG_ERROR_ID( "GameInstance.StateCaptureFailed", "The component state could not be captured - the snapshot is not taken" );
        return false;
    }

    expected<GameStateSnapshot::SaveHeader, SnapshotRestoreFailure> GameInstance::readStateEnvelope( SerializePurpose purpose, const void* pInBuffer, uint32 size,
                                                                                                     unordered_map<uint64, uint64>* pOutMapObjectID )
    {
        // 순서: 봉투(검증 → 씬 · 리플렉션 상태 교체, 컴포넌트 상태 돌려주기) → 파생 훅 · 모듈이 등록한 부분.
        expected<GameStateSnapshot::SaveHeader, SnapshotRestoreFailure> result = _stateSnapshot.readEnvelope( purpose, getStateTypeInfo(), getStateInstance(), pInBuffer, size, pOutMapObjectID );
        if ( result.has_value() )
            onStateRestored();
        else
            onStateRestoreFailed( purpose, result.error() );
        return result;
    }

    void GameInstance::onStateRestored()
    {
        getSubsystem<SaveGameSubsystem>().notifySceneRestored(); // 성공한 복원이 깨진 씬을 덮었다
        onAfterStateDeserialize();
        visitTickableSubsystems( []( TickableGameInstanceSubsystem& subsystem )
        { subsystem.onAfterStateDeserialize(); } );
    }

    void GameInstance::onStateRestoreFailed( SerializePurpose purpose, SnapshotRestoreFailure failure )
    {
        // 교체 중에 졌으면 일부만 선 씬을 세이브에 쓰지 않는다. 검증에서 진 것(씬이 그대로)은 막지 않는다. 간격 저장이 계속 마지막 좋은 상태를 남긴다.
        if ( failure == SnapshotRestoreFailure::SceneBroken )
            getSubsystem<SaveGameSubsystem>().notifySceneBroken( purpose );
    }

    void GameInstance::beginRestore( SerializePurpose purpose, const vector<uint8>& inBytes )
    {
        _stateSnapshot.beginRestore( purpose, getStateTypeInfo(), getStateInstance(), inBytes.data(), static_cast<uint32>( inBytes.size() ) );
    }

    StateRestoreProgress GameInstance::advanceRestore( const FrameTimeBudget& budget )
    {
        const optional<SerializePurpose> purpose = _stateSnapshot.findRestorePurpose();
        if ( purpose.has_value() == false )
        {
            _stateSnapshot.discardRestore(); // 씬이 바뀌어 이을 수 없는 읽기가 남았을 수 있다
            return StateRestoreProgress::None;
        }
        const expected<bool, SnapshotRestoreFailure> advanced = _stateSnapshot.advanceRestore( budget );
        if ( advanced.has_value() == false )
        {
            onStateRestoreFailed( *purpose, advanced.error() );
            return StateRestoreProgress::Failed;
        }
        if ( *advanced == false )
            return StateRestoreProgress::InProgress;
        onStateRestored();
        return StateRestoreProgress::Restored;
    }

    bool GameInstance::restoreSnapshot( SerializePurpose purpose, const vector<uint8>& inBytes, unordered_map<uint64, uint64>* pOutMapObjectID )
    {
        if ( inBytes.empty() )
            return false;
        return readStateEnvelope( purpose, inBytes.data(), static_cast<uint32>( inBytes.size() ), pOutMapObjectID ).has_value();
    }
} // namespace sw
