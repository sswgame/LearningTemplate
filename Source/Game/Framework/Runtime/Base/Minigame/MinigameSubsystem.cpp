#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/IGameInstanceClientHook.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameCatalog.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include <type_traits>

namespace sw
{
    /**
     * @brief `"-gv_firstMinigame=<이름>"` 인자입니다. 첫 씬(`gv_firstScene` > 타이틀 > 시작 맵) 대신 이 미니게임(팩의 `*.minigames.xml` 한 줄)으로 들어갑니다.
     * @details 언리얼 Lyra 의 URL 옵션 `?Experience=` 자리다. 전역 변수라 시나리오 `<Launch>` 가 그대로 쓰고 체인 단계마다 되돌려진다(따로 둔 실행 인자는 단계마다 바꿀 길이 없었다).
     *          `gv_firstScene` 처럼 배포에도 있다 — 배포본의 시나리오 · 전용 서버도 미니게임으로 바로 들어간다. 돌아올 씬이 없으므로 나가면 입구 씬으로 간다.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalString, gv_firstMinigame, "", "첫 씬 대신 처음 들어갈 미니게임 이름 (비우면 사용 안 함)" );

    namespace
    {
        struct MinigameSubsystemInternal
        {
            /** @brief 미리 읽기 결과를 알리는 로그 글입니다. */
            static const utf8* getPreloadResultText( ScenePreloadResult result )
            {
                switch ( result )
                {
                    case ScenePreloadResult::Reading:
                        return "reading its map files ahead";
                    case ScenePreloadResult::NoList:
                        return "its map has no preload list (not cooked) - it is read on entry";
                    case ScenePreloadResult::NoSlot:
                        return "other scenes hold every preload slot - it is read on entry";
                }
                return "";
            }

            /** @brief 넷 세션이 열렸으면 true 입니다(엔진 서비스가 없는 범위는 혼자 하는 게임으로 본다). */
            static bool isNetSessionActive()
            {
                const NetSessionSubsystem* const pNetSession = game::findSubsystem<NetSessionSubsystem>();
                return pNetSession != nullptr && pNetSession->isActive();
            }

            /** @brief 지금 씬을 바꾸면 세션의 피어가 갈리는지입니다. 씬이 서기 전 첫 진입(`gv_firstMinigame`)은 피어마다 처음 여는 씬이라 `gv_firstScene` 과 같다 — 갈리지 않는다. */
            static bool doesSceneSwitchSplitSession()
            {
                const Scene* const pScene = MinigameSubsystem::findActivePlayScene();
                return pScene != nullptr && pScene->getSourcePath().empty() == false && isNetSessionActive();
            }

            /** @brief 이 프로세스가 첫 씬을 매치로 띄우는 서버인지입니다 — 매치를 여는 쪽이라 줄을 서지 않는다(`Server -gv_firstMinigame=<매치형>`). */
            static bool isOpeningMatchServer()
            {
                const NetSessionSubsystem* const pNetSession = game::findSubsystem<NetSessionSubsystem>();
                return pNetSession != nullptr && pNetSession->getRole() == NetSessionRole::Server && MinigameSubsystem::findActivePlayScene() == nullptr;
            }

