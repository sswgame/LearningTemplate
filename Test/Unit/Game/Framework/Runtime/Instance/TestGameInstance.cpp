// GameInstanceTest — 게임 인스턴스 수명 계약: 프로세스당 하나, 실패한 기동의 한 길 되감기(게임 범위 · 보안 제공자 · 파생 훅), 두 번 불러도 되는 종료,
// 게임 범위 서비스 충돌의 초기화 실패 전파. 세이브 슬롯은 메모리 로컬 저장소라 사용자 데이터 폴더를 쓰지 않는다(nogpu, 디스크 없음).
#include "pch.h"

#define SW_TEST_INTERNAL // 세션을 직접 세우느라 엔진 서비스(`AssetComposition`)를 찾는다
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Base/Flow/IContentConfiguration.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Subsystem/TickableGameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Registry/ScopedChainHead.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Instance/GameInstanceTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestGameInstance )

namespace
{
    /** @brief 게임 범위에 거는 시험 서비스입니다(같은 타입을 두 번 걸어 충돌을 만든다). */
    struct LifecycleTestService
    {
        int32 _value;
    };

    /** @brief 파생 훅이 무엇을 하는지입니다. */
    enum class LifecycleTestStep : uint8
    {
        Succeed,       ///< `onInitialize` 가 통과한다
        FailDerived,   ///< `onInitialize` 가 false 다(파생 초기화 실패)
        RegisterTwice, ///< `onInitialize` 가 같은 타입을 두 번 건다(게임 범위 서비스 충돌)
        FailSettings,  ///< gamesettings 를 못 읽는다(아무것도 걸기 전 실패)
    };

    /** @brief 수명 훅을 세는 시험용 게임 인스턴스입니다. 팩 파일 대신 글로 gamesettings 를 읽고, 세이브 슬롯은 메모리 저장소다. */
    class LifecycleTestGame final : public sw::GameInstance
    {
    public:
        LifecycleTestGame( sw::MemoryLocalStoreBackend& database, LifecycleTestStep step )
            : GameInstance( sw::make_unique<sw::LocalStoreSubsystem>( sw::make_unique<sw::test::ImmediateLocalStore>( &database, sw::LocalSealContext{} ) ) )
            , _service{ 7 }
            , _otherService{ 8 }
            , _initializeCount{ 0 }
            , _shutdownCount{ 0 }
            , _step{ step }
        {
        }

        uint32 getInitializeCount() const { return _initializeCount; }
        /** @brief 준비 훅이 불린 차례(1 부터, 0 은 안 불림)와 그때 선언한 데이터(gamesettings 의 서비스)가 이미 걸려 있었는지입니다. */
        uint32                         getPrepareOrder() const { return _prepareOrder; }
        uint32                         getInitializeOrder() const { return _initializeOrder; }
        bool                           wasContentConfigVisibleAtInitialize() const { return _pContentAtInitialize == &_contentConfig; }
        uint32                         getShutdownCount() const { return _shutdownCount; }
        uint32                         getFirstSceneCount() const { return _firstSceneCount; }
        const sw::SubsystemCollection& getOwnScope() { return getGameScope(); }
        /** @brief 파생 프레임 훅이 불린 차례를 @p pOrder 에 적습니다. */
        void recordUpdateOrder( sw::vector<sw::string>* pOrder ) { _pUpdateOrder = pOrder; }

