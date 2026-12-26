// GameHostLoopTest — 게임 호스트 루프의 내리기와 리로드 앞뒤 상태 넘기기(nogpu). 적재기와 게임 표는 대역이다(루프는 개발 계층이 준 적재기를 든다).
// `restartGame` 은 하네스의 씬을 닫고 인스턴스 경계를 알려 다른 케이스의 엔진 상태를 지우므로 격리(자식 프로세스)로 돈다.
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/Module/GameAPI.h"
#include "Engine/Base/Module/IDevToolsModule.h"
#include "Engine/Base/Module/IGameModuleLoader.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/System/Module/IHostModule.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Host/ModuleManager/GameHostLoop.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Host/ModuleManager/ScopedHostLoopState.h"

SW_TEST_FILE_BEGIN( TestGameHostLoop )

using namespace sw;

namespace
{
    /** @brief 게임 API 표의 대역입니다(C 함수 포인터라 정적 칸에 둔다). `makeAPI` 가 칸을 처음 값으로 되돌린다. */
    struct FakeGameModule
    {
        static constexpr uint8  kArrState[]     = { 3, 1, 4, 1, 5 };
        static constexpr uint32 kStateByteCount = sizeof( kArrState );

        static inline int32         s_instance{ 0 };
        static inline uint32        s_destroyCount{ 0 };
        static inline uint32        s_fixedUpdateCount{ 0 };
        static inline uint32        s_updateCount{ 0 };
        static inline uint32        s_stateByteCount{ 0 }; ///< `serializeState` 가 쓰는 바이트 수(0 이면 맡길 상태가 없다)
        static inline bool          s_bSerializeSucceeds{ true };
        static inline bool          s_bDeserializeSucceeds{ true };
        static inline GameHostLoop* s_pLoopToFault{ nullptr }; ///< 있으면 고정 걸음 안에서 이 루프의 게임을 버린다

        static GameHandle create() { return &s_instance; }
        static void       destroy( GameHandle /*game*/ ) { ++s_destroyCount; }
        static bool       initialize( GameHandle /*game*/, WindowHandle /*window*/ ) { return true; }
        static void       update( GameHandle /*game*/, float32 /*deltaTime*/ ) { ++s_updateCount; }
        static void       fixedUpdate( GameHandle /*game*/, float32 /*fixedDeltaTime*/ )
        {
            ++s_fixedUpdateCount;
            if ( s_pLoopToFault != nullptr )
                s_pLoopToFault->onGameReloadFault( 7 );
        }
        static bool serializeState( GameHandle /*game*/, const StateBufferSink* pSink )
        {
            if ( s_bSerializeSucceeds == false )
                return false;
            if ( s_stateByteCount == 0 )
                return true;
            uint8* const pBytes = static_cast<uint8*>( pSink->allocate( pSink->_pContext, s_stateByteCount ) );
            if ( pBytes == nullptr )
                return false;
            for ( uint32 index = 0; index < s_stateByteCount; ++index )
            {
                pBytes[index] = kArrState[index];
            }
            return true;
        }
        static bool deserializeState( GameHandle /*game*/, const void* /*pInBuffer*/, uint32 /*size*/ ) { return s_bDeserializeSucceeds; }

        /** @brief 서비스 묶기(`registerService`)는 비워 둔다 — 루프가 모듈 서비스 범위를 채우지 않아 케이스가 엔진 서비스 목록에 기대지 않는다. */
        static GameAPI makeAPI()
        {
            GameAPI api{};
            api.create           = &create;
            api.destroy          = &destroy;
            api.initialize       = &initialize;
            api.update           = &update;
            api.fixedUpdate      = &fixedUpdate;
            api.serializeState   = &serializeState;
            api.deserializeState = &deserializeState;
            return api;
        }

        static void reset()
        {
            s_destroyCount         = 0;
            s_fixedUpdateCount     = 0;
            s_updateCount          = 0;
            s_stateByteCount       = 0;
            s_bSerializeSucceeds   = true;
            s_bDeserializeSucceeds = true;
            s_pLoopToFault         = nullptr;
        }
    };

    /** @brief 적재기가 불린 횟수입니다. 적재기는 루프와 함께 사라지므로 개발 계층 대역이 든다. */
    struct LoaderCallCounts
    {
        uint32 _beforeShutdownCount{ 0 };
        uint32 _afterShutdownCount{ 0 };
    };