            /**
             * @brief 팩 @p packRoot 의 게임이 싣는 팩마다의 미니게임 정의를 공유 캐시에서 받습니다(목록 차례).
             * @return 매니페스트나 정의 파일 하나라도 읽지 못하거나, 두 팩의 이름이나 허브 입구 자리가 겹치면 그 이유입니다. 한 파일 안의 겹침은 그 파일의 읽기가 막는다.
             */
            static expected<vector<SharedAssetRef<MinigameCatalog>>> loadCatalogs( string_view packRoot )
            {
                const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( packRoot ); // 부를 때마다 목록을 다시 읽지 않는다
                if ( packs.has_value() == false )
                    return unexpected( packs.error() );
                const expected<vector<string>> listAssetID = ( *packs )->resolveTypeInEveryPack( MinigameCatalog::kDataKind );
                if ( listAssetID.has_value() == false )
                    return unexpected( listAssetID.error() );
                vector<SharedAssetRef<MinigameCatalog>> listCatalog;
                for ( const string& assetID : *listAssetID )
                {
                    // 캐시가 쥐어 둔다 — 이 목록은 받는 쪽이 바로 놓아(지역 값) 약한 입구로는 부를 때마다(씬이 설 때 · 입구 나열 · 들어갈 때) 정의 파일을 다시 읽었다.
                    SharedAssetRef<MinigameCatalog> pCatalog = SharedAssetCache<MinigameCatalog>::acquireRetained( assetID );
                    if ( pCatalog == nullptr )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "a minigame file could not be read (see the messages above)", assetID } );
                    for ( const SharedAssetRef<MinigameCatalog>& pEarlier : listCatalog )
                    {
                        const expected<void> distinct = pCatalog->validateDistinctFrom( *pEarlier );
                        if ( distinct.has_value() == false )
                            return unexpected( distinct.error() );
                    }
                    listCatalog.push_back( std::move( pCatalog ) );
                }
                return listCatalog;
            }

            /** @brief @p listCatalog 에서 이름이 @p name 인 정의입니다. 없으면 nullptr 입니다. 목록보다 오래 쥐지 않는다. */
            static const MinigameDef* findDefinition( const vector<SharedAssetRef<MinigameCatalog>>& listCatalog, const hashed_string& name )
            {
                for ( const SharedAssetRef<MinigameCatalog>& pCatalog : listCatalog )
                {
                    const MinigameDef* const pDefinition = pCatalog->findMinigame( name );
                    if ( pDefinition != nullptr )
                        return pDefinition;
                }
                return nullptr;
            }

            /**
             * @brief 맵이 @p sceneID 인 미니게임 이름을 둘까지 모읍니다. 둘이면 그 씬이 어느 미니게임의 맵인지 정할 수 없다.
             * @param pAccept 정의를 더 거르는 함수입니다(nullptr 이면 맵만 본다).
             */
            static void collectOwnersOfMap( const vector<SharedAssetRef<MinigameCatalog>>& listCatalog, string_view sceneID, bool ( *pAccept )( const MinigameDef& ), vector<string>& outListName )
            {
                for ( const SharedAssetRef<MinigameCatalog>& pCatalog : listCatalog )
                {
                    for ( const MinigameDef& definition : pCatalog->getMinigames() )
                    {
                        const bool bMap = definition._map.isSet() && definition._map.get() == sceneID && ( pAccept == nullptr || pAccept( definition ) );
                        if ( bMap == false )
                            continue;
                        outListName.push_back( string( definition._name.view() ) );
                        if ( outListName.size() == 2 )
                            return;
                    }
                }
            }
        };
    } // namespace

    MinigameSubsystem::MinigameSubsystem( SubsystemCollection& gameScope, const GamePack& packConfig, IGameStateHost& owner )
        : _gameScope( gameScope )
        , _gamePack( packConfig )
        , _owner( owner )
        , _stack{}
        , _pActive{ nullptr }
        , _pReturning{ nullptr }
        , _pPreviousStack{ nullptr }
        , _pendingEnter{}
        , _pendingPlacement{}
        , _pendingLeave{}
        , _onFinished{}
        , _lastResult{}
        , _sceneLoadRequested{}
        , _worldPlayChanged{}
        , _replicationServer{}
        , _replicationClient{}
        , _replicationHandler{}
        , _listObserved{}
        , _replicationRole{ NetPeerRole::Server }
        , _lastLoad{ 0 }
        , _awaitedLoad{ 0 }
        , _bRequestingScene{ SW_FALSE }
    {
    }

    MinigameSubsystem::~MinigameSubsystem() = default;

    SubsystemInitResult MinigameSubsystem::initializeSubsystem()
    {
        // 누가 요청했든 게임 이동을 듣는다 — 세이브 불러오기 · 타이틀로 · 시나리오의 씬 열기가 칸 스택을 낡게 만든다(씬 흐름 `GameSceneSubsystem` 와 같은 알림).
        SceneSubsystem* const pSceneManager = game::findSubsystem<SceneSubsystem>();
        if ( pSceneManager != nullptr )
            _worldPlayChanged = pSceneManager->onWorldPlayChanged().add( SW_DELEGATE_METHOD( Delegate<void( bool )>, &MinigameSubsystem::onWorldPlayChanged, this ) );
        if ( pSceneManager != nullptr )
            _sceneLoadRequested = pSceneManager->onSceneLoadRequested().add( SW_DELEGATE_METHOD( SceneLoadRequestedHandler, &MinigameSubsystem::onSceneLoadRequested, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void MinigameSubsystem::shutdownSubsystem()
    {
        _sceneLoadRequested.reset();
        _worldPlayChanged.reset();
        _pendingEnter.clear();
        _pendingPlacement = nullopt;
        _pendingLeave     = nullopt;
        _pReturning.reset();
        _pPreviousStack.reset();
        _replicationHandler.reset();
        _listObserved.clear(); // 켜진 범위는 아래에서 끈다
        deactivateScope();     // 게임 범위 기능은 게임 인스턴스가 이 뒤에 끈다(미니게임의 해제 검사는 그것이 켜진 채로 찍었다)
        _stack.clear();
    }

    bool MinigameSubsystem::enterFirstMinigame()
    {
        const string name = gv_firstMinigame.get();
        if ( name.empty() )
            return false;
        SW_LOG_INFO_ID( "MinigameSubsystem.FirstMinigame", "First minigame %# (gv_firstMinigame)", name.c_str() );
        (void)enter( name ); // 실패는 위에서 알렸다 — 다른 씬으로 대신하지 않는다
        return true;
    }

    string MinigameSubsystem::findMinigameOfMap( string_view packRoot, string_view sceneID )
    {
        if ( sceneID.empty() )
            return {};
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameSubsystemInternal::loadCatalogs( packRoot );
        if ( listCatalog.has_value() == false )
            return {};
        vector<string> listOwner;
        MinigameSubsystemInternal::collectOwnersOfMap( *listCatalog, sceneID, nullptr, listOwner );
        return listOwner.size() == 1 ? listOwner.front() : string{}; // 두 미니게임이 같은 맵을 쓰면 어느 쪽 전용 데이터인지 정할 수 없다
    }

    void MinigameSubsystem::collectPortals( vector<MinigameDef>& outListPortal ) const
    {
        outListPortal.clear();
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameSubsystemInternal::loadCatalogs( _gamePack._packRoot.get() );
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotListed", "The minigames of pack '%#' cannot be listed: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
            return;
        }
        for ( const SharedAssetRef<MinigameCatalog>& pCatalog : *listCatalog )
        {
            for ( const MinigameDef& definition : pCatalog->getMinigames() )
            {
                if ( validateDefinition( definition ) && definition.hasPortal() )
                    MinigameDef::insertPortal( outListPortal, definition );
            }
        }
    }

    Scene* MinigameSubsystem::findActivePlayScene()
    {
        Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
        return ( pScene != nullptr && pScene->getObjectManager() != nullptr ) ? pScene : nullptr;
    }

    optional<SubLevelPlacement> MinigameSubsystem::makeAnchorPlacement( const GameObject& anchor )
    {
        const SceneComponent* const pRoot = anchor.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return nullopt;
        // 부모 아래에 놓인 입구도 있으므로 월드 회전이다.
        float3     scale{};
        quaternion rotation{};
        float3     translation{};
        (void)pRoot->decomposeWorldMatrix( translation, rotation, scale );
        return SubLevelPlacement{ anchor.getManager()->getWorldOrigin().toAbsolute( pRoot->getWorldPosition() ), rotation.getEulerAngles() };
    }

    bool MinigameSubsystem::validateEntry( const MinigameDef& definition, bool bNetSessionActive )
    {
        if ( definition._entry != MinigameEntry::SceneSwitch || bNetSessionActive == false )
            return true;
        // 세션의 피어가 모두 같은 씬을 돌아야 한다 — 한 피어만 씬을 바꾸면 복제가 끊긴다. 세션 이동(서버 이동)은 돌아올 자리 형식에 갈래를 더할 자리다.
        SW_LOG_ERROR_ID( "MinigameSubsystem.SceneSwitchInNetSession", "Minigame '%#' (entry=\"SceneSwitch\") is refused - a net session is open and a scene switch would split the session",
                         definition._name.c_str() );
        return false;
    }

    bool MinigameSubsystem::loadDefinitionFile( const GamePack& packConfig, string_view name, MinigameDef& outDefinition )
    {
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameSubsystemInternal::loadCatalogs( packConfig._packRoot.get() );
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotListed", "Minigame '%#' cannot be looked up in pack '%#': %#", name, packConfig._packRoot.c_str(), listCatalog.error() );
            return false;
        }
        const MinigameDef* const pDefinition = MinigameSubsystemInternal::findDefinition( *listCatalog, hashed_string( name ) );
        if ( pDefinition == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotDeclared", "Minigame '%#' is not in the *.minigames.xml of pack '%#' or the packs it depends on", name, packConfig._packRoot.c_str() );
            return false;
        }
        outDefinition = *pDefinition; // 칸 스택이 정의를 값으로 든다 — 카탈로그를 다시 읽어도 켜진 미니게임은 들어올 때의 정의로 끝난다
        return true;
    }

    bool MinigameSubsystem::loadDefinition( string_view name, MinigameDef& outDefinition ) const
    {
        return loadDefinitionFile( _gamePack, name, outDefinition ) && validateDefinition( outDefinition );
    }

    bool MinigameSubsystem::validateDefinition( const MinigameDef& definition ) const
    {
        const string_view name = definition._name.view();
        // 등록부는 GameFramework 의 모듈 서브시스템이다 — 없으면 호스트가 모듈을 올리지 않은 것이라 멈춘다.
        if ( definition.validate( game::getSubsystem<GameFeatureSubsystem>(), name ) == false )
            return false;
        // 입력 서비스가 없는 실행(전용 서버)은 켤 입력이 없다.
        const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        return pInput == nullptr || definition.validateInputLayers( pInput->getInputMap(), name );
    }

    bool MinigameSubsystem::validateDepth( string_view name ) const
    {
        // 정책 값은 엔진 설정이다 — 없으면(0) 기본값으로 메우지 않고 진입을 거절한다.
        const uint32 depthLimit = game::getSubsystem<const MinigameSettings>()._stackDepthLimit;
        if ( depthLimit == 0 )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.DepthLimitMissing", "Minigame '%#' is refused - EngineConfig _minigame._stackDepthLimit must be > 0 (Config/Engine/EngineConfig.json)", name );
            return false;
        }
        if ( _stack.canPush( depthLimit ) )
            return true;
        SW_LOG_ERROR_ID( "MinigameSubsystem.DepthLimitReached", "Minigame '%#' is refused - %# minigames are stacked (limit %#)", name, _stack.getDepth(), depthLimit );
        return false;
    }

    bool MinigameSubsystem::rejectIfLoadPending( string_view name ) const
    {
        if ( isEntering() == false && isLeaving() == false )
            return false;
        SW_LOG_ERROR_ID( "MinigameSubsystem.Busy", "Minigame request '%#' is refused - %# is still waiting for its map", name, isEntering() ? "an entry" : "leaving the minigame" );
        return true;
    }

    bool MinigameSubsystem::requestScene( const string& scenePath, const Delegate<void( Scene* pScene )>& onLoaded, uint32 sessionTravel, const Delegate<void( Scene& scene )>& onActivated )
    {
        // 받아들임 알림은 요청 안에서 동기로 온다 — 그동안만 이 흐름의 요청으로 표시해 장치 밖 이동으로 보지 않게 한다.
        _bRequestingScene   = SW_TRUE;
        const bool bRequest = game::getSubsystem<GameSceneSubsystem>().requestSceneLoad( scenePath, onLoaded, sessionTravel, onActivated );
        _bRequestingScene   = SW_FALSE;
        return bRequest;
    }

    bool MinigameSubsystem::requestAwaitedScene( const string& scenePath, void ( MinigameSubsystem::*pHandler )( Scene* pScene ), const Delegate<void( Scene* pScene )>& onLoaded, uint32 sessionTravel,
                                                 const Delegate<void( Scene& scene )>& onActivated )
    {
        // 로드마다 번호가 다르다 — 장치 밖 이동에 밀려난 로드의 끝(nullptr)이 그 뒤에 맡긴 로드의 것으로 오인되지 않게 한다.
        // 멤버 함수 포인터와 델리게이트를 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 한 묶음을 공유한다.
        struct AwaitedLoad
        {
            uint32 _load;
            void ( MinigameSubsystem::*_pHandler )( Scene* pScene );
            Delegate<void( Scene* pScene )> _onLoaded;
        };
        const uint32                        load       = ++_lastLoad;
        const shared_ptr<const AwaitedLoad> pAwaited   = make_shared<const AwaitedLoad>( AwaitedLoad{ load, pHandler, onLoaded } );
        const bool                          bRequested = requestScene( scenePath, SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneLoadedFunction, [this, pAwaited]( Scene* pScene )
        {
            if ( pAwaited->_load == _awaitedLoad )
            {
                _awaitedLoad = 0;
                ( this->*pAwaited->_pHandler )( pScene );
            }
            if ( pAwaited->_onLoaded.isBound() )
                pAwaited->_onLoaded( pScene );
        } ),
                                                                       sessionTravel, onActivated );
        if ( bRequested )
            _awaitedLoad = load;
        return bRequested;
    }

    bool MinigameSubsystem::tryMakeSceneReturn( const MinigameDef& definition, MinigameReturnPoint& outReturnPoint )
    {
        const utf8* const pName  = definition._name.c_str();
        Scene* const      pScene = MinigameSubsystem::findActivePlayScene();
        if ( pScene == nullptr )
        {
            outReturnPoint = MinigameEntranceReturn{}; // 첫 진입이 미니게임이다 — 나가면 입구 씬으로 간다
            return true;
        }
        if ( pScene->getSourcePath().empty() )
        {
            SW_LOG_WARNING_ID( "MinigameSubsystem.SceneNotSuspendable", "Minigame '%#': the active scene has no source path to reopen - leaving goes to the entrance scene", pName );
            outReturnPoint = MinigameEntranceReturn{};
            return true;
        }
        MinigameSuspendedScene suspended;
        suspended._scenePath    = pScene->getSourcePath();
        suspended._bServerWorld = pScene->getObjectManager()->getSubsystem<SceneNetContextSubsystem>().isServerWorld() ? SW_TRUE : SW_FALSE;
        if ( _owner.captureSnapshot( SerializePurpose::Snapshot, suspended._snapshot ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SceneNotCaptured", "Minigame '%#': the active scene could not be captured before switching scenes - nothing is entered", pName );
            return false;
        }
        // 안에서 저장하면 덮인 씬도 세이브에 든다 — 스냅숏 목적은 같은 실행 안에서만 쓰므로 세이브 목적으로 한 번 더 찍는다. 지금 저장이 막혔으면(연출 · 덮인 미니게임) 찍지 않고 칸이 막는다.
        const bool bCaptureSave = definition._bSaveAllowed && _owner.getSaveBlockList().isBlocked() == false;
        SaveBody   sceneSave;
        if ( bCaptureSave )
        {
            if ( _owner.captureSaveBody( sceneSave ) == false )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.SceneNotCapturedForSave", "Minigame '%#': the active scene could not be captured for saves - nothing is entered", pName );
                return false;
            }
            // 덮인 씬의 세이브 사본은 칸 스택이 비었다(스택은 세이브의 머리가 따로 든다).
            suspended._saveSnapshot = GameStateSnapshot::wrapSaveEnvelope( _gameScope.get<SaveGameSubsystem>().getPlayTime(), vector<uint8>{}, sceneSave )._bytes;
        }
        // 들어가기 직전에 저장을 한 번 맡긴다 — 저장을 막는 미니게임이면 바깥 진행의 마지막 좋은 저장이 여기 남는다. 정책이 없는 게임은 자동 저장이 없다.
        // 맡기지 못했으면(쓰는 중 · 막힘 — 쌓인 진입) 마지막 저장이 그대로 남는다.
        if ( AutosaveController* const pAutosave = game::findSubsystem<AutosaveController>() )
            saveBeforeEntering( *pAutosave, definition._name, bCaptureSave ? &sceneSave : nullptr );
        outReturnPoint = std::move( suspended );
        return true;
    }

    void MinigameSubsystem::saveBeforeEntering( AutosaveController& autosave, const hashed_string& label, const SaveBody* pSceneSave ) const
    {
        if ( pSceneSave == nullptr )
        {
            (void)autosave.saveNow( AutosaveTrigger::AreaChanged, label );
            return;
        }
        vector<uint8> stackBytes;
        if ( writeSaveState( stackBytes ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SaveStackWriteFailed", "Minigame '%#': the minigame stack could not be written - the autosave before entering is skipped (the last save stays)", label.c_str() );
            return;
        }
        (void)autosave.saveCaptured( AutosaveTrigger::AreaChanged, label, GameStateSnapshot::wrapSaveEnvelope( _gameScope.get<SaveGameSubsystem>().getPlayTime(), stackBytes, *pSceneSave ) );
    }

    bool MinigameSubsystem::enter( string_view name, const optional<SubLevelPlacement>& placement )
    {
        if ( rejectIfLoadPending( name ) )
            return false;
        // 맨 위만 본다 — 같은 미니게임 위에 같은 것을 쌓는 것은 실수다(아래 칸의 같은 이름은 다른 판으로 친다).
        const MinigameFrame* const pTop = _stack.findTop();
        if ( pTop != nullptr && pTop->_definition._name == hashed_string( name ) )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.AlreadyActive", "Minigame '%#' is already active - leave it first", name );
            return false;
        }
        MinigameDef definition;
        if ( loadDefinition( name, definition ) == false )
            return false;
        if ( definition.isMatch() && MinigameSubsystemInternal::isOpeningMatchServer() == false )
        {
            IMinigameMatchmaking* const pMatchmaking = game::findSubsystem<IMinigameMatchmaking>();
            if ( pMatchmaking != nullptr )
                return pMatchmaking->requestMatch( definition ); // 배정되면 창구가 매치 세션으로 옮긴 뒤 `enterMatch` 를 부른다
            SW_LOG_ERROR_ID( "MinigameSubsystem.NoMatchmaking", "Minigame '%#' is a match (matchMode '%#') but this game binds no matchmaking (IMinigameMatchmaking) - nothing is entered", name,
                             definition._matchMode.c_str() );
            return false;
        }
        if ( validateEntry( definition, MinigameSubsystemInternal::doesSceneSwitchSplitSession() ) == false || validateDepth( name ) == false )
            return false;
        return enterDefinition( std::move( definition ), placement );
    }

    bool MinigameSubsystem::isMatchMinigame( string_view name ) const
    {
        MinigameDef definition;
        return loadDefinition( name, definition ) && definition.isMatch();
    }

    bool MinigameSubsystem::enterMatch( string_view name, uint64 matchID )
    {
        MinigameDef definition;
        const bool  bDefinitionLoaded = rejectIfLoadPending( name ) == false && loadDefinition( name, definition );
        if ( bDefinitionLoaded == false || validateDepth( name ) == false )
            return false;
        const bool bMatchFree = matchID != 0 && _stack.findMatchID() == 0;
        if ( definition.isMatch() == false || bMatchFree == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.MatchRefused", "Match %# for minigame '%#' is refused - %#", matchID, name,
                             _stack.findMatchID() != 0 ? "another match is still running" : "it is not a match minigame or carries no match id" );
            return false;
        }
        leaveObserved( 0 ); // 매치 세션은 허브 세션의 월드가 아니다 — 보던 하위 레벨을 거두고 들어간다
        if ( enterDefinition( std::move( definition ), nullopt ) == false )
            return false;
        _stack.findTop()->_matchID = matchID;
        return true;
    }

    bool MinigameSubsystem::enterDefinition( MinigameDef definition, const optional<SubLevelPlacement>& placement )
    {
        const string                          name{ definition._name.view() }; // 정의를 칸으로 옮긴 뒤에도 쓴다
        Scene* const                          pScene      = MinigameSubsystem::findActivePlayScene();
        const SceneNetContextSubsystem* const pLink       = pScene != nullptr ? &pScene->getObjectManager()->getSubsystem<SceneNetContextSubsystem>() : nullptr;
        const bool                            bReplicated = definition._entry == MinigameEntry::SubLevel && pLink != nullptr && pLink->isBound();
        if ( bReplicated && game::getSubsystem<const MinigameSettings>()._subLevelReady <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.ReadyLimitMissing", "Minigame '%#' is refused - EngineConfig _minigame._subLevelReady must be > 0 (Config/Engine/EngineConfig.json)", name );
            return false;
        }
        const bool bServerOwned = bReplicated && pLink->hasAuthority() == false;
        if ( isObserving() || bServerOwned )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.ServerEnters", "Minigame '%#' is refused - this world belongs to a server; only the server enters and leaves sub-level minigames", name );
            return false;
        }
        const bool bNoAnchor = pScene == nullptr || placement.has_value() == false;
        if ( definition._entry == MinigameEntry::SubLevel && bNoAnchor )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SubLevelNeedsAnchor", "Minigame '%#' (entry=\"SubLevel\") is added at the transform of the object that enters it - %#", name,
                             pScene == nullptr ? "there is no active scene" : "no anchor object was given (MinigameTriggerComponent, or minigame.enter <name> <object>)" );
            return false;
        }
        // 진입은 원자적이다 — 검사가 끝난 뒤 덮을 미니게임의 범위만 끄고(같은 서비스를 둘이 걸 수 없다), 새 것이 지면 다시 켠다.
        // 맵의 컴포넌트가 씬 적용(`beginPlay`) 때 기능 서비스 · 카탈로그를 찾으므로 켜기는 맵 요청 앞이다.
        deactivateScope();
        MinigameReturnPoint returnPoint{ MinigameEntranceReturn{} };
        if ( definition._entry == MinigameEntry::SubLevel )
        {
            returnPoint = MinigameSubLevelReturn{ pScene->getSourcePath(), definition._name };
        }
        else if ( tryMakeSceneReturn( definition, returnPoint ) == false )
        {
            activateTop();
            return false;
        }
        unique_ptr<ScopedGameFeature> pScope = activate( definition, ActivationRole::Player );
        if ( pScope == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' could not be activated (see the messages above) - the covered minigame is active again", name );
            activateTop(); // 만든 돌아올 자리(저장 막기 포함)는 여기서 버려진다
            return false;
        }
        const string mapPath = definition._map.get();
        const bool   bSub    = definition._entry == MinigameEntry::SubLevel;
        _stack.push( MinigameFrame{ std::move( definition ), std::move( returnPoint ) }, _owner.getSaveBlockList() );
        _pActive = std::move( pScope );
        if ( bSub )
        {
            // 하위 레벨 이름은 미니게임 이름이다 — 나올 때 그 이름으로 뺀다. 자리는 진입을 건 사물의 변환이다(언리얼 레벨 인스턴스 액터).
            // 넷 세션이면 클라이언트가 맵을 다 읽을 때까지 짓지 않는다(`updateServerEntries` 가 푼다) — 서버에만 선 바닥 · 벽을 클라이언트의 예측이 모르는 동안을 만들지 않는다.
            SceneSubLevelSubsystem&  subLevels = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
            const SubLevelBuildStart start     = bReplicated ? SubLevelBuildStart::OnRelease : SubLevelBuildStart::WhenRead;
            if ( subLevels.addSubLevel( *pScene, name, mapPath, *placement, start ) == false )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.SubLevelRefused", "Minigame '%#': the map '%#' could not be added to the active scene (see the messages above)", name, mapPath.c_str() );
                discardTop();
                return false;
            }
            return true;
        }
        if ( requestAwaitedScene( mapPath, &MinigameSubsystem::onMapLoaded ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.MapRequestRefused", "Minigame '%#': the map '%#' could not be requested", name, mapPath.c_str() );
            discardTop();
            return false;
        }
        return true;
    }

    bool MinigameSubsystem::switchTo( string_view name )
    {
        MinigameFrame* const pTop = _stack.findTop();
        if ( pTop == nullptr )
            return enter( name );
        if ( rejectIfLoadPending( name ) )
            return false;
        MinigameDef definition;
        if ( loadDefinition( name, definition ) == false || validateEntry( definition, MinigameSubsystemInternal::isNetSessionActive() ) == false )
            return false;
        // 교체는 씬 전환 미니게임끼리다 — 하위 레벨은 얹은 씬이 돌아올 자리라 바꾸면 바탕이 어긋난다(나간 뒤 들어간다).
        if ( definition._entry != MinigameEntry::SceneSwitch || std::holds_alternative<MinigameSubLevelReturn>( pTop->_returnPoint ) )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SwitchNeedsSceneSwitch", "Minigame switch to '%#' is refused - only scene-switch minigames replace each other (leave the sub-level minigame, then enter)", name );
            return false;
        }
        if ( pTop->_definition._name == definition._name )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.AlreadyActive", "Minigame '%#' is already active - leave it first", name );
            return false;
        }
        // 매치는 배정(`enterMatch`)으로만 들어가고 결과를 보고하며 나간다 — 교체는 둘 다 건너뛴다.
        if ( definition.isMatch() || pTop->_matchID != 0 )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SwitchMatch", "Minigame switch to '%#' is refused - a match is entered through matchmaking and left with a result", name );
            return false;
        }
        deactivateScope();
        unique_ptr<ScopedGameFeature> pScope = activate( definition, ActivationRole::Player );
        if ( pScope == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' could not be activated (see the messages above) - the previous minigame is active again", name );
            activateTop();
            return false;
        }
        MinigameDef previous = std::move( pTop->_definition ); // 돌아올 자리는 그대로 둔다
        pTop->_definition    = std::move( definition );
        pTop->updateSaveBlock( _owner.getSaveBlockList() );
        _pActive             = std::move( pScope );
        const string mapPath = pTop->_definition._map.get();
        if ( requestAwaitedScene( mapPath, &MinigameSubsystem::onMapLoaded ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.MapRequestRefused", "Minigame '%#': the map '%#' could not be requested", name, mapPath.c_str() );
            deactivateScope();
            pTop->_definition = std::move( previous );
            pTop->updateSaveBlock( _owner.getSaveBlockList() );
            activateTop();
            return false;
        }
        SW_LOG_INFO_ID( "MinigameSubsystem.Switched", "Minigame '%#' replaces '%#' (the scene to return to is kept)", name, previous._name.c_str() );
        return true;
    }

    bool MinigameSubsystem::leave( const hashed_string& resultName, vector<MinigameResultValue> listValue )
    {
        if ( rejectIfLoadPending( "leave" ) )
            return false;
        MinigameFrame frame;
        if ( _stack.pop( frame ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NothingToLeave", "There is no minigame to leave" );
            return false;
        }
        deactivateScope();
        frame.removeMatchScore( listValue );
        MinigameResult result{ frame._definition._name, resultName, std::move( listValue ) };
        // 하위 레벨은 그 자리에서 끝난다 — 빼고, 덮였던 미니게임을 다시 켜고, 결과를 넘긴다.
        if ( const MinigameSubLevelReturn* const pSubLevel = std::get_if<MinigameSubLevelReturn>( &frame._returnPoint ) )
        {
            removeSubLevel( *pSubLevel );
            activateTop();
            deliverResult( result );
            return true;
        }
        const string scenePath = findReturnScene( frame );
        // 찍은 씬은 돌아간 씬이 활성이 된 자리에서 되살린다(`restoreReturnScene`) — 끝 알림에서 되살리면 문서 내용이 먼저 시작해 게임 모드 시작 · 내비메시 굽기가 두 번 돈다.
        const GameSceneSubsystem::SceneActivatedFunction restoreScene = SW_DELEGATE_METHOD( GameSceneSubsystem::SceneActivatedFunction, &MinigameSubsystem::restoreReturnScene, this );
        if ( scenePath.empty() || requestAwaitedScene( scenePath, &MinigameSubsystem::onReturnLoaded, {}, GameSceneSubsystem::kGameplayTravel, restoreScene ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.ReturnRequestRefused", "Leaving minigame '%#' is refused - the scene to return to '%#' could not be requested (an entry with no scene to return to needs GameSettings entranceScene or startMap)",
                             result._minigame.c_str(), scenePath.c_str() );
            _stack.push( std::move( frame ), _owner.getSaveBlockList() ); // 칸은 그대로다(쥔 저장 막기도)
            activateTop();
            return false;
        }
        // 덮였던 미니게임은 씬 복원 전에 켠다 — 돌아간 씬의 컴포넌트가 씬 적용(`beginPlay`) 때 그 서비스를 찾는다. 결과는 복원 뒤에 넘긴다.
        activateTop();
        _pReturning = make_unique<PendingReturn>( PendingReturn{ std::move( frame ), std::move( result ), scenePath, false } );
        return true;
    }

    string MinigameSubsystem::findReturnScene( const MinigameFrame& frame )
    {
        // 찍은 씬(씬 전환) 또는 입구 씬(돌아올 씬 없음). 갈래가 늘면 아래 visit 이 빠진 갈래를 컴파일에서 잡는다.
        return std::visit(
            []( const auto& returnPoint ) -> string
        {
            using T = std::decay_t<decltype( returnPoint )>;
            if constexpr ( std::is_same_v<T, MinigameSuspendedScene> )
            {
                return returnPoint._scenePath;
            }
            else if constexpr ( std::is_same_v<T, MinigameEntranceReturn> )
            {
                return game::getSubsystem<GameSceneSubsystem>().getEntranceScene();
            }
            else
            {
                static_assert( std::is_same_v<T, MinigameSubLevelReturn>, "every return point kind has a way back" );
                return returnPoint._scenePath; // 바탕 씬에 얹혀 있다
            }
        },
            frame._returnPoint );
    }

    bool MinigameSubsystem::isInSavedMinigame( const vector<MinigameSavedFrame>& listFrame ) const
    {
        return isEntering() == false && isLeaving() == false && _stack.matches( listFrame );
    }

    void MinigameSubsystem::applySavedMinigame( vector<MinigameSavedFrame> listFrame )
    {
        _stack.applyReturnPoints( std::move( listFrame ), _owner.getSaveBlockList() );
    }

    bool MinigameSubsystem::travelToSavedMinigame( vector<MinigameSavedFrame> listFrame, const string& scenePath, const Delegate<void( Scene* pScene )>& onLoaded, uint32 sessionTravel,
                                                   const Delegate<void( Scene& scene )>& onActivated )
    {
        SW_ASSERT( listFrame.empty() == false );
        if ( rejectIfLoadPending( "load" ) )
            return false;
        const uint32 depthLimit = game::getSubsystem<const MinigameSettings>()._stackDepthLimit;
        if ( listFrame.size() > depthLimit )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SavedDepthOverLimit", "The save was made %# minigames deep but the limit is %# (EngineConfig _minigame._stackDepthLimit) - it is not loaded",
                             static_cast<uint32>( listFrame.size() ), depthLimit );
            return false;
        }
        MinigameStack saved;
        for ( MinigameSavedFrame& frame : listFrame )
        {
            MinigameDef definition;
            if ( loadDefinition( frame._minigame.view(), definition ) == false || validateEntry( definition, MinigameSubsystemInternal::isNetSessionActive() ) == false )
                return false;
            // 세이브 뒤에 들어가는 방식이 바뀐 정의다 — 돌아올 자리와 어긋난 칸으로 되살리지 않는다.
            const bool bSubLevelFrame = std::holds_alternative<MinigameSubLevelReturn>( frame._returnPoint );
            if ( bSubLevelFrame != ( definition._entry == MinigameEntry::SubLevel ) )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.SavedEntryChanged", "Minigame '%#' is entered in another way than when the save was made - it is not loaded", definition._name.c_str() );
                return false;
            }
            saved.push( MinigameFrame{ std::move( definition ), std::move( frame._returnPoint ) }, _owner.getSaveBlockList() );
        }
        // 들어가기와 같은 순서다 — 지금 것을 끄고 세이브의 맨 위를 켠 뒤 맵을 요청한다(맵의 컴포넌트가 씬 적용 때 서비스를 찾는다). 지면 지금 칸을 다시 켠다.
        deactivateScope();
        unique_ptr<ScopedGameFeature> pScope = activate( saved.findTop()->_definition, ActivationRole::Player );
        if ( pScope == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' could not be activated (see the messages above) - the save is not loaded", saved.findTop()->_definition._name.c_str() );
            activateTop();
            return false;
        }
        _pPreviousStack = make_unique<MinigameStack>( std::move( _stack ) );
        _stack          = std::move( saved );
        _pActive        = std::move( pScope );
        if ( requestAwaitedScene( scenePath, &MinigameSubsystem::onSavedMapLoaded, onLoaded, sessionTravel, onActivated ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.MapRequestRefused", "Minigame '%#': the saved scene '%#' could not be requested", _stack.findTop()->_definition._name.c_str(), scenePath.c_str() );
            deactivateScope();
            _stack = std::move( *_pPreviousStack );
            _pPreviousStack.reset();
            activateTop();
            return false;
        }
        return true;
    }

    void MinigameSubsystem::onSavedMapLoaded( Scene* pScene )
    {
        const unique_ptr<MinigameStack> pPrevious = std::move( _pPreviousStack );
        if ( pScene != nullptr )
            return;
        SW_LOG_ERROR_ID( "MinigameSubsystem.SavedMapNotOpened", "The saved minigame scene did not open (failed or replaced by a later request) - the minigames before the load are active again" );
        deactivateScope();
        _stack = std::move( *pPrevious );
        activateTop();
    }

    void MinigameSubsystem::requestLeave( const hashed_string& resultName )
    {
        if ( _stack.isEmpty() )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NothingToLeave", "There is no minigame to leave" );
            return;
        }
        if ( _pendingLeave.has_value() )
        {
            SW_LOG_WARNING_ID( "MinigameSubsystem.LeaveAlreadyRequested", "Minigame leave with result '%#' is dropped - a leave with result '%#' was requested first in this frame",
                               resultName.c_str(), _pendingLeave->_resultName.c_str() );
            return;
        }
        vector<MinigameResultValue> listValue;
        collectDirectorResults( listValue );
        _pendingLeave = MinigameResult{ hashed_string{}, resultName, std::move( listValue ) };
    }

    void MinigameSubsystem::requestQuit()
    {
        if ( rejectIfLoadPending( "quit" ) == false )
            requestLeave( hashed_string( kQuitResult ) );
    }

    bool MinigameSubsystem::isInMinigame( const MinigameReturnPoint& returnPoint, const GameObject& object )
    {
        const MinigameSubLevelReturn* const pSubLevel = std::get_if<MinigameSubLevelReturn>( &returnPoint );
        if ( pSubLevel == nullptr )
            return true; // 씬 전환 — 활성 씬이 통째로 그 미니게임이다
        const GameObjectManager* const pManager = object.getManager();
        return pManager != nullptr && pManager->getSubsystem<SceneSubLevelSubsystem>().isObjectInSubLevel( pSubLevel->_subLevelName.view(), object.getObjectID() );
    }

    void MinigameSubsystem::collectDirectorResults( vector<MinigameResultValue>& outListValue ) const
    {
        Scene* const pScene = MinigameSubsystem::findActivePlayScene();
        if ( pScene == nullptr )
            return; // 맵이 없다 — 디렉터도 없다
        const MinigameReturnPoint&                                    returnPoint = _stack.findTop()->_returnPoint;
        const ComponentRegistry::InterfaceView<IMinigameResultSource> listSource  = pScene->getObjectManager()->getComponentRegistry().getAllInterfaces<IMinigameResultSource>();
        for ( size_t index = 0; index < listSource.size(); ++index )
        {
            const Component* const pComponent  = listSource.getComponent( index );
            const bool             bInMinigame = isInMinigame( returnPoint, pComponent->getOwner() );
            // 열린 판의 디렉터만 낸다 — 시작하지 못한 디렉터의 값은 한 판 상태가 아니다.
            const GameModeComponent* const pGameMode = castTo<GameModeComponent>( pComponent );
            const bool                     bStarted  = pGameMode != nullptr && pGameMode->isStarted();
            if ( bInMinigame && bStarted )
                listSource[index]->collectMinigameResult( outListValue );
        }
    }

    optional<int64> MinigameSubsystem::findMatchScore() const
    {
        const MinigameDef* const pActive = findActiveDefinition();
        if ( pActive == nullptr || pActive->isMatch() == false )
            return nullopt;
        vector<MinigameResultValue> listValue;
        collectDirectorResults( listValue );
        for ( const MinigameResultValue& value : listValue )
        {
            if ( value._name == pActive->_matchScore )
                return value._amount;
        }
        return nullopt;
    }

    void MinigameSubsystem::requestEnter( string_view name, const optional<SubLevelPlacement>& placement )
    {
        if ( _pendingEnter.empty() == false )
        {
            SW_LOG_WARNING_ID( "MinigameSubsystem.EnterAlreadyRequested", "Minigame '%#' is dropped - '%#' was requested first in this frame", name, _pendingEnter.c_str() );
            return;
        }
        _pendingEnter     = string( name );
        _pendingPlacement = placement;
    }

    bool MinigameSubsystem::preload( string_view name )
    {
        SceneSubsystem* const pSceneManager = game::findSubsystem<SceneSubsystem>();
        MinigameDef           definition;
        if ( pSceneManager == nullptr || loadDefinition( name, definition ) == false )
            return false;
        const ScenePreloadResult preloadResult = pSceneManager->preloadScene( definition._map.get() );
        SW_LOG_INFO_ID( "MinigameSubsystem.Preload", "Minigame '%#': %#", definition._name.c_str(), MinigameSubsystemInternal::getPreloadResultText( preloadResult ) );
        return true;
    }

    void MinigameSubsystem::update()
    {
        // 되살린 씬의 결과를 먼저 알린다 — 앞 프레임에 되살린 오브젝트가 상태를 받고 시작한 뒤라 보상이 복원 값에 덮이지 않는다.
        deliverPendingResults();
        discardTopIfSubLevelFailed(); // 하위 레벨 맵은 비동기로 읽는다 — 읽지 못했으면 진입을 되돌린다
        updateReplication();
        // 다시 읽힌 카탈로그를 먼저 건다 — 이 프레임의 진입 · 컴포넌트가 새 판을 찾는다.
        if ( _pActive != nullptr )
            _pActive->rebindReloadedCatalogs();
        // 나가기가 먼저다 — 같은 프레임에 끝난 미니게임의 트리거가 다음 진입을 맡겨도 끝낸 칸 위에 쌓지 않는다(나가기가 맵을 기다리면 진입은 `rejectIfLoadPending` 이 거절한다).
        // 다른 진입 · 나가기가 맵을 기다리는 동안은 미룬다 — 거절되면 끝난 판의 결과가 사라지고 그 판은 다시 끝내지 않는다.
        const bool bIdle = isEntering() == false && isLeaving() == false;
        if ( _pendingLeave.has_value() && bIdle )
        {
            MinigameResult pending = std::move( *_pendingLeave );
            _pendingLeave          = nullopt;
            (void)leave( pending._resultName, std::move( pending._listValue ) ); // 실패는 leave 가 알렸다
        }
        if ( _pendingEnter.empty() )
            return;
        const string                      name      = std::move( _pendingEnter );
        const optional<SubLevelPlacement> placement = _pendingPlacement;
        _pendingEnter.clear();
        _pendingPlacement = nullopt;
        (void)enter( name, placement ); // 실패는 enter 가 알렸다
    }

    const MinigameDef* MinigameSubsystem::findActiveDefinition() const
    {
        const MinigameFrame* const pTop = _stack.findTop();
        return ( _pActive != nullptr && pTop != nullptr && isObserving() == false ) ? &pTop->_definition : nullptr;
    }

    string MinigameSubsystem::describeActive() const
    {
        const MinigameDef* const pActive = isEntering() ? nullptr : findActiveDefinition();
        return pActive != nullptr ? string( pActive->_name.c_str() ) : string( "none" );
    }

    void MinigameSubsystem::activateTop()
    {
        const MinigameFrame* const pTop = _stack.findTop();
        if ( pTop == nullptr || _pActive != nullptr )
            return;
        // 같은 정의는 덮이기 전까지 켜져 있었다 — 다시 켜지 않으면(그 사이 기능 모듈이 내려갔다) 칸은 남기고 켜진 미니게임 없이 둔다(나가기는 그대로 된다).
        _pActive = activate( pTop->_definition, ActivationRole::Player );
        if ( _pActive == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.CoveredNotActivated", "Minigame '%#' could not be activated again (see the messages above) - it stays stacked without its features",
                             pTop->_definition._name.c_str() );
        }
    }

    void MinigameSubsystem::deactivateScope()
    {
        _awaitedLoad = 0; // 기다리던 맵의 완료 알림이 와도 할 일이 없다
        if ( _pActive == nullptr )
            return;
        const uint32 leakCount = _pActive->deactivate(); // 범위가 건 역순으로 거두고 남은 것을 알린다
        _leakCount += leakCount;
        SW_LOG_INFO_ID( "MinigameSubsystem.Deactivated", "Minigame '%#' is deactivated (%# left behind)", _pActive->getName().c_str(), leakCount );
        _pActive.reset();
    }

    void MinigameSubsystem::discardTop()
    {
        deactivateScope();
        MinigameFrame dropped;
        (void)_stack.pop( dropped ); // 부르는 쪽이 칸이 있는 것을 안다 — 그 돌아올 자리(저장 막기)도 버린다
        activateTop();
    }

    void MinigameSubsystem::discardTopIfSubLevelFailed()
    {
        const MinigameFrame* const          pTop      = _stack.findTop();
        const MinigameSubLevelReturn* const pSubLevel = pTop != nullptr ? std::get_if<MinigameSubLevelReturn>( &pTop->_returnPoint ) : nullptr;
        Scene* const                        pScene    = pSubLevel != nullptr ? MinigameSubsystem::findActivePlayScene() : nullptr;
        if ( pScene == nullptr || pScene->getSourcePath() != pSubLevel->_scenePath )
            return;
        SubLevelState state{ SubLevelState::Loading };
        const bool    bFailed = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>().findSubLevelState( pSubLevel->_subLevelName.view(), state ) && state == SubLevelState::Failed;
        if ( bFailed == false )
            return;
        SW_LOG_ERROR_ID( "MinigameSubsystem.SubLevelFailed", "Minigame '%#': its map could not be loaded as a sub-level (see the messages above) - the entry is undone", pTop->_definition._name.c_str() );
        removeSubLevel( *pSubLevel ); // 실패한 칸을 목록에서 지운다 — 같은 이름으로 다시 들어갈 수 있게
        discardTop();
    }

    void MinigameSubsystem::removeSubLevel( const MinigameSubLevelReturn& returnPoint )
    {
        // 하위 레벨은 바탕 씬이 아직 활성일 때만 뺀다 — 씬이 바뀌었으면 씬 끝내기가 이미 버렸다.
        Scene* const pScene = MinigameSubsystem::findActivePlayScene();
        if ( pScene == nullptr || pScene->getSourcePath() != returnPoint._scenePath )
            return;
        SceneSubLevelSubsystem& subLevels = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        SubLevelState           state{ SubLevelState::Queued };
        if ( subLevels.findSubLevelState( returnPoint._subLevelName.view(), state ) && state != SubLevelState::Removing )
            (void)subLevels.removeSubLevel( returnPoint._subLevelName.view() ); // 방금 찾은 이름이다
    }

    void MinigameSubsystem::deliverResult( const MinigameResult& result )
    {
        _lastResult = result;
        SW_LOG_INFO_ID( "MinigameSubsystem.Finished", "Minigame '%#' finished (result '%#')", result._minigame.c_str(), result._resultName.c_str() );
        _onFinished.broadcast( result );
    }

    void MinigameSubsystem::deliverPendingResults()
    {
        const SceneSubsystem* const pSceneManager = game::findSubsystem<SceneSubsystem>();
        const Scene* const          pScene        = MinigameSubsystem::findActivePlayScene();
        const bool                  bSceneStable  = _stack.getResultCount() != 0 && pScene != nullptr && pSceneManager->isTransitioning() == false;
        const bool                  bMoving       = bSceneStable && ( isEntering() || isLeaving() );
        if ( bSceneStable == false || bMoving )
            return;
        // 꺼낸 뒤에 넘긴다 — 받는 쪽이 다시 나가기 · 들어가기를 맡겨도 같은 결과가 두 번 가지 않는다.
        for ( const MinigameResult& result : _stack.takeResults( pScene->getSourcePath() ) )
        {
            deliverResult( result );
        }
    }

    void MinigameSubsystem::onSceneLoadRequested( const string& scenePath, SceneLoadKind kind, const TaskFuture<SceneHandle>& /*future*/ )
    {
        if ( kind != SceneLoadKind::Travel || _bRequestingScene == SW_TRUE )
            return; // 도구가 연 씬이거나 이 흐름의 요청이다
        const bool bInMinigame = _stack.isEmpty() == false || isLeaving() || isObserving();
        if ( bInMinigame )
            clearForOutsideTravel( scenePath );
        if ( game::getSubsystem<GameSceneSubsystem>().isTitleScene( scenePath ) )
            _stack.clearResults(); // 하던 게임이 끝났다 — 다음 게임의 허브가 지난 게임의 보상을 받지 않는다
    }

    void MinigameSubsystem::onWorldPlayChanged( bool bPlaying )
    {
        if ( bPlaying )
        {
            enterMinigameOfActiveScene();
            return;
        }
        // 컴포넌트가 끝난 뒤다 — 에디터가 멈춘 플레이의 범위 · 칸 · 맡긴 일이 다음 플레이에 남지 않게 한다.
        _pendingEnter.clear();
        _pendingPlacement      = nullopt;
        const bool bInMinigame = _stack.isEmpty() == false || isLeaving() || isObserving();
        if ( bInMinigame )
            clearForOutsideTravel( "(the world stopped playing)" );
        _stack.clearResults();
    }

    void MinigameSubsystem::enterMinigameOfActiveScene()
    {
        const Scene* const pScene      = MinigameSubsystem::findActivePlayScene();
        const bool         bSceneNamed = pScene != nullptr && pScene->getSourcePath().empty() == false;
        const bool         bFlowFree   = bSceneNamed && _stack.isEmpty() && isEntering() == false && isLeaving() == false;
        if ( bFlowFree == false )
            return;
        const string                                            sceneID     = pScene->getSourcePath();
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameSubsystemInternal::loadCatalogs( _gamePack._packRoot.get() );
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotListed", "The minigames of pack '%#' cannot be listed: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
            return;
        }
        vector<string> listOwner;
        // 매치는 배정으로만 들어간다 — 혼자 하는 미니게임과 맵을 나눠도 이 씬은 하나로 정해진다
        MinigameSubsystemInternal::collectOwnersOfMap( *listCatalog, sceneID, []( const MinigameDef& definition )
        { return definition._entry == MinigameEntry::SceneSwitch && definition.isMatch() == false; }, listOwner );
        if ( listOwner.size() > 1 )
        {
            SW_LOG_WARNING_ID( "MinigameSubsystem.SceneOfSeveralMinigames", "Scene '%#' is the map of minigames '%#' and '%#' - the world plays it without a minigame", sceneID.c_str(),
                               listOwner[0].c_str(), listOwner[1].c_str() );
            return;
        }
        const string found = listOwner.empty() ? string{} : listOwner.front();
        MinigameDef  definition;
        const bool   bDefinitionLoaded = found.empty() == false && loadDefinition( found, definition );
        const bool   bCanEnter         = bDefinitionLoaded && validateEntry( definition, MinigameSubsystemInternal::isNetSessionActive() ) && validateDepth( found );
        if ( bCanEnter == false )
            return; // 미니게임의 맵이 아니거나 까닭을 남겼다
        unique_ptr<ScopedGameFeature> pScope = activate( definition, ActivationRole::Player );
        if ( pScope == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' of the active scene could not be activated (see the messages above)", found.c_str() );
            return;
        }
        _stack.push( MinigameFrame{ std::move( definition ), MinigameReturnPoint{ MinigameEntranceReturn{} } }, _owner.getSaveBlockList() );
        _pActive = std::move( pScope );
        SW_LOG_INFO_ID( "MinigameSubsystem.EnteredOfScene", "The world starts playing in minigame '%#' - the active scene is its map", found.c_str() );
    }

    void MinigameSubsystem::clearForOutsideTravel( const string& scenePath )
    {
        SW_LOG_INFO_ID( "MinigameSubsystem.ClearedByTravel", "Travel to '%#' was requested outside the minigame flow - the stacked minigames and the scenes to return to are dropped",
                        scenePath.c_str() );
        // 끝난 판의 결과는 그 바탕 씬이 다시 설 때 받는다 — 이동이 세이브 불러오기 · 타이틀이면 그쪽이 버린다.
        if ( _pReturning != nullptr )
            _stack.pushResult( _pReturning->_scenePath, std::move( _pReturning->_result ) );
        MinigameFrame* const pTop = _stack.findTop();
        if ( _pendingLeave.has_value() && pTop != nullptr )
        {
            pTop->removeMatchScore( _pendingLeave->_listValue );
            _stack.pushResult( findReturnScene( *pTop ), MinigameResult{ pTop->_definition._name, _pendingLeave->_resultName, std::move( _pendingLeave->_listValue ) } );
        }
        _pReturning.reset();     // 저장 막기도 풀린다 — 새 씬(세이브 · 타이틀)이 바깥 진행이다
        _pPreviousStack.reset(); // 세이브의 맵을 기다리던 부른 쪽은 밀려난 로드의 끝(nullptr)을 받는다
        _pendingLeave = nullopt; // 맡긴 나가기의 칸은 방금 버렸다
        _listObserved.clear();   // 하위 레벨은 씬 끝내기가 버린다 — 새 월드의 목록은 서버가 처음부터 보낸다
        deactivateScope();
        _stack.clear();
    }

    void MinigameSubsystem::onMapLoaded( Scene* pScene )
    {
        const MinigameFrame* const pTop = _stack.findTop();
        if ( pScene != nullptr )
        {
            SW_LOG_INFO_ID( "MinigameSubsystem.Entered", "Minigame '%#' is entered (%#)", pTop->_definition._name.c_str(), pTop->_definition._map.c_str() );
            return;
        }
        SW_LOG_ERROR_ID( "MinigameSubsystem.MapNotOpened", "Minigame '%#': the map '%#' did not open (failed or replaced by a later request) - the minigame is left without restoring",
                         pTop->_definition._name.c_str(), pTop->_definition._map.c_str() );
        discardTop(); // 바탕 씬이 그대로 섰다 — 덮였던 미니게임을 다시 켠다
    }

    void MinigameSubsystem::restoreReturnScene( Scene& scene )
    {
        const MinigameSuspendedScene* const pSuspended = _pReturning != nullptr ? std::get_if<MinigameSuspendedScene>( &_pReturning->_frame._returnPoint ) : nullptr;
        if ( pSuspended == nullptr )
            return; // 물린 나가기(장치 밖 이동이 같은 씬을 열었다)이거나 입구 씬이다 — 연 그대로 시작한다
        // 세이브 불러오기와 같은 길이다 — 찍은 씬이 활성이 된 자리에서 같은 목적의 봉투를 읽는다(`SaveGameSubsystem::restoreLoadedScene`).
        // 세이브에서 되살린 칸은 이 실행에서 찍은 스냅숏이 없다 — 세이브 목적의 봉투로 되살린다.
        _pReturning->_bRestored = pSuspended->_snapshot.empty() ? _owner.restoreSnapshot( SerializePurpose::SaveGame, pSuspended->_saveSnapshot, nullptr )
                                                                : _owner.restoreSnapshot( SerializePurpose::Snapshot, pSuspended->_snapshot, nullptr );
        if ( _pReturning->_bRestored && pSuspended->_bServerWorld == SW_TRUE )
            scene.getObjectManager()->getSubsystem<SceneNetContextSubsystem>().markServerWorld();
    }

    void MinigameSubsystem::onReturnLoaded( Scene* pScene )
    {
        const unique_ptr<PendingReturn> pReturn = std::move( _pReturning ); // 끝나면 저장 막기가 풀린다
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.ReturnSceneNotOpened", "The scene to return to did not open (failed or replaced by a later request) - the captured scene is dropped and the result of '%#' waits for that scene",
                             pReturn->_result._minigame.c_str() );
            _stack.pushResult( pReturn->_scenePath, std::move( pReturn->_result ) );
            return;
        }
        // 찍은 씬은 활성이 된 자리에서 이미 되살렸다(`restoreReturnScene`). 입구 씬은 새로 연 그대로다.
        if ( const MinigameSuspendedScene* const pSuspended = std::get_if<MinigameSuspendedScene>( &pReturn->_frame._returnPoint ) )
        {
            if ( pReturn->_bRestored == false )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.SceneNotRestored", "The captured scene could not be restored (see the messages above) - it stays as it opened" );
                deliverResult( pReturn->_result );
                return;
            }
            ++_restoreCount;
            SW_LOG_INFO_ID( "MinigameSubsystem.Restored", "Returned to '%#' - the captured scene is restored", pSuspended->_scenePath.c_str() );
            // 복원은 오브젝트를 되살리고 상태 적용 · 시작은 그 뒤 단계다 — 지금 알리면 보상이 복원 값에 덮인다(언리얼 레벨 전환 뒤 BeginPlay 이후의 결과 전달과 같은 자리).
            _stack.pushResult( pReturn->_scenePath, std::move( pReturn->_result ) );
            return;
        }
        // 복원이 파생 인스턴스 상태까지 되감았다 — 미니게임에서 번 것은 그 위에 얹는다.
        deliverResult( pReturn->_result );
    }

    unique_ptr<ScopedGameFeature> MinigameSubsystem::activate( const MinigameDef& definition, ActivationRole role )
    {
        InputSubsystem* const         pInput = game::findSubsystem<InputSubsystem>(); // 입력 서비스가 없는 호스트(전용 서버)는 입력 레이어를 걸지 않는다
        unique_ptr<ScopedGameFeature> scope  = make_unique<ScopedGameFeature>( _gameScope, game::getSubsystem<GlobalVariableManager>(), _gamePack, pInput != nullptr ? &pInput->getInputMap() : nullptr,
                                                                               definition._name, ScopedGameFeature::CatalogRule::Declared, definition._listCatalog );
        if ( scope->activateFeatures( definition._listFeature ) == false )
            return nullptr;
        // 적은 카탈로그를 아무 기능도 읽지 않았으면 데이터와 기능이 어긋났다 — 적지 않은 것을 읽는 쪽은 `ScopedGameFeature::registerCatalog` 가 막았다.
        if ( const hashed_string* const pUnloaded = scope->findUnloadedCatalog() )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.CatalogNotLoaded", "Minigame '%#': catalog '%#' is declared but no feature in features=\"...\" loaded it", definition._name.c_str(), pUnloaded->c_str() );
            return nullptr;
        }
        // 보기만 하는 피어의 플레이어는 들지 않았다 — 조작과 화면은 그대로다.
        const bool bPlayer      = role == ActivationRole::Player;
        const bool bPlayerReady = bPlayer == false || ( pushInputLayers( *scope, definition ) && openLocalUsers( *scope, definition ) );
        if ( bPlayerReady == false )
            return nullptr;
        // UI 는 클라이언트 전용 부분이 연다 — 전용 서버(창구가 없다)는 화면이 없다.
        IGameInstanceClientHook* const pClientHook = bPlayer ? IGameInstanceClientHook::find() : nullptr;
        if ( pClientHook != nullptr && pClientHook->openMinigameUI( *scope, definition ) == false )
            return nullptr;
        scope->finishActivation();
        SW_LOG_INFO_ID( "MinigameSubsystem.Activated", "Minigame '%#' is active (%# features)", definition._name.c_str(), static_cast<uint32>( definition._listFeature.size() ) );
        return scope;
    }

    void MinigameSubsystem::updateReplication()
    {
        Scene* const                          pScene = MinigameSubsystem::findActivePlayScene();
        const SceneNetContextSubsystem* const pLink  = pScene != nullptr ? &pScene->getObjectManager()->getSubsystem<SceneNetContextSubsystem>() : nullptr;
        if ( pLink == nullptr || pLink->isBound() == false )
        {
            stopReplication();
            releaseHeldBuilds( pScene );
            return;
        }
        if ( _replicationHandler.isActive() == false )
        {
            stopReplication(); // 앞 세션의 것(닫힌 세션이 등록을 풀었다)
            const SceneNetContext& value = pLink->get();
            _replicationRole             = value._role;
            if ( _replicationRole == NetPeerRole::Server )
            {
                _replicationServer.initialize( value._pPeers );
                _replicationHandler = value._pRouter->registerHandler( &_replicationServer );
            }
            else
            {
                _replicationClient.initialize( value._pPeers );
                _replicationHandler = value._pRouter->registerHandler( &_replicationClient );
            }
            if ( _replicationHandler.isActive() == false )
            {
                releaseHeldBuilds( pScene );
                return; // 까닭은 라우터가 남겼다
            }
        }
        if ( _replicationRole == NetPeerRole::Server )
            updateServerEntries( *pScene );
        else if ( isEntering() == false && isLeaving() == false )
            updateObserved( *pScene );
    }

    void MinigameSubsystem::stopReplication()
    {
        _replicationHandler.reset();
        leaveObserved( 0 );
    }

    void MinigameSubsystem::releaseHeldBuilds( Scene* pScene )
    {
        if ( pScene == nullptr )
            return;
        SceneSubLevelSubsystem& subLevels = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        for ( const MinigameFrame& frame : _stack.getFrames() )
        {
            if ( const MinigameSubLevelReturn* const pSubLevel = std::get_if<MinigameSubLevelReturn>( &frame._returnPoint ) )
                subLevels.releaseBuild( pSubLevel->_subLevelName.view() );
        }
    }

    void MinigameSubsystem::updateServerEntries( Scene& scene )
    {
        SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        vector<string>          listName;
        for ( const MinigameFrame& frame : _stack.getFrames() )
        {
            const MinigameSubLevelReturn* const pSubLevel = std::get_if<MinigameSubLevelReturn>( &frame._returnPoint );
            if ( pSubLevel != nullptr && pSubLevel->_scenePath == scene.getSourcePath() )
                listName.push_back( string( pSubLevel->_subLevelName.view() ) );
        }
        for ( size_t index = _replicationServer.getEntries().size(); index > 0; --index )
        {
            const string name = _replicationServer.getEntries()[index - 1]._name;
            if ( VectorUtil::contains( listName, name ) == false )
                _replicationServer.removeEntry( name );
        }
        const MonotonicNanoseconds now           = game::getSubsystem<DeterministicRunSubsystem>().getClock().now();
        const MonotonicNanoseconds readyDeadline = now + game::getSubsystem<const MinigameSettings>()._subLevelReady;
        for ( const string& name : listName )
        {
            const MinigameNetEntry* const     pEntry    = VectorUtil::findBy<&MinigameNetEntry::_name>( _replicationServer.getEntries(), name );
            const optional<SubLevelPlacement> placement = subLevels.findPlacement( name );
            const bool                        bHeld     = subLevels.isBuildHeld( name );
            SubLevelState                     state{ SubLevelState::Loading };
            if ( placement.has_value() == false || subLevels.findSubLevelState( name, state ) == false )
                continue; // 짓지 못해 곧 되돌린다(`discardTopIfSubLevelFailed`)
            if ( pEntry == nullptr && _replicationServer.addEntry( name, *placement, bHeld == false, readyDeadline ) == false )
            {
                subLevels.releaseBuild( name ); // 까닭은 남겼다 — 서버의 판은 그대로 세운다
                continue;
            }
            const bool bHeldAndLoaded = bHeld && state != SubLevelState::Loading;
            if ( bHeldAndLoaded == false || _replicationServer.isReady( name, now ) == false )
                continue;
            subLevels.releaseBuild( name );
            _replicationServer.releaseEntry( name );
        }
        _replicationServer.update();
    }

    void MinigameSubsystem::updateObserved( Scene& scene )
    {
        if ( _replicationClient.isKnown() == false )
        {
            leaveObserved( 0 );
            return;
        }
        // 서버는 위에서부터 나온다 — 같은 앞부분은 그대로 두고 달라진 것부터 거두고 다시 세운다.
        const vector<MinigameNetEntry>& listEntry   = _replicationClient.getEntries();
        size_t                          kept        = 0;
        const size_t                    sharedCount = _listObserved.size() < listEntry.size() ? _listObserved.size() : listEntry.size(); // 반복은 두 목록의 크기를 바꾸지 않는다
        while ( kept < sharedCount && _listObserved[kept]._entryID == listEntry[kept]._entryID )
        {
            ++kept;
        }
        leaveObserved( kept );
        SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        for ( size_t index = _listObserved.size(); index < listEntry.size(); ++index )
        {
            SubLevelState state{ SubLevelState::Loading };
            if ( subLevels.findSubLevelState( listEntry[index]._name, state ) )
                break; // 같은 이름의 앞 것을 내리는 중이다 — 다음 갱신에 세운다
            enterObserved( scene, listEntry[index] );
        }
        for ( size_t index = 0; index < _listObserved.size(); ++index )
        {
            ObservedMinigame& observed = _listObserved[index];
            SubLevelState     state{ SubLevelState::Failed };
            if ( observed._bFailed == SW_FALSE )
            {
                const bool bFound = subLevels.findSubLevelState( listEntry[index]._name, state );
                observed._bFailed = bFound == false || state == SubLevelState::Failed ? SW_TRUE : SW_FALSE;
                if ( bFound && state == SubLevelState::Failed )
                    (void)subLevels.removeSubLevel( listEntry[index]._name ); // 방금 찾은 이름이다
            }
            const bool bAnswerDue = observed._bFailed == SW_TRUE || state != SubLevelState::Loading;
            if ( observed._bAnswered == SW_FALSE && bAnswerDue )
            {
                observed._bAnswered = SW_TRUE;
                _replicationClient.sendReady( observed._entryID, observed._bFailed == SW_FALSE );
            }
            if ( listEntry[index]._bReleased == SW_TRUE )
                subLevels.releaseBuild( listEntry[index]._name );
        }
    }

    void MinigameSubsystem::enterObserved( Scene& scene, const MinigameNetEntry& entry )
    {
        ObservedMinigame observed;
        observed._entryID   = entry._entryID;
        observed._scenePath = scene.getSourcePath();
        observed._bFailed   = SW_TRUE;
        // 맵은 이 피어의 정의에서 온다 — 선에는 이름뿐이다.
        MinigameDef definition;
        const bool  bUsable = loadDefinition( entry._name, definition ) && definition._entry == MinigameEntry::SubLevel && definition.isMatch() == false;
        // 서버에서는 이것이 맨 위다. 아래 것은 쓸 수 없는 항목에도 덮이고(같은 서비스를 둘이 걸 수 없다) 이것이 내려갈 때 다시 켜진다(`leaveObserved`).
        deactivateScope();
        if ( bUsable == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.ObservedNotUsable", "The server entered minigame '%#' but it is not a sub-level minigame of this client - it is not added", entry._name );
            _listObserved.push_back( std::move( observed ) ); // 정의가 없어 위 항목이 내려간 뒤에도 켜지지 않는다(`activateObservedTop`)
            return;
        }
        const string mapPath = definition._map.get();
        observed._definition = std::move( definition );
        _listObserved.push_back( std::move( observed ) );
        activateObservedTop(); // 맵의 컴포넌트가 시작할 때 기능 서비스 · 카탈로그를 찾는다 — 더하기 앞이다
        SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        if ( _pActive != nullptr && subLevels.addSubLevel( scene, entry._name, mapPath, entry._placement, SubLevelBuildStart::OnRelease ) )
            _listObserved.back()._bFailed = SW_FALSE;
        else
            SW_LOG_ERROR_ID( "MinigameSubsystem.ObservedNotAdded", "The server entered minigame '%#' but it could not be added here (see the messages above)", entry._name );
    }

    void MinigameSubsystem::leaveObserved( size_t count )
    {
        if ( _listObserved.size() <= count )
            return;
        deactivateScope();
        while ( _listObserved.size() > count )
        {
            const ObservedMinigame& observed = _listObserved.back();
            if ( observed._bFailed == SW_FALSE )
                removeSubLevel( MinigameSubLevelReturn{ observed._scenePath, observed._definition->_name } ); // 세운 항목만 정의를 가진다
            _listObserved.pop_back();
        }
        activateObservedTop();
    }

    void MinigameSubsystem::activateObservedTop()
    {
        if ( _listObserved.empty() )
        {
            activateTop();
            return;
        }
        const optional<MinigameDef>& definition = _listObserved.back()._definition;
        _pActive                                = definition.has_value() ? activate( *definition, ActivationRole::Observer ) : nullptr;
    }

    bool MinigameSubsystem::isServerWorldReady() const
    {
        const Scene* const                    pScene = MinigameSubsystem::findActivePlayScene();
        const SceneNetContextSubsystem* const pLink  = pScene != nullptr ? &pScene->getObjectManager()->getSubsystem<SceneNetContextSubsystem>() : nullptr;
        if ( pLink == nullptr || pLink->hasAuthority() )
            return true;
        if ( _replicationHandler.isActive() == false || _replicationClient.isKnown() == false )
            return false;
        const vector<MinigameNetEntry>& listEntry = _replicationClient.getEntries();
        const SceneSubLevelSubsystem&   subLevels = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        for ( size_t index = 0; index < listEntry.size(); ++index )
        {
            if ( listEntry[index]._bReleased == SW_FALSE )
                continue; // 서버도 아직 짓지 않았다
            const bool bListed = index < _listObserved.size() && _listObserved[index]._entryID == listEntry[index]._entryID;
            if ( bListed == false )
                return false;
            SubLevelState state{ SubLevelState::Loading };
            const bool    bStillLoading = _listObserved[index]._bFailed == SW_FALSE && ( subLevels.findSubLevelState( listEntry[index]._name, state ) == false || state != SubLevelState::Loaded );
            if ( bStillLoading )
                return false;
        }
        return true;
    }

    bool MinigameSubsystem::openLocalUsers( ScopedGameFeature& scope, const MinigameDef& definition )
    {
        InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        if ( definition._localPlayerCount <= 1 || pInput == nullptr )
            return true;
        if ( pInput->openLocalUsers( static_cast<uint32>( definition._localPlayerCount ) ) == false )
            return false;
        scope.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [pInput]()
        { pInput->closeLocalUsers(); } ) );
        return true;
    }

    bool MinigameSubsystem::pushInputLayers( ScopedGameFeature& scope, const MinigameDef& definition )
    {
        if ( definition._listInputContext.empty() )
            return true;
        InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.InputContextNeedsInput", "Minigame '%#' lists input contexts but the engine service InputSubsystem is not bound to the game services", definition._name.c_str() );
            return false;
        }
        const InputMap& inputMap = pInput->getInputMap();
        for ( const hashed_string& layer : definition._listInputContext )
        {
            if ( inputMap.hasLayer( layer ) == false )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.InputContextMissing", "Minigame '%#': input context '%#' is not a layer of the game input map bundle", definition._name.c_str(), layer.c_str() );
                return false;
            }
            scope.holdSubscription( pInput->pushSharedLayer( layer ) ); // 한 화면의 모든 사용자가 같은 문맥이다
        }
        return true;
    }
} // namespace sw