    protected:
        bool loadGameSettings() override
        {
            if ( _step == LifecycleTestStep::FailSettings )
                return false;
            return _gamePack._data.loadFromDetachedText( "<GameSettings startMap=\"game/maps/hub/editortest.scene.xml\" defaultLanguage=\"ko_kr\" />", "LifecycleTestGame" );
        }
        bool onPrepareContent( const sw::ContentPreparationKey& token ) override
        {
            (void)token; // 구성을 바꾸는 입구(`ModSession::applyForGame`)는 이 증표 없이는 부를 수 없다
            _prepareOrder = ++_hookCounter;
            return getGameScope().registerBorrowed<sw::IContentConfiguration>( &_contentConfig );
        }
        bool onInitialize() override
        {
            ++_initializeCount;
            _initializeOrder      = ++_hookCounter;
            _pContentAtInitialize = sw::GameInstanceSubsystem::findSubsystem<sw::IContentConfiguration>();
            switch ( _step )
            {
                case LifecycleTestStep::Succeed:
                    return registerScopedSubsystem( &_service );
                case LifecycleTestStep::FailDerived:
                    return false;
                case LifecycleTestStep::RegisterTwice:
                    return registerScopedSubsystem( &_service ) && registerScopedSubsystem( &_otherService );
                case LifecycleTestStep::FailSettings:
                    return true; // 여기까지 오지 않는다
            }
            return false;
        }
        /** @brief 부른 수만 센다 — 씬 매니저가 없는 테스트라 첫 씬(바탕의 기본)을 요청하지 않는다. */
        void startFirstScene() override { ++_firstSceneCount; }
        void onShutdown() override { ++_shutdownCount; }
        void onUpdate( sw::GameSeconds deltaTime ) override
        {
            (void)deltaTime;
            if ( _pUpdateOrder != nullptr )
                _pUpdateOrder->push_back( "derived" );
        }

    private:
        /** @brief 구성 하나(해시 0x5eed)입니다. 준비 훅이 게임 범위에 건다. */
        struct TestContentConfiguration final : public sw::IContentConfiguration
        {
            uint64     getContentConfigHash() const override { return kTestContentHash; }
            sw::string makeContentConfigText() const override { return sw::string( "test" ); }
            bool       validateSaveCompatible( sw::string_view savedText ) const override { return savedText == "test"; }
        };
        static constexpr uint64 kTestContentHash = 0x5eedu;

        TestContentConfiguration         _contentConfig{};
        uint32                           _hookCounter{ 0 };
        uint32                           _prepareOrder{ 0 };
        uint32                           _initializeOrder{ 0 };
        const sw::IContentConfiguration* _pContentAtInitialize{ nullptr }; ///< 파생 초기화에서 찾은 구성 창구
        LifecycleTestService             _service;
        LifecycleTestService             _otherService;
        uint32                           _initializeCount;
        uint32                           _shutdownCount;
        uint32                           _firstSceneCount{ 0 };
        LifecycleTestStep                _step;
        sw::vector<sw::string>*          _pUpdateOrder{ nullptr };
    };

    /** @brief 모듈이 게임 인스턴스 범위에 등록한 부분들이 불린 차례입니다. 테스트 범위에 걸고 부분이 찾아 적는다(등록은 기본 생성이라 넘길 자리가 없다). */
    struct UpdateOrderLog
    {
        sw::vector<sw::string> _listOrder;

        static void append( const utf8* pStep ) { sw::GameInstanceSubsystem::getSubsystem<UpdateOrderLog>()._listOrder.push_back( pStep ); }
    };

    class RecordingClientSubsystem final : public sw::IGameClientSubsystem
    {
    public:
        static constexpr sw::SubsystemSimulationState kSimulationState = sw::SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 테스트 기록

        SW_SUBSYSTEM_NAME( "GameInstanceTestClient", sw::MemoryTag::Game );
        void               update( sw::GameSeconds /*deltaTime*/ ) override { UpdateOrderLog::append( "client" ); }
        [[nodiscard]] bool hasOwnFirstScene() const override { return true; }
    };

    /** @brief 같은 인터페이스를 공개하는 개발 부분 둘을 만들 틀입니다(@p kIndex 0 · 1). */
    template <uint32 kIndex>
    class RecordingDevSubsystem final : public sw::IGameDevSubsystem
    {
    public:
        static constexpr sw::SubsystemSimulationState kSimulationState = sw::SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 테스트 기록

        SW_SUBSYSTEM_NAME( kIndex == 0 ? "GameInstanceTestDev0" : "GameInstanceTestDev1", sw::MemoryTag::Game );
        void shutdownSubsystem() override { UpdateOrderLog::append( kIndex == 0 ? "dev0Shutdown" : "dev1Shutdown" ); }
        void update( sw::GameSeconds /*deltaTime*/ ) override { UpdateOrderLog::append( kIndex == 0 ? "dev0" : "dev1" ); }
    };