    /** @brief 게임 표 대역을 내주는 적재기입니다. 라이브러리 · 타입 등록은 없다. */
    class FakeGameModuleLoader final : public IGameModuleLoader
    {
    public:
        explicit FakeGameModuleLoader( LoaderCallCounts& counts )
            : _counts{ counts }
        {
        }

        [[nodiscard]] bool loadModuleLibraries( const ModuleCatalog& /*catalog*/, const ModuleResolution& /*resolution*/ ) override { return true; }
        [[nodiscard]] bool startGameInstance() override { return true; }
        DynamicLibraryView getLoadedModuleHandle( string_view /*moduleName*/ ) const override { return DynamicLibraryView{}; }
        [[nodiscard]] bool exportGameAPITable( DynamicLibraryView /*library*/, GameAPI& outAPI ) override
        {
            outAPI = FakeGameModule::makeAPI();
            return true;
        }
        [[nodiscard]] bool registerModuleTypes( string_view /*moduleName*/ ) override { return true; }
        void               unregisterModuleTypes( string_view /*moduleName*/ ) override {}
        IModuleCompiler*   findModuleCompiler() const override { return nullptr; }
        void               onBeforeShutdown() override { ++_counts._beforeShutdownCount; }
        void               onAfterShutdown() override { ++_counts._afterShutdownCount; }

    private:
        LoaderCallCounts& _counts;
    };

    /** @brief 적재기 대역만 만들어 주는 개발 계층입니다. 루프는 `createGameModuleLoader` 하나만 부른다. */
    class FakeDevToolsModule final : public IDevToolsModule
    {
    public:
        LoaderCallCounts _loaderCalls;

        void               addToHostScope( SubsystemCollection& /*host*/, Engine& /*engine*/ ) override {}
        void               pollShellActions( const ScopedMemoryTag& /*memoryScope*/, RealSeconds /*deltaTime*/ ) override {}
        [[nodiscard]] bool initializeModuleReload( uint8 /*targetMask*/, HostKind /*hostKind*/, const ProgramModule* /*pProgram*/, SubsystemCollection& /*host*/,
                                                   ModuleLoaderSubsystem& /*moduleLibraryHost*/, ModuleCatalog& /*outCatalog*/, ModuleResolution& /*outResolution*/ ) override
        {
            return true;
        }
        [[nodiscard]] unique_ptr<IGameModuleLoader>        createGameModuleLoader( IHostLoop& /*loop*/ ) override { return make_unique<FakeGameModuleLoader>( _loaderCalls ); }
        [[nodiscard]] unique_ptr<IHostModule>              createEditorHostModule( IHostLoop& /*loop*/ ) override { return nullptr; }
        [[nodiscard]] Subscription                         subscribeBeforeReloadBatch( BeforeReloadBatchDelegate /*onBeforeBatch*/ ) override { return Subscription{}; }
        void                                               requestReload( const utf8* /*pModuleName*/ ) override {}
        void                                               updateModuleReload( const ScopedMemoryTag& /*memoryScope*/ ) override {}
        [[nodiscard]] bool                                 runEditorModuleCommandlets( const CommandLine& /*commandLine*/ ) override { return true; }
        void                                               attachFrameHooks( Engine& /*engine*/ ) override {}
        void                                               addConsoleHostService( SubsystemCollection& /*hostSubsystems*/, const utf8* /*pGameServiceName*/ ) override {}
        [[nodiscard]] unique_ptr<IServerDebugControl>      createServerDebugControl( const ServerTickCountDelegate& /*tickCount*/ ) override { return nullptr; }
        [[nodiscard]] bool                                 startAutomation( const CommandLine& /*commandLine*/ ) override { return true; }
        [[nodiscard]] bool                                 isAutomationBusy() const override { return false; }
        [[nodiscard]] unique_ptr<IAutomationShutdownWatch> watchAutomationShutdown() override { return nullptr; }
        [[nodiscard]] HostTaskResult                       runAfterHostSubsystems( const CommandLine& /*commandLine*/ ) override { return HostTaskResult::NotRequested; }
        void                                               markStartupPhase( const utf8* /*pPhaseName*/ ) override {}
        void                                               logStartupPhases() override {}
        void                                               onMainLoopEntered() override {}
        void                                               onFrameEnded( const ScopedMemoryTag& /*memoryScope*/ ) override {}
        void                                               onMainWindowShown( const ScopedMemoryTag& /*memoryScope*/ ) override {}
        void                                               detach() override {}
    };

