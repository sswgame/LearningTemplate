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
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneContentPreload.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/IGameInstanceClientExtension.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameCatalog.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationClient.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationServer.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"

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
            /** @brief 넷 세션이 열렸으면 true 입니다(엔진 서비스가 없는 범위는 혼자 하는 게임으로 본다). */
            static bool isNetSessionActive()
            {
                const NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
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
                const NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
                return pNetSession != nullptr && pNetSession->getRole() == NetSessionRole::Server && MinigameSubsystem::findActivePlayScene() == nullptr;
            }
        };
    } // namespace

    /**
     * @class MinigameSubsystem::Activation
     * @brief 이 피어에 켜진 미니게임 하나의 범위입니다 — 켤 수 있는 정의를 읽고, 게임 기능 · 카탈로그 · 입력 문맥 · UI 를 켜고 끕니다. 플레이어의 칸(흐름)과 보는 것(`Replication`)이 같이 쓴다(한 번에 하나만 켜진다).
     */
    class MinigameSubsystem::Activation
    {
    public:
        /** @brief @p leakCount 는 끈 범위들이 남긴 것의 합을 더할 칸(흐름의 감시 값 `Minigame.LeakCount`)입니다. */
        Activation( SubsystemCollection& gameScope, const GamePack& gamePack, uint32& leakCount )
            : _gameScope{ gameScope }
            , _gamePack{ gamePack }
            , _leakCount{ leakCount }
            , _pScope{ nullptr }
            , _pOwnedDataPreload{ make_unique<SceneContentPreload>() }
            , _preloadMinigame{}
        {
        }

        /** @brief 켜진 범위가 있으면 true 입니다. */
        bool isActive() const { return _pScope != nullptr; }
        /** @brief @p name 의 정의를 찾고 참조를 봅니다. 지면 알리고 false 입니다. */
        [[nodiscard]] bool loadDefinition( string_view name, MinigameDef& outDefinition ) const;
        /** @brief 꺼진 자리에 @p definition 을 켭니다 — 게임 기능(적은 순서) → 카탈로그 맞춤 → 입력 문맥 → UI. 하나라도 지면 그때까지 건 것을 거두고(해제 검사 포함) false 입니다. */
        [[nodiscard]] bool activate( const MinigameDef& definition, ActivationRole role );
        /** @brief @p stack 의 맨 위 칸의 미니게임을 켭니다(덮였다 돌아올 때 · 진입이 져 되돌릴 때). 칸이 없거나 이미 켜졌으면 할 일이 없다. 켜지 못하면 알리고 켜진 미니게임 없이 둔다. */
        void activateTop( const MinigameStack& stack );
        /** @brief 켜진 범위를 끕니다. 없으면 할 일이 없다. */
        void deactivate();
        /** @brief 켜진 범위의 다시 읽힌 카탈로그를 새 판으로 겁니다(`ScopedGameFeature::rebindReloadedCatalogs`). */
        void rebindReloadedCatalogs();
        /** @brief 팩 매니페스트에서 미니게임 @p name 이 소유한 데이터의 미리 읽기를 시작합니다. 이미 그 미니게임의 것이면 그대로 둡니다. 마지막 미니게임의 것만 든다. */
        void preloadOwnedData( string_view name );
        /**
         * @brief 미니게임 @p name 의 전용 데이터를 다 읽었으면 true 입니다 — 아니면 읽기를 걸고 false 이며, 부른 쪽이 다음 프레임에 다시 묻는다.
         * @details 켜기(`activate`)가 플레이 중에 카탈로그 파일을 게임 스레드에서 읽지 않게 하는 문이다(언리얼 Lyra 가 Experience 의 번들을 비동기로 다 올린 뒤에 켜는 자리).
         *          결정적 실행은 늘 true 다. 읽을 큐가 없거나 미리 읽기를 껐거나 팩 목록을 읽지 못했으면 기다리지 않는다.
         */
        [[nodiscard]] bool prepareOwnedData( string_view name );
        /** @brief 걸린 미리 읽기를 한 프레임 진행합니다. */
        void updateOwnedDataPreload();
        /** @brief 미리 읽은 것을 놓습니다. */
        void releaseOwnedData();

    private:
        /** @brief 입력 맵 레이어를 모든 사용자의 스택에 넣어 켜고(`InputUsers::pushSharedLayer`) 범위가 그 구독을 들어 끌 때 뺍니다. 없는 레이어 · 입력 서비스가 없는 호스트에 적은 레이어는 오류입니다. */
        [[nodiscard]] static bool pushInputLayers( ScopedGameFeature& scope, const MinigameDef& definition );
        /** @brief 로컬 멀티 미니게임이면 입력 사용자를 열고 끌 때 닫습니다(레이어를 넣은 뒤 — 사용자마다의 맵이 그 레이어를 베낀다). 입력 서비스가 없는 호스트(전용 서버)는 할 일이 없다. */
        [[nodiscard]] static bool openLocalUsers( ScopedGameFeature& scope, const MinigameDef& definition );

    private:
        SubsystemCollection&            _gameScope;         ///< 기능이 서비스를 거는 게임 범위
        const GamePack&                 _gamePack;          ///< 미니게임 · 카탈로그 경로의 팩 설정
        uint32&                         _leakCount;         ///< 끈 범위들이 남긴 것의 합
        unique_ptr<ScopedGameFeature>   _pScope;            ///< 켜진 범위(없으면 nullptr)
        unique_ptr<SceneContentPreload> _pOwnedDataPreload; ///< 미니게임 전용 데이터의 미리 읽기
        string                          _preloadMinigame;   ///< `_pOwnedDataPreload` 가 읽는 미니게임(비었으면 없음)
    };

    /**
     * @class MinigameSubsystem::Replication
     * @brief 하위 레벨 미니게임의 넷 복제입니다 — 서버는 칸 스택의 하위 레벨을 목록으로 알리고 함께 짓게 하며, 클라이언트는 받은 목록대로 세우고 켠다(관전).
     */
    class MinigameSubsystem::Replication
    {
    public:
        /** @brief @p stack 은 서버가 알릴 칸 스택(보던 것을 다 거두면 다시 켤 자기 칸이기도 하다), @p activation 은 보는 것을 켤 범위입니다. 둘 다 이 객체보다 오래 산다. */
        Replication( const MinigameStack& stack, Activation& activation )
            : _stack{ stack }
            , _activation{ activation }
            , _server{}
            , _client{}
            , _handler{}
            , _listObserved{}
            , _role{ NetPeerRole::Server }
        {
        }

        /** @brief 활성 씬의 넷 링크에 맞춰 처리기를 세우고 돌립니다. 링크가 없으면 거둡니다. @p bLoadPending 이면(진입 · 나가기가 맵을 기다린다) 클라이언트는 목록을 맞추지 않는다. */
        void update( bool bLoadPending );
        /** @brief 처리기를 떼고 보던 것을 잊습니다. 켜진 범위 · 하위 레벨은 부르는 쪽이 거둡니다. */
        void shutdown();
        /** @brief 보던 것을 잊습니다 — 씬 끝내기가 하위 레벨을 버리는 자리(장치 밖 이동)에서 부릅니다. */
        void clearObserved() { _listObserved.clear(); }
        /** @brief 보던 것을 @p count 개만 남기고 위에서부터 거둡니다. 다 거두면 자기 칸을 다시 켭니다. */
        void leaveObserved( size_t count );
        /** @brief 서버의 하위 레벨 미니게임을 보고 있으면 true 입니다. */
        bool isObserving() const { return _listObserved.empty() == false; }
        /** @brief 이 피어의 월드에 서버가 들어간 하위 레벨이 모두 섰으면 true 입니다(`MinigameSubsystem::isServerWorldReady`). */
        [[nodiscard]] bool isServerWorldReady() const;

    private:
        /** @brief 클라이언트 — 서버가 들어간 하위 레벨 하나를 이 피어에 세운 것입니다(아래부터 위로, 맨 위만 켜져 있다). */
        struct ObservedMinigame
        {
            optional<MinigameDef> _definition;            ///< 이 피어가 켤 수 있는 하위 레벨 정의. 쓸 수 없는 항목(없는 이름 · 씬 전환 · 매치)은 비어 있어 덮인 뒤에도 켜지지 않는다
            string                _scenePath;             ///< 얹은 바탕 씬(에셋 id)
            uint32                _entryID{ 0 };          ///< 서버의 항목 번호
            uint8                 _bAnswered{ SW_FALSE }; ///< 서버에 준비를 알렸다
            uint8                 _bFailed{ SW_FALSE };   ///< 세우지 못했다 — 서버의 목록에서 빠질 때까지 다시 시도하지 않는다
        };

        /** @brief 처리기를 떼고 보던 것을 거둡니다. 두 번 불러도 됩니다. */
        void stop();
        /** @brief 복제할 세션이 없다 — 준비를 기다리던 칸의 하위 레벨을 바로 짓게 합니다. */
        void releaseHeldBuilds( Scene* pScene );
        /** @brief 서버 — 칸 스택의 하위 레벨을 목록에 맞추고, 모두 준비된 것의 짓기를 시작합니다. */
        void updateServerEntries( Scene& scene );
        /** @brief 클라이언트 — 받은 목록에 맞춰 세우고 거두며, 준비를 알립니다. */
        void updateObserved( Scene& scene );
        void enterObserved( Scene& scene, const MinigameNetEntry& entry );
        /** @brief 보는 것 가운데 맨 위를 켭니다(켤 수 없으면 켜지 않은 채 둔다 — 까닭은 남겼다). 없으면 자기 칸을 켭니다. */
        void activateObservedTop();

    private:
        const MinigameStack&      _stack;        ///< 흐름의 칸 스택
        Activation&               _activation;   ///< 켜진 범위(흐름과 같이 쓴다)
        MinigameReplicationServer _server;       ///< 서버 역할의 처리기
        MinigameReplicationClient _client;       ///< 클라이언트 역할의 처리기
        Subscription              _handler;      ///< 라우터에 단 처리기의 등록(처리기보다 뒤에 선언 — 먼저 풀린다). 세션이 닫히면 꺼진다
        vector<ObservedMinigame>  _listObserved; ///< 클라이언트 — 보고 있는 하위 레벨(아래부터 위로)
        NetPeerRole               _role;         ///< `_handler` 의 역할
    };

    MinigameSubsystem::MinigameSubsystem( SubsystemCollection& gameScope, const GamePack& packConfig, IGameStateHost& owner )
        : _restoredSceneSerial{ 0 }
        , _gameScope{ gameScope }
        , _gamePack{ packConfig }
        , _owner{ owner }
        , _stack{}
        , _pActivation{ make_unique<Activation>( gameScope, packConfig, _leakCount ) }
        , _pReplication{ make_unique<Replication>( _stack, *_pActivation ) }
        , _pReturning{ nullptr }
        , _pPreviousStack{ nullptr }
        , _pendingEnter{}
        , _pendingPlacement{}
        , _lastLoad{ 0 }
        , _pendingLeave{}
        , _onFinished{}
        , _lastResult{}
        , _sceneLoadRequested{}
        , _worldPlayChanged{}
        , _bRequestingScene{ SW_FALSE }
        , _awaitedLoad{ 0 }
    {
    }

    MinigameSubsystem::~MinigameSubsystem() = default;

    SubsystemInitResult MinigameSubsystem::initializeSubsystem()
    {
        // 누가 요청했든 게임 이동을 듣는다 — 세이브 불러오기 · 타이틀로 · 시나리오의 씬 열기가 칸 스택을 낡게 만든다(씬 흐름 `GameSceneSubsystem` 와 같은 알림).
        SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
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
        _pActivation->releaseOwnedData();
        _pendingEnter.clear();
        _pendingPlacement = nullopt;
        _pendingLeave     = nullopt;
        _pReturning.reset();
        _pPreviousStack.reset();
        _pReplication->shutdown(); // 켜진 범위는 아래에서 끈다
        deactivateScope();         // 게임 범위 기능은 게임 인스턴스가 이 뒤에 끈다(미니게임의 해제 검사는 그것이 켜진 채로 찍었다)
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
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameCatalog::loadCatalogs( packRoot );
        if ( listCatalog.has_value() == false )
            return {};
        vector<string> listOwner;
        MinigameCatalog::collectOwnersOfMap( *listCatalog, sceneID, nullptr, listOwner );
        return listOwner.size() == 1 ? listOwner.front() : string{}; // 두 미니게임이 같은 맵을 쓰면 어느 쪽 전용 데이터인지 정할 수 없다
    }

    void MinigameSubsystem::collectPortals( vector<MinigameDef>& outListPortal ) const
    {
        outListPortal.clear();
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameCatalog::loadCatalogs( _gamePack._packRoot.get() );
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotListed", "The minigames of pack '%#' cannot be listed: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
            return;
        }
        for ( const SharedAssetRef<MinigameCatalog>& pCatalog : *listCatalog )
        {
            for ( const MinigameDef& definition : pCatalog->getMinigames() )
            {
                if ( definition.hasPortal() )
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
        if ( definition._entry != SceneEntryMode::SceneSwitch || bNetSessionActive == false )
            return true;
        // 세션의 피어가 모두 같은 씬을 돌아야 한다 — 한 피어만 씬을 바꾸면 복제가 끊긴다. 세션 이동(서버 이동)은 돌아올 자리 형식에 갈래를 더할 자리다.
        SW_LOG_ERROR_ID( "MinigameSubsystem.SceneSwitchInNetSession", "Minigame '%#' (entry=\"SceneSwitch\") is refused - a net session is open and a scene switch would split the session",
                         definition._name.c_str() );
        return false;
    }

    bool MinigameSubsystem::loadDefinitionFile( const GamePack& packConfig, string_view name, MinigameDef& outDefinition )
    {
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameCatalog::loadCatalogs( packConfig._packRoot.get() );
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotListed", "Minigame '%#' cannot be looked up in pack '%#': %#", name, packConfig._packRoot.c_str(), listCatalog.error() );
            return false;
        }
        const MinigameDef* const pDefinition = MinigameCatalog::findMinigame( *listCatalog, hashed_string( name ) );
        if ( pDefinition == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotDeclared", "Minigame '%#' is not in the *.minigames.xml of pack '%#' or the packs it depends on", name, packConfig._packRoot.c_str() );
            return false;
        }
        outDefinition = *pDefinition; // 칸 스택이 정의를 값으로 든다 — 카탈로그를 다시 읽어도 켜진 미니게임은 들어올 때의 정의로 끝난다
        return true;
    }

    bool MinigameSubsystem::validateDepth( string_view name ) const
    {
        // 정책 값은 엔진 설정이다 — 없으면(0) 기본값으로 메우지 않고 진입을 거절한다.
        const uint32 depthLimit = GameInstanceSubsystem::getSubsystem<const MinigameSettings>()._stackDepthLimit;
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

    bool MinigameSubsystem::isWorldTraveling() const
    {
        const WorldSubsystem* const pWorlds = _gameScope.find<WorldSubsystem>(); // 월드 흐름을 걸지 않은 범위(테스트)는 이동이 없다
        return pWorlds != nullptr && pWorlds->isTraveling();
    }

    bool MinigameSubsystem::rejectIfWorldTraveling( string_view name ) const
    {
        if ( isWorldTraveling() == false )
            return false;
        SW_LOG_ERROR_ID( "MinigameSubsystem.Busy", "Minigame request '%#' is refused - a world travel has not finished", name );
        return true;
    }

    bool MinigameSubsystem::requestScene( const string& scenePath, const Delegate<void( Scene* pScene )>& onLoaded, uint32 sessionTravel,
                                          const Delegate<bool( Scene& scene, const FrameTimeBudget& budget )>& onActivated )
    {
        // 받아들임 알림은 요청 안에서 동기로 온다 — 그동안만 이 흐름의 요청으로 표시해 장치 밖 이동으로 보지 않게 한다.
        _bRequestingScene   = SW_TRUE;
        const bool bRequest = GameInstanceSubsystem::getSubsystem<GameSceneSubsystem>().requestSceneLoad( scenePath, onLoaded, sessionTravel, onActivated );
        _bRequestingScene   = SW_FALSE;
        return bRequest;
    }

    bool MinigameSubsystem::requestAwaitedScene( const string& scenePath, void ( MinigameSubsystem::*pHandler )( Scene* pScene ), const Delegate<void( Scene* pScene )>& onLoaded, uint32 sessionTravel,
                                                 const Delegate<bool( Scene& scene, const FrameTimeBudget& budget )>& onActivated )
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
        // 안에서 저장하면 덮인 씬도 세이브에 든다 — 스냅숏 목적은 같은 실행 안에서만 쓰므로 세이브 목적의 본문도 함께 찍는다. 지금 저장이 막혔으면(연출 · 덮인 미니게임) 찍지 않고 칸이 막는다.
        const bool     bCaptureSave = definition._bSaveAllowed && _owner.getSaveBlockList().isBlocked() == false;
        SaveBody       sceneSave;
        SuspendedScene suspended;
        if ( suspended.capture( _owner, *pScene, _gameScope.get<SaveGameSubsystem>().getPlayTime(), bCaptureSave ? &sceneSave : nullptr ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SceneNotCaptured", "Minigame '%#': the active scene could not be captured before switching scenes - nothing is entered", pName );
            return false;
        }
        // 들어가기 직전에 저장을 한 번 맡긴다 — 저장을 막는 미니게임이면 바깥 진행의 마지막 좋은 저장이 여기 남는다. 정책이 없는 게임은 자동 저장이 없다.
        // 맡기지 못했으면(쓰는 중 · 막힘 — 쌓인 진입) 마지막 저장이 그대로 남는다.
        if ( AutosaveController* const pAutosave = GameInstanceSubsystem::findSubsystem<AutosaveController>() )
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
        vector<uint8>               stackBytes;
        vector<uint8>               worldBytes;
        const WorldSubsystem* const pWorlds      = _gameScope.find<WorldSubsystem>(); // 월드 흐름을 걸지 않은 범위(테스트)는 실을 것이 없다
        const bool                  bWorldsReady = pWorlds == nullptr || pWorlds->writeSaveState( worldBytes );
        if ( writeSaveState( stackBytes ) == false || bWorldsReady == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SaveStackWriteFailed", "Minigame '%#': the minigame stack or the worlds left behind could not be written - the autosave before entering is skipped (the last save stays)", label.c_str() );
            return;
        }
        (void)autosave.saveCaptured( AutosaveTrigger::AreaChanged, label, GameStateSnapshot::wrapSaveEnvelope( _gameScope.get<SaveGameSubsystem>().getPlayTime(), stackBytes, worldBytes, *pSceneSave ) );
    }

    bool MinigameSubsystem::enter( string_view name, const optional<SubLevelPlacement>& placement )
    {
        if ( rejectIfLoadPending( name ) || rejectIfWorldTraveling( name ) )
            return false;
        // 맨 위만 본다 — 같은 미니게임 위에 같은 것을 쌓는 것은 실수다(아래 칸의 같은 이름은 다른 판으로 친다).
        const MinigameFrame* const pTop = _stack.findTop();
        if ( pTop != nullptr && pTop->_definition._name == hashed_string( name ) )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.AlreadyActive", "Minigame '%#' is already active - leave it first", name );
            return false;
        }
        MinigameDef definition;
        if ( _pActivation->loadDefinition( name, definition ) == false )
            return false;
        if ( definition.isMatch() && MinigameSubsystemInternal::isOpeningMatchServer() == false )
        {
            IMinigameMatchmaking* const pMatchmaking = GameInstanceSubsystem::findSubsystem<IMinigameMatchmaking>();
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
        return _pActivation->loadDefinition( name, definition ) && definition.isMatch();
    }

    bool MinigameSubsystem::enterMatch( string_view name, uint64 matchID )
    {
        MinigameDef definition;
        const bool  bBusy             = rejectIfLoadPending( name ) || rejectIfWorldTraveling( name );
        const bool  bDefinitionLoaded = bBusy == false && _pActivation->loadDefinition( name, definition );
        if ( bDefinitionLoaded == false || validateDepth( name ) == false )
            return false;
        const bool bMatchFree = matchID != 0 && _stack.findMatchID() == 0;
        if ( definition.isMatch() == false || bMatchFree == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.MatchRefused", "Match %# for minigame '%#' is refused - %#", matchID, name,
                             _stack.findMatchID() != 0 ? "another match is still running" : "it is not a match minigame or carries no match id" );
            return false;
        }
        _pReplication->leaveObserved( 0 ); // 매치 세션은 허브 세션의 월드가 아니다 — 보던 하위 레벨을 거두고 들어간다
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
        const bool                            bReplicated = definition._entry == SceneEntryMode::SubLevel && pLink != nullptr && pLink->isBound();
        if ( bReplicated && GameInstanceSubsystem::getSubsystem<const MinigameSettings>()._subLevelReady <= Duration::zero() )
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
        if ( definition._entry == SceneEntryMode::SubLevel && bNoAnchor )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.SubLevelNeedsAnchor", "Minigame '%#' (entry=\"SubLevel\") is added at the transform of the object that enters it - %#", name,
                             pScene == nullptr ? "there is no active scene" : "no anchor object was given (MinigameTriggerComponent, or minigame.enter <name> <object>)" );
            return false;
        }
        // 진입은 원자적이다 — 검사가 끝난 뒤 덮을 미니게임의 범위만 끄고(같은 서비스를 둘이 걸 수 없다), 새 것이 지면 다시 켠다.
        // 맵의 컴포넌트가 씬 적용(`beginPlay`) 때 기능 서비스 · 카탈로그를 찾으므로 켜기는 맵 요청 앞이다.
        deactivateScope();
        MinigameReturnPoint returnPoint{ MinigameEntranceReturn{} };
        if ( definition._entry == SceneEntryMode::SubLevel )
        {
            returnPoint = MinigameSubLevelReturn{ pScene->getSourcePath(), definition._name };
        }
        else if ( tryMakeSceneReturn( definition, returnPoint ) == false )
        {
            _pActivation->activateTop( _stack );
            return false;
        }
        if ( _pActivation->activate( definition, ActivationRole::Player ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' could not be activated (see the messages above) - the covered minigame is active again", name );
            _pActivation->activateTop( _stack ); // 만든 돌아올 자리(저장 막기 포함)는 여기서 버려진다
            return false;
        }
        const string mapPath = definition._map.get();
        const bool   bSub    = definition._entry == SceneEntryMode::SubLevel;
        _stack.push( MinigameFrame{ std::move( definition ), std::move( returnPoint ) }, _owner.getSaveBlockList() );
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
        if ( _pActivation->loadDefinition( name, definition ) == false || validateEntry( definition, MinigameSubsystemInternal::isNetSessionActive() ) == false )
            return false;
        // 교체는 씬 전환 미니게임끼리다 — 하위 레벨은 얹은 씬이 돌아올 자리라 바꾸면 바탕이 어긋난다(나간 뒤 들어간다).
        if ( definition._entry != SceneEntryMode::SceneSwitch || std::holds_alternative<MinigameSubLevelReturn>( pTop->_returnPoint ) )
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
        if ( _pActivation->activate( definition, ActivationRole::Player ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' could not be activated (see the messages above) - the previous minigame is active again", name );
            _pActivation->activateTop( _stack );
            return false;
        }
        MinigameDef previous = std::move( pTop->_definition ); // 돌아올 자리는 그대로 둔다
        pTop->_definition    = std::move( definition );
        pTop->updateSaveBlock( _owner.getSaveBlockList() );
        const string mapPath = pTop->_definition._map.get();
        if ( requestAwaitedScene( mapPath, &MinigameSubsystem::onMapLoaded ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.MapRequestRefused", "Minigame '%#': the map '%#' could not be requested", name, mapPath.c_str() );
            deactivateScope();
            pTop->_definition = std::move( previous );
            pTop->updateSaveBlock( _owner.getSaveBlockList() );
            _pActivation->activateTop( _stack );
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
            _pActivation->activateTop( _stack );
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
            _pActivation->activateTop( _stack );
            return false;
        }
        // 덮였던 미니게임은 씬 복원 전에 켠다 — 돌아간 씬의 컴포넌트가 씬 적용(`beginPlay`) 때 그 서비스를 찾는다. 결과는 복원 뒤에 넘긴다.
        _pActivation->activateTop( _stack );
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
            if constexpr ( std::is_same_v<T, SuspendedScene> )
            {
                return returnPoint._scenePath;
            }
            else if constexpr ( std::is_same_v<T, MinigameEntranceReturn> )
            {
                return GameInstanceSubsystem::getSubsystem<GameSceneSubsystem>().getEntranceScene();
            }
            else
            {
                static_assert( std::is_same_v<T, MinigameSubLevelReturn>, "every return point type has a way back" );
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
                                                   const Delegate<bool( Scene& scene, const FrameTimeBudget& budget )>& onActivated )
    {
        SW_ASSERT( listFrame.empty() == false );
        if ( rejectIfLoadPending( "load" ) )
            return false;
        const uint32 depthLimit = GameInstanceSubsystem::getSubsystem<const MinigameSettings>()._stackDepthLimit;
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
            if ( _pActivation->loadDefinition( frame._minigame.view(), definition ) == false || validateEntry( definition, MinigameSubsystemInternal::isNetSessionActive() ) == false )
                return false;
            // 세이브 뒤에 들어가는 방식이 바뀐 정의다 — 돌아올 자리와 어긋난 칸으로 되살리지 않는다.
            const bool bSubLevelFrame = std::holds_alternative<MinigameSubLevelReturn>( frame._returnPoint );
            if ( bSubLevelFrame != ( definition._entry == SceneEntryMode::SubLevel ) )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.SavedEntryChanged", "Minigame '%#' is entered in another way than when the save was made - it is not loaded", definition._name.c_str() );
                return false;
            }
            saved.push( MinigameFrame{ std::move( definition ), std::move( frame._returnPoint ) }, _owner.getSaveBlockList() );
        }
        // 들어가기와 같은 순서다 — 지금 것을 끄고 세이브의 맨 위를 켠 뒤 맵을 요청한다(맵의 컴포넌트가 씬 적용 때 서비스를 찾는다). 지면 지금 칸을 다시 켠다.
        deactivateScope();
        if ( _pActivation->activate( saved.findTop()->_definition, ActivationRole::Player ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' could not be activated (see the messages above) - the save is not loaded", saved.findTop()->_definition._name.c_str() );
            _pActivation->activateTop( _stack );
            return false;
        }
        _pPreviousStack = make_unique<MinigameStack>( std::move( _stack ) );
        _stack          = std::move( saved );
        if ( requestAwaitedScene( scenePath, &MinigameSubsystem::onSavedMapLoaded, onLoaded, sessionTravel, onActivated ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.MapRequestRefused", "Minigame '%#': the saved scene '%#' could not be requested", _stack.findTop()->_definition._name.c_str(), scenePath.c_str() );
            deactivateScope();
            _stack = std::move( *_pPreviousStack );
            _pPreviousStack.reset();
            _pActivation->activateTop( _stack );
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
        _pActivation->activateTop( _stack );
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
            const GameModeComponent* const pGameMode = TypeCastUtil::castTo<GameModeComponent>( pComponent );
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

    bool MinigameSubsystem::isServerWorldReady() const
    {
        return _pReplication->isServerWorldReady();
    }

    bool MinigameSubsystem::isObserving() const
    {
        return _pReplication->isObserving();
    }

    void MinigameSubsystem::requestEnter( string_view name, const optional<SubLevelPlacement>& placement )
    {
        if ( _pendingEnter == name )
            return; // 데이터를 읽는 동안 다시 닿았다 — 앞의 진입을 그대로 기다린다
        if ( _pendingEnter.empty() == false )
        {
            SW_LOG_WARNING_ID( "MinigameSubsystem.EnterAlreadyRequested", "Minigame '%#' is dropped - '%#' was requested first and is not entered yet", name, _pendingEnter.c_str() );
            return;
        }
        _pendingEnter     = string( name );
        _pendingPlacement = placement;
    }

    bool MinigameSubsystem::preload( string_view name )
    {
        SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        MinigameDef           definition;
        if ( pSceneManager == nullptr || _pActivation->loadDefinition( name, definition ) == false )
            return false;
        const ScenePreloadResult preloadResult = pSceneManager->preloadScene( definition._map.get() );
        SW_LOG_INFO_ID( "MinigameSubsystem.Preload", "Minigame '%#': %#", definition._name.c_str(), EnumNameCache::getEnumText( preloadResult ) );
        _pActivation->preloadOwnedData( definition._name.view() );
        return true;
    }

    void MinigameSubsystem::Activation::preloadOwnedData( string_view name )
    {
        if ( _preloadMinigame == name )
            return;
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( _gamePack._packRoot.get() );
        if ( packs.has_value() == false )
            return; // 정의를 이 목록에서 찾았다 — 못 읽은 까닭은 그쪽이 알린다
        vector<string> listPath;
        for ( const ContentPackList::Entry& pack : ( *packs )->getPacks() )
        {
            for ( const ContentPackEntry& entry : pack._manifest.getEntries() )
            {
                if ( entry._owner != name )
                    continue;
                expected<string> assetID = ContentPackManifest::makeEntryID( pack._packRoot, entry, entry._guid.and_then( AssetIndex::resolve ) );
                if ( assetID.has_value() ) // 풀지 못한 줄은 카탈로그를 거는 쪽이 오류로 알린다
                    listPath.push_back( std::move( *assetID ) );
            }
        }
        _pOwnedDataPreload->release();
        _preloadMinigame = name;
        (void)_pOwnedDataPreload->update( {}, listPath ); // 첫 부름이 목록을 정한다
    }

    bool MinigameSubsystem::Activation::prepareOwnedData( string_view name )
    {
        if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            return true;
        const bool bOtherLoading = _preloadMinigame.empty() == false && _preloadMinigame != name && _pOwnedDataPreload->isReady() == false;
        if ( bOtherLoading )
            return false; // 관전과 맡긴 진입이 매 프레임 자리를 바꾸면 둘 다 끝나지 않는다 — 앞의 것을 다 읽고 바꾼다
        preloadOwnedData( name );
        return _preloadMinigame != name || _pOwnedDataPreload->isReady();
    }

    bool MinigameSubsystem::prepareMatch( string_view name )
    {
        const bool bPrepared = _pActivation->prepareOwnedData( name ); // 이동을 기다리는 동안에도 읽어 둔다
        return bPrepared && isWorldTraveling() == false;
    }

    void MinigameSubsystem::Activation::updateOwnedDataPreload()
    {
        if ( _preloadMinigame.empty() == false )
            (void)_pOwnedDataPreload->update( {}, {} ); // 다 읽었는지는 `prepareOwnedData` 가 묻는다
    }

    void MinigameSubsystem::Activation::releaseOwnedData()
    {
        _pOwnedDataPreload->release();
        _preloadMinigame.clear();
    }

    void MinigameSubsystem::update()
    {
        _pActivation->updateOwnedDataPreload(); // 읽기가 끝난 프레임에 아래의 관전 · 맡긴 진입이 들어간다
        // 되살린 씬의 결과를 먼저 알린다 — 앞 프레임에 되살린 오브젝트가 상태를 받고 시작한 뒤라 보상이 복원 값에 덮이지 않는다.
        deliverPendingResults();
        discardTopIfSubLevelFailed(); // 하위 레벨 맵은 비동기로 읽는다 — 읽지 못했으면 진입을 되돌린다
        _pReplication->update( isEntering() || isLeaving() );
        // 다시 읽힌 카탈로그를 먼저 건다 — 이 프레임의 진입 · 컴포넌트가 새 판을 찾는다.
        _pActivation->rebindReloadedCatalogs();
        // 나가기가 먼저다 — 같은 프레임에 끝난 미니게임의 트리거가 다음 진입을 맡겨도 끝낸 칸 위에 쌓지 않는다(나가기가 맵을 기다리면 진입은 `rejectIfLoadPending` 이 거절한다).
        // 다른 진입 · 나가기가 맵을 기다리는 동안은 미룬다 — 거절되면 끝난 판의 결과가 사라지고 그 판은 다시 끝내지 않는다.
        const bool bIdle = isEntering() == false && isLeaving() == false;
        if ( _pendingLeave.has_value() && bIdle )
        {
            MinigameResult pending = std::move( *_pendingLeave );
            _pendingLeave          = nullopt;
            (void)leave( pending._resultName, std::move( pending._listValue ) ); // 실패는 leave 가 알렸다
        }
        if ( _pendingEnter.empty() || _pActivation->prepareOwnedData( _pendingEnter ) == false )
            return; // 없거나, 켤 카탈로그를 읽는 중이다
        if ( isWorldTraveling() )
            return; // 도착한 씬에 데려온 진행을 얹은 뒤에 덮는다 — 이동이 떠나는 씬의 진입은 `onSceneLoadRequested` 가 버린다
        const string                      name      = std::move( _pendingEnter );
        const optional<SubLevelPlacement> placement = _pendingPlacement;
        _pendingEnter.clear();
        _pendingPlacement = nullopt;
        (void)enter( name, placement ); // 실패는 enter 가 알렸다
    }

    const MinigameDef* MinigameSubsystem::findActiveDefinition() const
    {
        const MinigameFrame* const pTop = _stack.findTop();
        return ( _pActivation->isActive() && pTop != nullptr && isObserving() == false ) ? &pTop->_definition : nullptr;
    }

    void MinigameSubsystem::deactivateScope()
    {
        _awaitedLoad = 0; // 기다리던 맵의 완료 알림이 와도 할 일이 없다
        _pActivation->deactivate();
    }

    void MinigameSubsystem::discardTop()
    {
        deactivateScope();
        MinigameFrame dropped;
        (void)_stack.pop( dropped ); // 부르는 쪽이 칸이 있는 것을 안다 — 그 돌아올 자리(저장 막기)도 버린다
        _pActivation->activateTop( _stack );
    }

    void MinigameSubsystem::discardTopIfSubLevelFailed()
    {
        const MinigameFrame* const          pTop      = _stack.findTop();
        const MinigameSubLevelReturn* const pSubLevel = pTop != nullptr ? std::get_if<MinigameSubLevelReturn>( &pTop->_returnPoint ) : nullptr;
        Scene* const                        pScene    = pSubLevel != nullptr ? MinigameSubsystem::findActivePlayScene() : nullptr;
        if ( pScene == nullptr || pScene->getSourcePath() != pSubLevel->_scenePath )
            return;
        SubLevelState state{ SubLevelState::Loading };
        const bool    bFailed = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>().tryGetSubLevelState( pSubLevel->_subLevelName.view(), state ) && state == SubLevelState::Failed;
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
        if ( subLevels.tryGetSubLevelState( returnPoint._subLevelName.view(), state ) && state != SubLevelState::Removing )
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
        const SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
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

    void MinigameSubsystem::onSceneLoadRequested( const string& scenePath, SceneLoadType type, const TaskFuture<SceneHandle>& /*future*/ )
    {
        if ( type != SceneLoadType::Travel || _bRequestingScene == SW_TRUE )
            return;            // 도구가 연 씬이거나 이 흐름의 요청이다
        _pendingEnter.clear(); // 읽기를 기다리던 진입은 떠나는 씬의 트리거 · 자리다
        _pendingPlacement      = nullopt;
        const bool bInMinigame = _stack.isEmpty() == false || isLeaving() || isObserving();
        if ( bInMinigame )
            clearForOutsideTravel( scenePath );
        if ( GameInstanceSubsystem::getSubsystem<GameSceneSubsystem>().isTitleScene( scenePath ) )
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
        const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameCatalog::loadCatalogs( _gamePack._packRoot.get() );
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotListed", "The minigames of pack '%#' cannot be listed: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
            return;
        }
        vector<string> listOwner;
        // 매치는 배정으로만 들어간다 — 혼자 하는 미니게임과 맵을 나눠도 이 씬은 하나로 정해진다
        MinigameCatalog::collectOwnersOfMap( *listCatalog, sceneID, []( const MinigameDef& definition )
        { return definition._entry == SceneEntryMode::SceneSwitch && definition.isMatch() == false; }, listOwner );
        if ( listOwner.size() > 1 )
        {
            SW_LOG_WARNING_ID( "MinigameSubsystem.SceneOfSeveralMinigames", "Scene '%#' is the map of minigames '%#' and '%#' - the world plays it without a minigame", sceneID.c_str(),
                               listOwner[0].c_str(), listOwner[1].c_str() );
            return;
        }
        const string found = listOwner.empty() ? string{} : listOwner.front();
        MinigameDef  definition;
        const bool   bDefinitionLoaded = found.empty() == false && _pActivation->loadDefinition( found, definition );
        const bool   bCanEnter         = bDefinitionLoaded && validateEntry( definition, MinigameSubsystemInternal::isNetSessionActive() ) && validateDepth( found );
        if ( bCanEnter == false )
            return; // 미니게임의 맵이 아니거나 까닭을 남겼다
        if ( _pActivation->activate( definition, ActivationRole::Player ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.NotActivated", "Minigame '%#' of the active scene could not be activated (see the messages above)", found.c_str() );
            return;
        }
        _stack.push( MinigameFrame{ std::move( definition ), MinigameReturnPoint{ MinigameEntranceReturn{} } }, _owner.getSaveBlockList() );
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
        _pReturning.reset();            // 저장 막기도 풀린다 — 새 씬(세이브 · 타이틀)이 바깥 진행이다
        _pPreviousStack.reset();        // 세이브의 맵을 기다리던 부른 쪽은 밀려난 로드의 끝(nullptr)을 받는다
        _pendingLeave = nullopt;        // 맡긴 나가기의 칸은 방금 버렸다
        _pReplication->clearObserved(); // 하위 레벨은 씬 끝내기가 버린다 — 새 월드의 목록은 서버가 처음부터 보낸다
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

    const SuspendedScene* MinigameSubsystem::findReturningScene() const
    {
        return _pReturning != nullptr ? std::get_if<SuspendedScene>( &_pReturning->_frame._returnPoint ) : nullptr;
    }

    bool MinigameSubsystem::restoreReturnScene( Scene& scene, const FrameTimeBudget& budget )
    {
        // 하던 복원을 먼저 잇는다 — 나누는 사이 나가기가 물렸어도(장치 밖 이동) 반쯤 선 씬으로 두지 않고 끝까지 세운다.
        StateRestoreProgress progress = _owner.advanceRestore( budget );
        if ( progress == StateRestoreProgress::None )
        {
            const SuspendedScene* const pSuspended = findReturningScene();
            if ( pSuspended == nullptr )
                return true; // 물린 나가기(장치 밖 이동이 같은 씬을 열었다)이거나 입구 씬이다 — 연 그대로 시작한다
            // 세이브 불러오기와 같은 길이다 — 찍은 씬이 활성이 된 자리에서 같은 목적의 봉투를 읽는다(`SaveGameSubsystem::restoreLoadedScene`).
            pSuspended->beginRestore( _owner );
            progress = _owner.advanceRestore( budget );
        }
        if ( progress == StateRestoreProgress::InProgress )
            return false;
        const SuspendedScene* const pSuspended = findReturningScene();
        if ( pSuspended == nullptr )
            return true;
        _pReturning->_bRestored = progress == StateRestoreProgress::Restored;
        if ( _pReturning->_bRestored )
            pSuspended->applyServerWorld( scene );
        return true;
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
        if ( const SuspendedScene* const pSuspended = std::get_if<SuspendedScene>( &pReturn->_frame._returnPoint ) )
        {
            if ( pReturn->_bRestored == false )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.SceneNotRestored", "The captured scene could not be restored (see the messages above) - it stays as it opened" );
                deliverResult( pReturn->_result );
                return;
            }
            ++_restoreCount;
            _restoredSceneSerial = pScene->getHandleSerial();
            SW_LOG_INFO_ID( "MinigameSubsystem.Restored", "Returned to '%#' - the captured scene is restored", pSuspended->_scenePath.c_str() );
            // 복원은 오브젝트를 되살리고 상태 적용 · 시작은 그 뒤 단계다 — 지금 알리면 보상이 복원 값에 덮인다(언리얼 레벨 전환 뒤 BeginPlay 이후의 결과 전달과 같은 자리).
            _stack.pushResult( pReturn->_scenePath, std::move( pReturn->_result ) );
            return;
        }
        // 복원이 파생 인스턴스 상태까지 되감았다 — 미니게임에서 번 것은 그 위에 얹는다.
        deliverResult( pReturn->_result );
    }

    bool MinigameSubsystem::Activation::loadDefinition( string_view name, MinigameDef& outDefinition ) const
    {
        return loadDefinitionFile( _gamePack, name, outDefinition ) && outDefinition.validateInGame();
    }

    bool MinigameSubsystem::Activation::activate( const MinigameDef& definition, ActivationRole role )
    {
        InputSubsystem* const         pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>(); // 입력 서비스가 없는 호스트(전용 서버)는 입력 레이어를 걸지 않는다
        unique_ptr<ScopedGameFeature> scope  = make_unique<ScopedGameFeature>( _gameScope, GameInstanceSubsystem::getSubsystem<GlobalVariableManager>(), _gamePack, pInput != nullptr ? &pInput->getInputMap() : nullptr,
                                                                               definition._name, ScopedGameFeature::CatalogRule::OwnedData );
        if ( scope->activateFeatures( definition._listFeature ) == false )
            return false;
        // 보기만 하는 피어의 플레이어는 들지 않았다 — 조작과 화면은 그대로다.
        const bool bPlayer      = role == ActivationRole::Player;
        const bool bPlayerReady = bPlayer == false || ( pushInputLayers( *scope, definition ) && openLocalUsers( *scope, definition ) );
        if ( bPlayerReady == false )
            return false;
        // UI 는 클라이언트 전용 부분이 연다 — 전용 서버(창구가 없다)는 화면이 없다.
        IGameInstanceClientExtension* const pClientExtension = bPlayer ? IGameInstanceClientExtension::find() : nullptr;
        if ( pClientExtension != nullptr && pClientExtension->openMinigameUI( *scope, definition ) == false )
            return false;
        scope->finishActivation();
        SW_LOG_INFO_ID( "MinigameSubsystem.Activated", "Minigame '%#' is active (%# features)", definition._name.c_str(), static_cast<uint32>( definition._listFeature.size() ) );
        _pScope = std::move( scope );
        return true;
    }

    void MinigameSubsystem::Activation::activateTop( const MinigameStack& stack )
    {
        const MinigameFrame* const pTop = stack.findTop();
        if ( pTop == nullptr || isActive() )
            return;
        // 같은 정의는 덮이기 전까지 켜져 있었다 — 다시 켜지 않으면(그 사이 기능 모듈이 내려갔다) 칸은 남기고 켜진 미니게임 없이 둔다(나가기는 그대로 된다).
        if ( activate( pTop->_definition, ActivationRole::Player ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.CoveredNotActivated", "Minigame '%#' could not be activated again (see the messages above) - it stays stacked without its features",
                             pTop->_definition._name.c_str() );
        }
    }

    void MinigameSubsystem::Activation::deactivate()
    {
        if ( isActive() == false )
            return;
        const uint32 leakCount = _pScope->deactivate(); // 범위가 건 역순으로 거두고 남은 것을 알린다
        _leakCount += leakCount;
        SW_LOG_INFO_ID( "MinigameSubsystem.Deactivated", "Minigame '%#' is deactivated (%# left behind)", _pScope->getName().c_str(), leakCount );
        _pScope.reset();
    }

    void MinigameSubsystem::Activation::rebindReloadedCatalogs()
    {
        if ( isActive() )
            _pScope->rebindReloadedCatalogs();
    }

    bool MinigameSubsystem::Activation::openLocalUsers( ScopedGameFeature& scope, const MinigameDef& definition )
    {
        InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        if ( definition._localPlayerCount <= 1 || pInput == nullptr )
            return true;
        if ( pInput->getUsers().open( static_cast<uint32>( definition._localPlayerCount ) ) == false )
            return false;
        scope.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [pInput]()
        { pInput->getUsers().close(); } ) );
        return true;
    }

    bool MinigameSubsystem::Activation::pushInputLayers( ScopedGameFeature& scope, const MinigameDef& definition )
    {
        if ( definition._listInputContext.empty() )
            return true;
        InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigameSubsystem.InputContextNeedsInput", "Minigame '%#' lists input contexts but the engine service InputSubsystem is not bound to the game services", definition._name.c_str() );
            return false;
        }
        const InputMap& inputMap = pInput->getInputMap();
        for ( const hashed_string& layer : definition._listInputContext )
        {
            if ( inputMap.getDef().hasLayer( layer ) == false )
            {
                SW_LOG_ERROR_ID( "MinigameSubsystem.InputContextMissing", "Minigame '%#': input context '%#' is not a layer of the game input map bundle", definition._name.c_str(), layer.c_str() );
                return false;
            }
            scope.holdSubscription( pInput->getUsers().pushSharedLayer( layer ) ); // 한 화면의 모든 사용자가 같은 문맥이다
        }
        return true;
    }

    void MinigameSubsystem::Replication::update( bool bLoadPending )
    {
        Scene* const                          pScene = MinigameSubsystem::findActivePlayScene();
        const SceneNetContextSubsystem* const pLink  = pScene != nullptr ? &pScene->getObjectManager()->getSubsystem<SceneNetContextSubsystem>() : nullptr;
        if ( pLink == nullptr || pLink->isBound() == false )
        {
            stop();
            releaseHeldBuilds( pScene );
            return;
        }
        if ( _handler.isActive() == false )
        {
            stop(); // 앞 세션의 것(닫힌 세션이 등록을 풀었다)
            const SceneNetContext& value = pLink->get();
            _role                        = value._role;
            if ( _role == NetPeerRole::Server )
            {
                _server.initialize( value._pPeers );
                _handler = value._pRouter->registerHandler( &_server );
            }
            else
            {
                _client.initialize( value._pPeers );
                _handler = value._pRouter->registerHandler( &_client );
            }
            if ( _handler.isActive() == false )
            {
                releaseHeldBuilds( pScene );
                return; // 까닭은 라우터가 남겼다
            }
        }
        if ( _role == NetPeerRole::Server )
            updateServerEntries( *pScene );
        else if ( bLoadPending == false )
            updateObserved( *pScene );
    }

    void MinigameSubsystem::Replication::shutdown()
    {
        _handler.reset();
        _listObserved.clear();
    }

    void MinigameSubsystem::Replication::stop()
    {
        _handler.reset();
        leaveObserved( 0 );
    }

    void MinigameSubsystem::Replication::releaseHeldBuilds( Scene* pScene )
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

    void MinigameSubsystem::Replication::updateServerEntries( Scene& scene )
    {
        SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        vector<string>          listName;
        for ( const MinigameFrame& frame : _stack.getFrames() )
        {
            const MinigameSubLevelReturn* const pSubLevel = std::get_if<MinigameSubLevelReturn>( &frame._returnPoint );
            if ( pSubLevel != nullptr && pSubLevel->_scenePath == scene.getSourcePath() )
                listName.push_back( string( pSubLevel->_subLevelName.view() ) );
        }
        for ( size_t index = _server.getEntries().size(); index > 0; --index )
        {
            const string name = _server.getEntries()[index - 1]._name;
            if ( VectorUtil::contains( listName, name ) == false )
                _server.removeEntry( name );
        }
        const MonotonicNanoseconds now           = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now();
        const MonotonicNanoseconds readyDeadline = now + GameInstanceSubsystem::getSubsystem<const MinigameSettings>()._subLevelReady;
        for ( const string& name : listName )
        {
            const MinigameNetEntry* const     pEntry    = VectorUtil::findBy<&MinigameNetEntry::_name>( _server.getEntries(), name );
            const optional<SubLevelPlacement> placement = subLevels.findPlacement( name );
            const bool                        bHeld     = subLevels.isBuildHeld( name );
            SubLevelState                     state{ SubLevelState::Loading };
            if ( placement.has_value() == false || subLevels.tryGetSubLevelState( name, state ) == false )
                continue; // 짓지 못해 곧 되돌린다(`discardTopIfSubLevelFailed`)
            if ( pEntry == nullptr && _server.addEntry( name, *placement, bHeld == false, readyDeadline ) == false )
            {
                subLevels.releaseBuild( name ); // 까닭은 남겼다 — 서버의 판은 그대로 세운다
                continue;
            }
            const bool bHeldAndLoaded = bHeld && state != SubLevelState::Loading;
            if ( bHeldAndLoaded == false || _server.isReady( name, now ) == false )
                continue;
            subLevels.releaseBuild( name );
            _server.releaseEntry( name );
        }
        _server.update();
    }

    void MinigameSubsystem::Replication::updateObserved( Scene& scene )
    {
        if ( _client.isKnown() == false )
        {
            leaveObserved( 0 );
            return;
        }
        // 서버는 위에서부터 나온다 — 같은 앞부분은 그대로 두고 달라진 것부터 거두고 다시 세운다.
        const vector<MinigameNetEntry>& listEntry   = _client.getEntries();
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
            if ( subLevels.tryGetSubLevelState( listEntry[index]._name, state ) )
                break; // 같은 이름의 앞 것을 내리는 중이다 — 다음 갱신에 세운다
            if ( _activation.prepareOwnedData( listEntry[index]._name ) == false )
                break; // 켤 카탈로그를 읽는 중이다 — 서버는 준비 한도까지 기다린다
            enterObserved( scene, listEntry[index] );
        }
        for ( size_t index = 0; index < _listObserved.size(); ++index )
        {
            ObservedMinigame& observed = _listObserved[index];
            SubLevelState     state{ SubLevelState::Failed };
            if ( observed._bFailed == SW_FALSE )
            {
                const bool bFound = subLevels.tryGetSubLevelState( listEntry[index]._name, state );
                observed._bFailed = bFound == false || state == SubLevelState::Failed ? SW_TRUE : SW_FALSE;
                if ( bFound && state == SubLevelState::Failed )
                    (void)subLevels.removeSubLevel( listEntry[index]._name ); // 방금 찾은 이름이다
            }
            const bool bAnswerDue = observed._bFailed == SW_TRUE || state != SubLevelState::Loading;
            if ( observed._bAnswered == SW_FALSE && bAnswerDue )
            {
                observed._bAnswered = SW_TRUE;
                _client.sendReady( observed._entryID, observed._bFailed == SW_FALSE );
            }
            if ( listEntry[index]._bReleased == SW_TRUE )
                subLevels.releaseBuild( listEntry[index]._name );
        }
    }

    void MinigameSubsystem::Replication::enterObserved( Scene& scene, const MinigameNetEntry& entry )
    {
        ObservedMinigame observed;
        observed._entryID   = entry._entryID;
        observed._scenePath = scene.getSourcePath();
        observed._bFailed   = SW_TRUE;
        // 맵은 이 피어의 정의에서 온다 — 선에는 이름뿐이다.
        MinigameDef definition;
        const bool  bUsable = _activation.loadDefinition( entry._name, definition ) && definition._entry == SceneEntryMode::SubLevel && definition.isMatch() == false;
        // 서버에서는 이것이 맨 위다. 아래 것은 쓸 수 없는 항목에도 덮이고(같은 서비스를 둘이 걸 수 없다) 이것이 내려갈 때 다시 켜진다(`leaveObserved`).
        _activation.deactivate();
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
        if ( _activation.isActive() && subLevels.addSubLevel( scene, entry._name, mapPath, entry._placement, SubLevelBuildStart::OnRelease ) )
            _listObserved.back()._bFailed = SW_FALSE;
        else
            SW_LOG_ERROR_ID( "MinigameSubsystem.ObservedNotAdded", "The server entered minigame '%#' but it could not be added here (see the messages above)", entry._name );
    }

    void MinigameSubsystem::Replication::leaveObserved( size_t count )
    {
        if ( _listObserved.size() <= count )
            return;
        _activation.deactivate();
        while ( _listObserved.size() > count )
        {
            const ObservedMinigame& observed = _listObserved.back();
            if ( observed._bFailed == SW_FALSE )
                removeSubLevel( MinigameSubLevelReturn{ observed._scenePath, observed._definition->_name } ); // 세운 항목만 정의를 가진다
            _listObserved.pop_back();
        }
        activateObservedTop();
    }

    void MinigameSubsystem::Replication::activateObservedTop()
    {
        if ( _listObserved.empty() )
        {
            _activation.activateTop( _stack );
            return;
        }
        const optional<MinigameDef>& definition = _listObserved.back()._definition;
        if ( definition.has_value() )
            (void)_activation.activate( *definition, ActivationRole::Observer ); // 켜지 못한 까닭은 남겼다 — 세우는 쪽이 `isActive` 로 본다
    }

    bool MinigameSubsystem::Replication::isServerWorldReady() const
    {
        const Scene* const                    pScene = MinigameSubsystem::findActivePlayScene();
        const SceneNetContextSubsystem* const pLink  = pScene != nullptr ? &pScene->getObjectManager()->getSubsystem<SceneNetContextSubsystem>() : nullptr;
        if ( pLink == nullptr || pLink->hasAuthority() )
            return true;
        if ( _handler.isActive() == false || _client.isKnown() == false )
            return false;
        const vector<MinigameNetEntry>& listEntry = _client.getEntries();
        const SceneSubLevelSubsystem&   subLevels = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        for ( size_t index = 0; index < listEntry.size(); ++index )
        {
            if ( listEntry[index]._bReleased == SW_FALSE )
                continue; // 서버도 아직 짓지 않았다
            const bool bListed = index < _listObserved.size() && _listObserved[index]._entryID == listEntry[index]._entryID;
            if ( bListed == false )
                return false;
            SubLevelState state{ SubLevelState::Loading };
            const bool    bStillLoading = _listObserved[index]._bFailed == SW_FALSE && ( subLevels.tryGetSubLevelState( listEntry[index]._name, state ) == false || state != SubLevelState::Loaded );
            if ( bStillLoading )
                return false;
        }
        return true;
    }
} // namespace sw