    /** @brief 위의 부분 셋을 등록한 모듈 하나입니다. 소멸이 내린다. */
    class ScopedRecordingModule
    {
    public:
        ScopedRecordingModule()
            : _chainHead{ sw::ModuleSubsystemAutoRegister::getChain() }
            , _dev0{ makeEmptyChainScope() }
            , _dev1{ sw::ModuleSubsystemScope::GameInstance }
            , _client{ sw::ModuleSubsystemScope::GameInstance }
        {
        }
        ~ScopedRecordingModule() { unmount(); }

        ScopedRecordingModule( const ScopedRecordingModule& )            = delete;
        ScopedRecordingModule& operator=( const ScopedRecordingModule& ) = delete;

        [[nodiscard]] bool mount() { return getHost().mountModule( kModuleName, &_client ); }
        void               unmount() { getHost().unmountModule( kModuleName ); }

    private:
        static constexpr const utf8* kModuleName = "GameInstanceTestModule";

        static sw::ModuleRegistrationHostSubsystem& getHost() { return sw::engine::EngineScopeUtil::getSubsystem<sw::ModuleRegistrationHostSubsystem>(); }
        /** @brief 첫 등록자의 다음 칸이 남의 등록자를 가리키지 않게 목록을 비우고 범위를 돌려줍니다(`_chainHead` 가 되돌린다). */
        static sw::ModuleSubsystemScope makeEmptyChainScope()
        {
            sw::ModuleSubsystemAutoRegister::getChain().resetHead( nullptr );
            return sw::ModuleSubsystemScope::GameInstance;
        }

        sw::test::ScopedChainHead<sw::ModuleSubsystemAutoRegister>                         _chainHead;
        sw::ModuleSubsystemRegistration<RecordingDevSubsystem<0>, sw::IGameDevSubsystem>   _dev0;
        sw::ModuleSubsystemRegistration<RecordingDevSubsystem<1>, sw::IGameDevSubsystem>   _dev1;
        sw::ModuleSubsystemRegistration<RecordingClientSubsystem, sw::IGameClientSubsystem> _client; ///< 나중에 만든 것이 사슬의 머리다
    };

    /** @brief 지금 게임 범위와 넷 세션의 보안 제공자입니다 — 인스턴스가 서고 진 뒤에 같아야 하는 프로세스 상태다. */
    struct ProcessGameState
    {
        sw::SubsystemCollection*  _pGameScope;
        sw::INetSecurityProvider* _pSecurity;
        size_t                    _inputActionCount; ///< 엔진의 통합 입력 맵 — 종료한 게임의 묶음이 남으면 다음 게임 · 테스트가 그 바인딩을 본다

        static ProcessGameState capture()
        {
            sw::NetSessionSubsystem* const pNetSession = sw::GameInstanceSubsystem::findSubsystem<sw::NetSessionSubsystem>();
            sw::InputSubsystem* const      pInput      = sw::GameInstanceSubsystem::findSubsystem<sw::InputSubsystem>();
            return ProcessGameState{ sw::GameInstanceSubsystem::findGameScope(), pNetSession != nullptr ? pNetSession->getConnectSecurity().findProvider() : nullptr,
                                     pInput != nullptr ? pInput->getInputMap().getDef().getActionNames().size() : 0u };
        }
        bool equals( const ProcessGameState& other ) const { return _pGameScope == other._pGameScope && _pSecurity == other._pSecurity && _inputActionCount == other._inputActionCount; }
    };
} // namespace

using namespace sw;