    /** @brief 하네스의 엔진 상태(`test::ScopedHostLoopState`)와 게임 표 대역을 함께 처음 값으로 되돌립니다. 루프보다 먼저 선언한다. */
    struct HarnessStateRestore
    {
        test::ScopedHostLoopState _host{};

        HarnessStateRestore() { FakeGameModule::reset(); }
        ~HarnessStateRestore() { FakeGameModule::reset(); }

        HarnessStateRestore( const HarnessStateRestore& )            = delete;
        HarnessStateRestore& operator=( const HarnessStateRestore& ) = delete;
    };

    /** @brief 게임 인스턴스 경계를 받은 차례를 적는 모듈 서브시스템입니다. 등록이 기본 생성하므로 기록은 정적 칸에 둔다. */
    class BoundaryProbeSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState    = SubsystemSimulationState::presentation();
        SW_SUBSYSTEM_NAME( "GameHostLoopTestBoundaryProbe", MemoryTag::EngineMisc );

        static inline uint32 s_endedCount{ 0 };
        static inline uint32 s_startingCount{ 0 };
        static inline bool   s_bEndedAfterDestroy{ false };  ///< Ended 때 앞 게임이 이미 사라졌다
        static inline bool   s_bStartingAfterEnded{ false }; ///< Starting 이 Ended 뒤에 왔다

        void resetGameInstanceState( GameInstanceBoundary boundary ) override
        {
            if ( boundary == GameInstanceBoundary::Ended )
            {
                ++s_endedCount;
                s_bEndedAfterDestroy = FakeGameModule::s_destroyCount == 1;
                return;
            }
            ++s_startingCount;
            s_bStartingAfterEnded = s_endedCount == 1;
        }
        const utf8* findGameInstanceStateName() const override { return nullptr; }
    };
} // namespace

/** @brief [GameHostLoopTest] 내리기는 한 번만 돈다 — 호스트 서비스의 내리기 뒤 소멸자가 다시 불러 워커 비우기 · 태스크 대기 · 적재기 훅이 두 번 돌았다 */
SW_TEST_CASE( GameHostLoopTest, SecondShutdownDoesNothing )
{
    const HarnessStateRestore restore;
    FakeDevToolsModule        devTools;
    {
        GameHostLoop loop{ devTools };
        loop.shutdown();
        loop.shutdown();
        SW_EXPECT_EQUAL( uint32( 1 ), devTools._loaderCalls._beforeShutdownCount );
        SW_EXPECT_EQUAL( uint32( 1 ), devTools._loaderCalls._afterShutdownCount );
    } // 소멸자가 한 번 더 부른다
    SW_EXPECT_EQUAL( uint32( 1 ), devTools._loaderCalls._beforeShutdownCount );
    SW_EXPECT_EQUAL( uint32( 1 ), devTools._loaderCalls._afterShutdownCount );
}

/** @brief [GameHostLoopTest] 리로드 앞에서 게임 상태를 맡기지 못하면 아무것도 내리지 않는다 — 옛 게임이 그대로 돈다 */
SW_TEST_CASE( GameHostLoopTest, FailedStateCaptureKeepsTheGame )
{
    const HarnessStateRestore restore;
    FakeDevToolsModule        devTools;
    GameHostLoop              loop{ devTools };
    SW_REQUIRE_TRUE( loop.onAfterGameReload( DynamicLibraryView{} ).has_value() );

    FakeGameModule::s_bSerializeSucceeds = false;
    SW_EXPECT_FALSE( loop.suspendGameForReload() );
    SW_EXPECT_EQUAL( uint32( 0 ), FakeGameModule::s_destroyCount );

    // 종료의 내리기는 맡기지 못해도 게임을 부순다(넘겨받을 새 라이브러리가 없다).
    loop.shutdown();
    SW_EXPECT_EQUAL( uint32( 1 ), FakeGameModule::s_destroyCount );
}

/** @brief [GameHostLoopTest] 종료의 내리기는 게임 상태를 맡기지 않는다 — 되찾을 게임이 없어 월드 크기의 바이트가 호스트 칸에 프로세스 끝까지 남았다 */
SW_TEST_CASE( GameHostLoopTest, ShutdownDoesNotStoreTheGameState )
{
    const HarnessStateRestore restore;
    IModuleStateTable* const  pStateStore = restore._host.getStateStore();
    if ( pStateStore == nullptr )
        SW_TEST_SKIP( "this host scope has no IModuleStateTable - the state hand-over cannot be exercised" );
    FakeDevToolsModule devTools;
    GameHostLoop       loop{ devTools };
    SW_REQUIRE_TRUE( loop.onAfterGameReload( DynamicLibraryView{} ).has_value() );

    FakeGameModule::s_stateByteCount = FakeGameModule::kStateByteCount;
    loop.shutdown();
    SW_EXPECT_EQUAL( uint32( 1 ), FakeGameModule::s_destroyCount );
    vector<uint8> listStored;
    SW_EXPECT_FALSE( pStateStore->take( GameHostLoop::kGameStateKey, listStored ) );
}