/** @brief [GameInstanceTest] 선 인스턴스는 게임 범위를 지금 범위로 걸고, 종료는 그것을 되돌린다. 종료를 두 번 불러도 파생 훅은 한 번이다 */
SW_TEST_CASE( GameInstanceTest, StartsAndShutsDownOnceAndRestoresTheProcess )
{
    const ProcessGameState  before = ProcessGameState::capture();
    MemoryLocalStoreBackend database;
    LifecycleTestGame       game{ database, LifecycleTestStep::Succeed };
    SW_REQUIRE_TRUE( game.initialize( nullptr ) );
    SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &game.getOwnScope() );
    SW_EXPECT_NOT_NULL( GameInstanceSubsystem::findSubsystem<GameSettings>() );
    SW_EXPECT_NOT_NULL( GameInstanceSubsystem::findSubsystem<LifecycleTestService>() );
    SW_EXPECT_EQUAL( 1u, game.getInitializeCount() );

    game.shutdown();
    game.shutdown(); // 두 번째 종료는 아무것도 하지 않는다
    SW_EXPECT_EQUAL( 1u, game.getShutdownCount() );
    SW_EXPECT_TRUE( ProcessGameState::capture().equals( before ) );
    SW_EXPECT_NULL( GameInstanceSubsystem::findSubsystem<LifecycleTestService>() );
}

/** @brief [GameInstanceTest] 파생 초기화가 실패하면 세운 것을 한 길로 거둔다 — 게임 범위 · 보안 제공자가 앞으로 돌아가고, 들어간 파생 훅은 짝으로 한 번 내린다 */
SW_TEST_CASE( GameInstanceTest, FailedDerivedInitializeRollsEverythingBack )
{
    SW_EXPECT_LOG( "GameInstance.GameInstanceRolledBack" );
    const ProcessGameState  before = ProcessGameState::capture();
    MemoryLocalStoreBackend database;
    LifecycleTestGame       game{ database, LifecycleTestStep::FailDerived };
    SW_EXPECT_FALSE( game.initialize( nullptr ) );
    SW_EXPECT_EQUAL( 1u, game.getInitializeCount() );
    SW_EXPECT_EQUAL( 1u, game.getShutdownCount() );
    SW_EXPECT_TRUE( ProcessGameState::capture().equals( before ) );
    SW_EXPECT_NULL( GameInstanceSubsystem::findSubsystem<GameSettings>() );

    // 실패한 인스턴스가 남긴 것이 없다 — 새 인스턴스가 정상으로 선다.
    LifecycleTestGame next{ database, LifecycleTestStep::Succeed };
    SW_REQUIRE_TRUE( next.initialize( nullptr ) );
    next.shutdown();
    SW_EXPECT_TRUE( ProcessGameState::capture().equals( before ) );
}

/** @brief [GameInstanceTest] 아무것도 걸기 전에 멈춘 기동(gamesettings 없음)은 파생 훅을 부르지 않고 범위도 걸지 않는다 */
SW_TEST_CASE( GameInstanceTest, FailureBeforeTheScopeTouchesNothing )
{
    SW_EXPECT_LOG( "GameInstance.GameInstanceCannotStart4" );
    SW_EXPECT_LOG( "GameInstance.GameInstanceRolledBack" );
    const ProcessGameState  before = ProcessGameState::capture();
    MemoryLocalStoreBackend database;
    LifecycleTestGame       game{ database, LifecycleTestStep::FailSettings };
    SW_EXPECT_FALSE( game.initialize( nullptr ) );
    SW_EXPECT_EQUAL( 0u, game.getInitializeCount() );
    SW_EXPECT_EQUAL( 0u, game.getShutdownCount() );
    SW_EXPECT_TRUE( ProcessGameState::capture().equals( before ) );
}

/** @brief [GameInstanceTest] 게임 범위에 같은 타입을 두 번 걸면 두 번째가 false 이고 그것이 초기화 실패가 된다(나중 것이 앞 것을 소리 없이 덮지 않는다) */
SW_TEST_CASE( GameInstanceTest, ScopedSubsystemConflictFailsInitialize )
{
    SW_EXPECT_LOG( "GameInstance.GameScopedServiceAlready" );
    SW_EXPECT_LOG( "GameInstance.GameInstanceRolledBack" );
    const ProcessGameState  before = ProcessGameState::capture();
    MemoryLocalStoreBackend database;
    LifecycleTestGame       game{ database, LifecycleTestStep::RegisterTwice };
    SW_EXPECT_FALSE( game.initialize( nullptr ) );
    SW_EXPECT_TRUE( ProcessGameState::capture().equals( before ) );
}

/** @brief [GameInstanceTest] 프로세스당 인스턴스 하나 — 하나가 도는 동안 둘째는 아무것도 걸지 않고 거절되고, 앞 것을 내린 뒤에는 선다 */
SW_TEST_CASE( GameInstanceTest, SecondInstanceIsRejectedWhileOneRuns )
{
    SW_EXPECT_LOG( "GameInstance.SecondGameInstance" );
    const ProcessGameState  before = ProcessGameState::capture();
    MemoryLocalStoreBackend database;
    LifecycleTestGame       first{ database, LifecycleTestStep::Succeed };
    LifecycleTestGame       second{ database, LifecycleTestStep::Succeed };
    SW_REQUIRE_TRUE( first.initialize( nullptr ) );
    SW_EXPECT_FALSE( second.initialize( nullptr ) );
    SW_EXPECT_EQUAL( 0u, second.getInitializeCount() );
    SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &first.getOwnScope() ); // 앞 인스턴스의 지금 범위가 그대로다
    second.shutdown();                                               // 서지 못한 인스턴스의 종료는 앞 인스턴스를 건드리지 않는다
    SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &first.getOwnScope() );

    first.shutdown();
    SW_REQUIRE_TRUE( second.initialize( nullptr ) );
    second.shutdown();
    SW_EXPECT_TRUE( ProcessGameState::capture().equals( before ) );
}

/** @brief [GameInstanceTest] 테스트 범위 위에 선 인스턴스는 그 범위를 상위로 이어 거기 걸린 서비스도 찾고, 종료하면 지금 범위를 테스트 범위로 되돌린다 */
SW_TEST_CASE( GameInstanceTest, InstanceChainsOntoTheCurrentScopeAndRestoresIt )
{
    LifecycleTestService outerService{ 3 };
    SubsystemCollection  testScope;
    SW_REQUIRE_TRUE( testScope.registerBorrowed( &outerService ) );
    const game::ScopedGameScope scoped{ testScope };
    MemoryLocalStoreBackend     database;
    LifecycleTestGame           game{ database, LifecycleTestStep::FailSettings }; // 범위를 걸기 전에 멈추는 길 — 테스트 범위가 그대로여야 한다
    SW_EXPECT_LOG( "GameInstance.GameInstanceCannotStart4" );
    SW_EXPECT_LOG( "GameInstance.GameInstanceRolledBack" );
    SW_EXPECT_FALSE( game.initialize( nullptr ) );
    SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &testScope );

    LifecycleTestGame next{ database, LifecycleTestStep::FailDerived }; // 범위를 건 뒤에 멈추는 길
    SW_EXPECT_FALSE( next.initialize( nullptr ) );
    SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &testScope );
    SW_EXPECT_TRUE( GameInstanceSubsystem::findSubsystem<LifecycleTestService>() == &outerService );
}

/**
 * @brief [GameInstanceTest] 콘텐츠 구성(모드 · 확장 팩)은 준비 훅에서만 정해지고, 그 훅은 파생 초기화(선언한 데이터 · 카탈로그 · 첫 씬)보다 먼저 한 번 불린다 —
 *        준비 훅이 건 구성 창구가 파생 초기화에서 보인다(감사 K-9: 확장 팩을 onInitialize 에서 올려 와이어 해시 0 · 세이브 머리에 구성이 없던 길)
 */
SW_TEST_CASE( GameInstanceTest, ContentIsPreparedBeforeDeclaredData )
{
    MemoryLocalStoreBackend database;
    LifecycleTestGame       game{ database, LifecycleTestStep::Succeed };
    SW_REQUIRE_TRUE( game.initialize( nullptr ) );
    SW_EXPECT_EQUAL( 1u, game.getPrepareOrder() );
    SW_EXPECT_EQUAL( 2u, game.getInitializeOrder() );
    SW_EXPECT_TRUE( game.wasContentConfigVisibleAtInitialize() );
    game.shutdown();
}