/** @brief [GameHostLoopTest] 새 게임이 맡긴 상태를 되찾지 못하면 그 바이트가 맡김 칸에 남고 씬 저장 막기도 그대로다 — 고쳐 다시 올린 게임이 되찾는다 */
SW_TEST_CASE( GameHostLoopTest, FailedRestoreKeepsTheSnapshot )
{
    const HarnessStateRestore restore;
    IModuleStateTable* const  pStateStore = restore._host.getStateStore();
    if ( pStateStore == nullptr )
        SW_TEST_SKIP( "this host scope has no IModuleStateTable - the state hand-over cannot be exercised" );
    FakeDevToolsModule devTools;
    GameHostLoop       loop{ devTools };
    SW_REQUIRE_TRUE( loop.onAfterGameReload( DynamicLibraryView{} ).has_value() );

    FakeGameModule::s_stateByteCount = FakeGameModule::kStateByteCount;
    SW_REQUIRE_TRUE( loop.suspendGameForReload() ); // 상태를 맡기고 게임을 내린다
    SW_EXPECT_EQUAL( uint32( 1 ), FakeGameModule::s_destroyCount );
    FakeGameModule::s_stateByteCount = 0; // 뒤의 내리기(소멸자)는 맡기지 않는다

    SW_EXPECT_LOG( "GameHostLoop.FailedRestoreGameState" );
    FakeGameModule::s_bDeserializeSucceeds = false;
    SW_EXPECT_TRUE( loop.onAfterGameReload( DynamicLibraryView{} ).has_value() ); // 인스턴스는 선다 — 복원만 실패했다
    // 정적 링크 구성은 다시 올 리로드가 없어 내리기가 저장을 막지 않는다(`destroyGameInstance`).
    const bool bSaveStillBlocked = build::kStaticModules || restore._host.getScenes() == nullptr || restore._host.getScenes()->isSaveBlocked();
    SW_EXPECT_TRUE( bSaveStillBlocked );

    vector<uint8> listKept;
    SW_REQUIRE_TRUE( pStateStore->take( GameHostLoop::kGameStateKey, listKept ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( FakeGameModule::kStateByteCount ), listKept.size() );
    for ( uint32 index = 0; index < FakeGameModule::kStateByteCount; ++index )
    {
        SW_EXPECT_EQUAL( FakeGameModule::kArrState[index], listKept[index] );
    }
}

/** @brief [GameHostLoopTest] 고정 걸음 안에서 게임이 사라지면 남은 걸음과 가변 갱신을 부르지 않는다 — 비운 표의 함수 포인터를 부르지 않는다 */
SW_TEST_CASE( GameHostLoopTest, GameLostInsideAFixedStepSkipsTheRest )
{
    const HarnessStateRestore restore;
    FakeDevToolsModule        devTools;
    GameHostLoop              loop{ devTools };
    SW_REQUIRE_TRUE( loop.onAfterGameReload( DynamicLibraryView{} ).has_value() );

    SW_EXPECT_LOG( "GameHostLoop.GameModuleFaultedAfter" );
    FakeGameModule::s_pLoopToFault = &loop;
    loop.beginFrame();
    loop.updateGameFrame( StepSeconds{ 0.02f }, 3, GameSeconds{ 0.06f } );
    SW_EXPECT_EQUAL( uint32( 1 ), FakeGameModule::s_fixedUpdateCount );
    SW_EXPECT_EQUAL( uint32( 0 ), FakeGameModule::s_updateCount );
}

/**
 * @brief [GameHostLoopTest] 다시 시작은 앞 게임을 부순 뒤 맡긴 상태와 저장 막기를 버리고, 끝남 → 시작 경계를 차례로 알린 다음 새 게임을 세우기 전에 콜백을 한 번 부른다
 * @details 맡긴 상태가 남으면 다음 리로드가 새 게임에 앞 게임의 상태를 얹고, 경계가 빠지면 시나리오 체인의 앞 단계 상태가 다음 단계로 샌다.
 */
SW_TEST_CASE( GameHostLoopTest, RestartDropsTheOldStateAndAnnouncesBothBoundaries, ._timeout = Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    const HarnessStateRestore              restore;
    SceneSubsystem* const                  pScenes           = restore._host.getScenes();
    IModuleStateTable* const               pStateStore       = restore._host.getStateStore();
    ModuleRegistrationHostSubsystem* const pRegistrationHost = engine::findSubsystem<ModuleRegistrationHostSubsystem>();
    SW_REQUIRE_NOT_NULL( pScenes );
    SW_REQUIRE_NOT_NULL( pStateStore ); // App · Server · 부하 봇이 모두 호스트 범위에 건다(`HostLaunch::initializeHostScope`)
    SW_REQUIRE_NOT_NULL( pRegistrationHost );

    // 등록자는 만들 때 전역 사슬에 달린다 — 이 케이스의 것만 매달고 사슬은 처음대로 둔다.
    constexpr string_view                        kProbeModuleName = "GameHostLoopTestModule";
    RegistrationChain<ModuleSubsystemAutoRegister>& chain            = ModuleSubsystemAutoRegister::getChain();
    ModuleSubsystemAutoRegister* const              pSavedHead       = chain.getHead();
    chain.resetHead( nullptr );
    ModuleSubsystemRegistration<BoundaryProbeSubsystem, BoundaryProbeSubsystem> autoRegister{ ModuleSubsystemScope::Engine };
    chain.resetHead( pSavedHead );
    SW_REQUIRE_TRUE( pRegistrationHost->mountModule( kProbeModuleName, &autoRegister ) );

    FakeDevToolsModule devTools;
    GameHostLoop       loop{ devTools };
    SW_REQUIRE_TRUE( loop.onAfterGameReload( DynamicLibraryView{} ).has_value() );
    pStateStore->store( GameHostLoop::kGameStateKey, vector<uint8>{ 3, 1, 4 } );
    pScenes->setSaveBlockReason( "a failed restore left the scene without its components" );

    uint32     endedCallCount    = 0;
    bool       bBoundariesBefore = false;
    const bool bRestarted        = loop.restartGame( SW_DELEGATE_LAMBDA( IHostLoop::GameInstanceEndedDelegate, [&endedCallCount, &bBoundariesBefore]()
    {
        ++endedCallCount;
        bBoundariesBefore = BoundaryProbeSubsystem::s_endedCount == 1 && BoundaryProbeSubsystem::s_startingCount == 1;
    } ) );
    SW_EXPECT_TRUE( bRestarted );
    SW_EXPECT_EQUAL( uint32( 1 ), FakeGameModule::s_destroyCount );
    SW_EXPECT_EQUAL( uint32( 1 ), endedCallCount );
    SW_EXPECT_TRUE( bBoundariesBefore );
    SW_EXPECT_TRUE( BoundaryProbeSubsystem::s_bEndedAfterDestroy );
    SW_EXPECT_TRUE( BoundaryProbeSubsystem::s_bStartingAfterEnded );
    SW_EXPECT_FALSE( pScenes->isSaveBlocked() );
    vector<uint8> listDiscarded;
    SW_EXPECT_FALSE( pStateStore->take( GameHostLoop::kGameStateKey, listDiscarded ) );

    loop.beginFrame();
    loop.updateGameFrame( StepSeconds{ 0.02f }, 0, GameSeconds{ 0.02f } );
    SW_EXPECT_EQUAL( uint32( 1 ), FakeGameModule::s_updateCount ); // 새 인스턴스가 돈다
    pRegistrationHost->unmountModule( kProbeModuleName );
}

/** @brief [GameHostLoopTest] 게임이 없으면 다시 시작하지 않는다 — 씬을 닫지도 콜백을 부르지도 않고 오류로 답한다 */
SW_TEST_CASE( GameHostLoopTest, RestartWithoutAGameFails )
{
    const HarnessStateRestore restore;
    FakeDevToolsModule        devTools;
    GameHostLoop              loop{ devTools };
    SW_EXPECT_LOG( "GameHostLoop.RestartGameNoGameInstance" );
    bool       bCalled    = false;
    const bool bRestarted = loop.restartGame( SW_DELEGATE_LAMBDA( IHostLoop::GameInstanceEndedDelegate, [&bCalled]()
    { bCalled = true; } ) );
    SW_EXPECT_FALSE( bRestarted );
    SW_EXPECT_FALSE( bCalled );
}

SW_TEST_FILE_END()