/**
 * @brief [GameInstanceTest] 결함: 서버에 붙은 클라이언트가 복제된 씬을 자기 세이브에 썼고(간격 · 종료 자동 저장), 세션 중에 불러온 로컬 세이브가 씬을 혼자 갈아 끼웠다
 * @details 클라이언트인 동안 세이브 막기 문이 들리고 세션이 끝나면 풀린다. 호스트는 저장할 수 있다. 세이브를 푸는 것은 역할과 무관하게 세션이 열린 동안 거절한다.
 */
SW_TEST_CASE( GameInstanceTest, NetSessionRefusesLocalRestoreAndClientSaves )
{
    SW_EXPECT_LOG( "SaveGameSubsystem.LoadInNetSession" );
    SW_EXPECT_LOG( "SaveGameSubsystem.SaveSlotCouldNot2" ); // 세션이 닫힌 뒤의 불러오기는 없는 칸까지 간다
    GameTimeScaleSubsystem timeScale;
    timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } );
    NetSessionSubsystem server{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    const ServerConfig  config = test::LoopbackServerConfig::make();
    NetSessionParams    serverParams;
    SW_REQUIRE_TRUE( NetSessionSubsystemTestAccess::tryMakeServerParams( server, config, serverParams ) );
    SW_EXPECT_LOG( "NetSessionSubsystem.WireContentNotSet" );
    SW_EXPECT_FALSE( server.initialize( serverParams ) ); // 와이어 내용을 정하기 전에는 열리지 않는다
    server.setRunWireContent( NetSessionWireContent{} );
    SubsystemCollection testScope;
    SW_REQUIRE_TRUE( testScope.registerBorrowed( &timeScale ) );
    SW_REQUIRE_TRUE( testScope.registerBorrowed( &session ) );
    const game::ScopedGameScope scoped{ testScope };
    MemoryLocalStoreBackend     database;
    LifecycleTestGame           game{ database, LifecycleTestStep::Succeed };
    SW_REQUIRE_TRUE( game.initialize( nullptr ) );
    // 답하지 않는 서버 자리 — 게임이 메시지를 등록하지 않은 세션이 답하면 와이어 판이 달라 거절된다(이 테스트의 일이 아니다).
    SW_REQUIRE_TRUE( server.initialize( serverParams ) );
    const NetAddress silentServer = NetAddress::makeLoopback( server.getListenPort() );
    server.shutdown();
    SW_EXPECT_FALSE( GameInstanceTestAccess::getSaveBlockList( game ).isBlocked() );

    NetSessionParams clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = silentServer;
    SW_REQUIRE_TRUE( session.initialize( clientParams ) );
    game.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( GameInstanceTestAccess::getSaveBlockList( game ).isBlocked() );
    SW_EXPECT_FALSE( game.getSubsystem<SaveGameSubsystem>().load( "save/none" ) );
    session.shutdown();
    game.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_FALSE( GameInstanceTestAccess::getSaveBlockList( game ).isBlocked() );

    SW_REQUIRE_TRUE( session.initialize( serverParams ) );
    game.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_FALSE( GameInstanceTestAccess::getSaveBlockList( game ).isBlocked() );
    SW_EXPECT_FALSE( game.getSubsystem<SaveGameSubsystem>().load( "save/none" ) );
    session.shutdown();
    SW_EXPECT_TRUE( game.getSubsystem<SaveGameSubsystem>().load( "save/none" ) );
    game.shutdown();
}

/**
 * @brief [GameInstanceTest] 프레임 순서 계약 — 끝난 세이브 요청의 완료가 파생 프레임 훅보다 먼저, 모듈이 등록한 부분은 파생 훅 뒤에 클라이언트 · 개발 차례다(`GameInstance::update`).
 *        자기 장면을 띄운 클라이언트 부분이 있으면 첫 씬을 요청하지 않는다
 */
SW_TEST_CASE( GameInstanceTest, UpdateOrder )
{
    UpdateOrderLog         log;
    GameTimeScaleSubsystem timeScale; // 프레임의 실제 경과는 엔진이 적는다 — 프레임 없이 부르는 테스트는 제 것을 적는다
    timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } );
    SubsystemCollection testScope;
    SW_REQUIRE_TRUE( testScope.registerBorrowed( &log ) );
    SW_REQUIRE_TRUE( testScope.registerBorrowed( &timeScale ) );
    const game::ScopedGameScope scoped{ testScope };
    ScopedRecordingModule       module;
    SW_REQUIRE_TRUE( module.mount() );
    MemoryLocalStoreBackend database;
    LifecycleTestGame       game{ database, LifecycleTestStep::Succeed };
    game.recordUpdateOrder( &log._listOrder );
    SW_REQUIRE_TRUE( game.initialize( nullptr ) );
    SW_EXPECT_EQUAL( 0u, game.getFirstSceneCount() );
    const Subscription request = game.getSubsystem<LocalStoreSubsystem>().submitRead( "save/none", LocalStoreSubsystem::kGameSaveSeal, SW_DELEGATE_LAMBDA( LocalStoreSubsystem::CompletionFunction, [&log]( const LocalStoreCompletion& /*completion*/ )
    { log._listOrder.push_back( "saveCompletion" ); } ) );
    game.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( size_t( 5 ), log._listOrder.size() );
    SW_EXPECT_EQUAL( string( "saveCompletion" ), log._listOrder[0] );
    SW_EXPECT_EQUAL( string( "derived" ), log._listOrder[1] );
    SW_EXPECT_EQUAL( string( "client" ), log._listOrder[2] );
    SW_EXPECT_EQUAL( string( "dev0" ), log._listOrder[3] );
    SW_EXPECT_EQUAL( string( "dev1" ), log._listOrder[4] );
    game.shutdown();
    SW_EXPECT_EQUAL( size_t( 7 ), log._listOrder.size() ); // 개발 부분 둘의 종료
}

/** @brief [GameInstanceTest] 모듈이 게임 인스턴스 범위에 등록한 부분은 도는 인스턴스에도 바로 서고, 모듈을 내리면 걷히며, 인스턴스를 다시 세우면 다시 선다 */
SW_TEST_CASE( GameInstanceTest, ModuleSubsystemsFollowTheModuleAndTheInstance )
{
    UpdateOrderLog         log;
    GameTimeScaleSubsystem timeScale;
    timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } );
    SubsystemCollection testScope;
    SW_REQUIRE_TRUE( testScope.registerBorrowed( &log ) );
    SW_REQUIRE_TRUE( testScope.registerBorrowed( &timeScale ) );
    const game::ScopedGameScope scoped{ testScope };
    ScopedRecordingModule       module;
    MemoryLocalStoreBackend     database;
    {
        LifecycleTestGame game{ database, LifecycleTestStep::Succeed };
        SW_REQUIRE_TRUE( game.initialize( nullptr ) );
        SW_EXPECT_EQUAL( 1u, game.getFirstSceneCount() ); // 아직 모듈이 없다
        SW_REQUIRE_TRUE( module.mount() );
        game.update( GameSeconds{ 1.0f / 60.0f } );
        SW_EXPECT_EQUAL( size_t( 3 ), log._listOrder.size() );
        module.unmount();
        SW_EXPECT_EQUAL( size_t( 5 ), log._listOrder.size() );
        game.update( GameSeconds{ 1.0f / 60.0f } );
        SW_EXPECT_EQUAL( size_t( 5 ), log._listOrder.size() );
        SW_REQUIRE_TRUE( module.mount() );
        game.shutdown();
        SW_EXPECT_EQUAL( size_t( 7 ), log._listOrder.size() );
    }
    LifecycleTestGame next{ database, LifecycleTestStep::Succeed };
    SW_REQUIRE_TRUE( next.initialize( nullptr ) );
    next.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( size_t( 10 ), log._listOrder.size() );
    next.shutdown();
}

SW_TEST_FILE_END()
