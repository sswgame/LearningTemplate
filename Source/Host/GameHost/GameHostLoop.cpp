#include "pch.h"

#include "Host/GameHost/GameHostLoop.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Memory/Memory.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Module/IDevToolsModule.h"
#include "Engine/Base/Module/IModuleCompiler.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Rendering/Renderer/Interface/DeviceChangeSequence.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Module/ModuleAutoRegisterHeads.h"
#include "Engine/System/Module/ModuleInstanceUtil.h"
#include "Engine/UI/Interface/IEngineUI.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Host/GameHost/StaticGameModuleLoader.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        /** @brief 이 TU 전용 도우미 모음입니다(유니티 빌드에서 이름이 충돌하지 않도록 TU 이름을 붙입니다). */
        struct GameHostLoopInternal
        {
            /** @brief 엔진 서비스가 묶였으면 씬 서브시스템, 아니면(엔진 없이 도는 테스트 · 종료 뒤) nullptr 입니다. 리로드 · 종료 경로가 저장 막기 · 월드 플레이를 고칠 때 쓴다. */
            static SceneSubsystem* findSceneSubsystem() { return engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? &engine::EngineScopeUtil::getSubsystem<SceneSubsystem>() : nullptr; }

            /** @brief `GameAPI::StateBufferSink::allocate` — @p pContext 의 바이트 벡터를 @p size 로 맞춰 그 메모리를 돌려준다. */
            static void* allocateStateBuffer( void* pContext, uint32 size )
            {
                vector<uint8>* pBytes = static_cast<vector<uint8>*>( pContext );
                if ( pBytes == nullptr || size == 0 )
                    return nullptr;
                pBytes->resize( size );
                return pBytes->data();
            }
        };
    } // namespace

    GameHostLoop::GameHostLoop()
        : _gameAPI{}
        , _game{ nullptr }
        , _gameServices{ nullptr }
        , _pRHI{ nullptr }
        , _pWindow{ nullptr }
        , _pEngineRenderer{ nullptr }
        , _pSceneManager{ nullptr }
        , _pEngineUI{ nullptr }
        , _frameState{}
        , _bShutDown{ SW_FALSE }
        , _views{}
        , _moduleLoader{ nullptr }
        , _hostModule{ nullptr }
    {
    }

    GameHostLoop::GameHostLoop( std::in_place_type_t<StaticGameModuleLoader> /*loader*/ )
        : GameHostLoop{}
    {
        _moduleLoader = make_unique<StaticGameModuleLoader>( *this );
    }

    GameHostLoop::GameHostLoop( IDevToolsModule& devToolsModule )
        : GameHostLoop{}
    {
        _moduleLoader = devToolsModule.createGameModuleLoader( *this );
    }

    GameHostLoop::~GameHostLoop()
    {
        shutdown();
    }

    unique_ptr<GameHostLoop> GameHostLoop::makeStatic()
    {
        return make_unique<GameHostLoop>( std::in_place_type<StaticGameModuleLoader> );
    }

    void GameHostLoop::setHostModule( unique_ptr<IHostModule> hostModule )
    {
        SW_ASSERT( _hostModule == nullptr );
        _hostModule = std::move( hostModule );
    }

    bool GameHostLoop::loadModuleLibraries( const ModuleCatalog& catalog, const ModuleResolution& resolution )
    {
        if ( _hostModule != nullptr )
            _hostModule->readModuleCatalog( catalog, resolution );
        return _moduleLoader->loadModuleLibraries( catalog, resolution );
    }

    bool GameHostLoop::initialize( RHI* pRHI, GenericWindow* pWindow, IEngineRenderer* pEngineRenderer )
    {
        _pRHI            = pRHI;
        _pWindow         = pWindow;
        _pEngineRenderer = pEngineRenderer;

        // 프레임 경로가 매 프레임 전역 조회를 하지 않도록 여기서 한 번 읽는다. 서비스 테이블이 비어 있으면 그 일을 건너뛴다.
        const bool bServicesBound = engine::EngineScopeUtil::isEveryEngineSubsystemBound();
        _pSceneManager            = bServicesBound ? engine::EngineScopeUtil::findSubsystem<SceneSubsystem>() : nullptr;
        _pEngineUI                = bServicesBound ? engine::EngineScopeUtil::findSubsystem<IEngineUI>() : nullptr;

        // 게임이 먼저, 호스트 모듈(에디터)이 나중이다. 게임을 세우는 길은 구성마다 다르다(정적 링크 테이블 · 동적 구성은 리로드 매니저의 "리로드 직후" 콜백).
        if ( _moduleLoader->startGameInstance() == false )
            return false;
        return _hostModule == nullptr || _hostModule->start();
    }

    void GameHostLoop::shutdown()
    {
        // 호스트 서비스의 내리기(`HostLaunch::addGameHostSubsystem`)가 부른 뒤 소멸자가 한 번 더 부른다. 두 번째가 돌면 워커 비우기 · 태스크 대기 · 호스트 모듈 내리기가 되풀이된다.
        if ( _bShutDown == SW_TRUE )
            return;
        _bShutDown = SW_TRUE;
        _moduleLoader->onBeforeShutdown();
        // 호스트 모듈과 게임을 한 번의 비우기로 언로드한다. 따로 언로드하면 flushRenderWorkers 가 두 번 돌아 종료 경로에서
        // 태스크 대기 제한 시간을 두 번까지 기다릴 수 있다.
        // 게임 타입도 이 내리기가 걷는다(`destroyGameInstance` → `ModuleRegistrationUtil::unregisterModuleTypes`).
        suspendModules( ModuleScope::Both, true, FlushReason::Shutdown );
        _moduleLoader->onAfterShutdown();
    }

    // ======================================================================
    // 프레임 단위 처리
    // ======================================================================

    void GameHostLoop::beginFrame()
    {
        _frameState                  = ModuleFrameState{};
        _frameState._bGameplayActive = ( _hostModule == nullptr || _hostModule->isGameplayActive() ) ? SW_TRUE : SW_FALSE;
        // 호스트 모듈(에디터)이 없으면 월드는 처음부터 플레이 중이다(에디터가 있으면 Play, Stop 이 정한다). 켜지 않으면 onBeginPlay 가 불리지 않는다.
        // 이미 켜져 있으면 아무 일도 없다.
        const bool bHostControlsWorld = _hostModule != nullptr && _hostModule->canControlWorldPlay();
        const bool bStartWorldPlay    = _pSceneManager != nullptr && bHostControlsWorld == false && _pSceneManager->isWorldPlaying() == false;
        if ( bStartWorldPlay && _pSceneManager->prepareScenePlay() )
            _pSceneManager->setScenePlaying( true );
        else if ( bStartWorldPlay )
            _frameState._bGameplayActive = SW_FALSE; // 게임이 세워 둔 씬의 에셋을 읽는 중이다 — 시작하지 않은 월드 위에서 게임을 돌리지 않는다
        // 게임 update 가 돌지 않는 동안(에디터 일시정지, Simulate)은 게임이 연 화면(로딩, HUD, 메뉴)을 그리지 않는다. 그 화면을 닫을 게임 코드가
        // 돌지 않으므로, 그리면 첫 Play 전까지 로딩 화면이 게임 뷰를 덮는다. 오프스크린 미리보기(UI Preview)는 그대로 그린다.
        if ( _pEngineUI != nullptr )
            _pEngineUI->setOnScreenSuppressed( _frameState._bGameplayActive == SW_FALSE );
    }

    void GameHostLoop::updateGameFrame( StepSeconds fixedDeltaTime, uint32 fixedStepCount, GameSeconds deltaTime )
    {
        // 게임 모듈의 시간도 프로파일 표에 올린다 — 계측 밖이면 "frame breakdown" 에 게임 코드가 쓰는 시간이 한 줄도 없다.
        // C-ABI 표는 맨 float 를 받는다. 모듈 쪽 표 항목이 다시 형식으로 받는다(`SW_IMPLEMENT_GAME_MODULE`).
        // 걸음마다 다시 본다 — 게임 걸음 안에서 재시작(`restartGame`)이 인스턴스를 만들지 못하면 `_game` 이 비어 있다.
        const auto isGameActive = [this]()
        { return _game != nullptr && _frameState._bGameplayActive == SW_TRUE; };
        {
            SW_PROFILE_SCOPE( "GT.Game.fixedUpdate" );
            for ( uint32 stepIndex = 0; stepIndex < fixedStepCount; ++stepIndex )
            {
                if ( isGameActive() && _gameAPI.fixedUpdate != nullptr )
                    _gameAPI.fixedUpdate( _game, fixedDeltaTime.count() );
            }
        }
        {
            SW_PROFILE_SCOPE( "GT.Game.update" );
            if ( isGameActive() && _gameAPI.update != nullptr )
                _gameAPI.update( _game, deltaTime.count() );
        }
    }

    void GameHostLoop::updateHostModuleUI()
    {
        if ( _hostModule != nullptr )
            _hostModule->updateUI();
    }

    void GameHostLoop::endHostModuleFrame()
    {
        if ( _hostModule != nullptr )
            _hostModule->endFrame();
    }

    bool GameHostLoop::processHostModuleEvent( const NativeWindowEvent& event )
    {
        return _hostModule != nullptr && _hostModule->processEvent( event );
    }

    CameraComponent* GameHostLoop::getSceneViewCamera() const
    {
        return _hostModule != nullptr ? _hostModule->getSceneViewCamera() : nullptr;
    }

    DynamicLibraryView GameHostLoop::getLoadedModuleHandle( string_view moduleName ) const
    {
        return _moduleLoader->getLoadedModuleHandle( moduleName );
    }

    // ======================================================================
    // HotReload 콜백. 게임(리로드 매니저에 거는 쪽은 동적 구성의 `DynamicGameModuleLoader`).
    // ======================================================================

    expected<void> GameHostLoop::onAfterGameReload( DynamicLibraryView library )
    {
        const ScopedMemoryTag moduleMemoryTag{ kGameModuleMemoryTag }; // 다시 올린 모듈의 서비스 묶기(표의 `registerService`)가 모듈 코드다
        // 핸들을 받지 못했으면(기동 · RHI 교체) 리로드 매니저가 든 것을 쓴다. 배포는 정적 링크라 핸들이 없고 `linkGameAPI` 가 정적 테이블을 읽는다.
        const DynamicLibraryView gameLibrary = library.isValid() ? library : getLoadedModuleHandle( sw::config::kTargetGameModule );
        if ( linkGameAPI( gameLibrary ) == false )
        {
            _gameAPI = {};
            return unexpected( Error{ Error::Type::Unsupported, "the game API table could not be bound (see the log)" } );
        }

        if ( createGameInstance() == false )
        {
            _gameAPI = {};
            return unexpected( Error{ Error::Type::ExternalFailure, "the game instance could not be created (see the log)" } );
        }

        restoreGameState();
        return {};
    }

    bool GameHostLoop::suspendGameForReload()
    {
        // 게임 상태는 새 라이브러리가 넘겨받을 유일한 것이다. 저장하지 못했으면 언로드하지 않는다. 옛 게임이 그대로 돈다.
        return suspendModulesInternal( ModuleScope::Game, true, true, FlushReason::Reload );
    }

    // ======================================================================
    // 보조 함수. 비우기와 그래프 깨짐 표시.
    // ======================================================================

    void GameHostLoop::waitRenderThreadIdle()
    {
        if ( _pEngineRenderer != nullptr )
            _pEngineRenderer->waitRenderThreadIdle( RHIWaitIdleReason::HotReload ); // 새 에디터 인스턴스(모듈 리로드 · RHI 교체 직후)의 첫 UI 프레임
    }

    void GameHostLoop::flushRenderWorkers( FlushReason reason )
    {
        // 종료의 비우기는 호스트 모듈(에디터)을 내리기 앞이라 에디터의 배경 일이 아직 돈다 — 기다리기 전에 그만 하라고 알린다(`Task fencing timeout` 의 원인이었다).
        if ( _hostModule != nullptr )
            _hostModule->onBeforeFlushWorkers( reason );
        if ( reason == FlushReason::Shutdown && _pSceneManager != nullptr )
            _pSceneManager->requestAsyncLoadStop(); // 도는 비동기 씬 로드가 인스턴스화까지 가지 않게 한다
        // 비우는 까닭(`FlushReason`)이 곧 장치 대기의 이유다.
        RHIWaitIdleReason waitReason = RHIWaitIdleReason::HotReload;
        if ( reason == FlushReason::BackendSwap )
            waitReason = RHIWaitIdleReason::BackendSwap;
        else if ( reason == FlushReason::Shutdown )
            waitReason = RHIWaitIdleReason::Shutdown;
        else if ( reason == FlushReason::Restart )
            waitReason = RHIWaitIdleReason::Tool;
        if ( _pEngineRenderer != nullptr )
            _pEngineRenderer->waitRenderThreadIdle( waitReason );
        // 디바이스가 없는 RHI 가 있다. 백엔드 교체가 실패하면 RHI 객체는 남고 디바이스만 사라지는데, `getDevice()` 는 널
        // 참조를 반환하므로 그 상태로 물으면 죽는다. 종료 경로가 반드시 이곳을 지난다(`Engine::shutdown` 도 같은 이유로
        // `hasDevice()` 를 먼저 확인한다).
        if ( _pRHI != nullptr && _pRHI->hasDevice() )
            _pRHI->getDevice().waitIdle( waitReason );

        // 모듈을 언로드하기 전에 비동기 태스크가 모두 끝나기를 기다린다. 기한(`EngineConfig::_moduleUnloadTaskWait`)을 넘기면 남은 태스크를 적고 멈춘다 —
        // 그대로 언로드하면 해제된 코드를 실행하고, 끝없이 기다리면 종료 · 리로드가 말없이 매달린다.
        // 엔진 전체 대기가 맞다(모듈이 낸 태스크만 기다리지 않는다). 입구를 한 곳으로 모아 태스크 단계(`TaskGroupHandle`)에 넣는 구조는 만들 수 없다:
        // 모듈 코드는 태스크 본문(`emplaceTask` 에 넘기는 델리게이트)으로만 들어오지 않는다. 엔진이 낸 태스크(씬 틱 병렬 일 · `parallelFor`)가 가상 함수로
        // 컴포넌트·델리게이트를 불러 모듈 라이브러리에 들어가고, 델리게이트는 어디서나 만들어져 어디로나 넘어간다. 낸 쪽 · 델리게이트 주소로 가르면 옛 라이브러리에
        // 들어가는 태스크를 놓쳐 언로드 뒤 해제된 코드를 실행한다. 그래서 영구 태스크는 두지 않는 것이 계약이다(엔진 소스에는 없다). 있으면 대기의
        // 주기 진단이 도는 태스크 이름과 함께 드러낸다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        TaskSubsystem& tasks    = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
        const Deadline deadline = Deadline::after( ClockReference::realTime(), engine::EngineScopeUtil::getSubsystem<EngineConfig>()._moduleUnloadTaskWait );
        if ( tasks.waitAll( "GameHostLoop::flushRenderWorkers", deadline ) == false )
        {
            FatalFormat::reportFatalError( "GameHostLoop::flushRenderWorkers: %# task(s) still running after the module unload wait limit (first unfinished: '%#') - unloading now would run freed module code",
                                           tasks.getActiveTaskCount(), tasks.describeUnfinishedTask() );
        }
    }

    void GameHostLoop::onGameReloadFault( uint32 faultCode )
    {
        // 스냅샷은 버리지 않는다. 게임 컴포넌트는 리로드 앞에서 이미 모든 씬에서 제거했다(`destroyGameInstance`). 여기서 비우면 그
        // 상태로 저장할 때 컴포넌트가 빠진 씬이 저장된다. 고쳐서 다시 빌드하면 다음 리로드가 이 스냅샷을 복원한다(게임이 없으니 새로 저장하지 않는다).
        // 그때까지 씬 저장은 막혀 있다(`destroyGameInstance` 가 막았다).
        SW_LOG_ERROR_ID( "GameHostLoop.GameModuleFaultedAfter", "Game module faulted after the reload (code 0x%08x) — the game is off; fix it and rebuild, the next reload restores the held snapshot (scene saving is blocked until then)",
                         faultCode );
        _game    = nullptr;
        _gameAPI = {};
    }

    // ======================================================================
    // API 바인딩.
    // ======================================================================

    bool GameHostLoop::linkGameAPI( DynamicLibraryView library )
    {
        _gameAPI = {};
        if ( _moduleLoader->exportGameAPITable( library, _gameAPI ) == false )
            return false;
        // 서비스 범위는 인스턴스를 만들 때 묶는다(`createGameInstance`) — 내리기가 늘 풀어서 만들기마다 다시 묶어야 한다.
        if ( _moduleLoader->registerModuleTypes( sw::config::kTargetGameModule ) == false )
            return false;
        return _gameAPI.create != nullptr && _gameAPI.destroy != nullptr;
    }

    void GameHostLoop::suspendModules( ModuleScope scope, bool bReleaseAPITable, FlushReason reason )
    {
        // RHI 교체는 같은 라이브러리로 다시 세우고, 종료 · 에디터 리로드는 게임 상태를 저장하지 않는다. 저장에 실패해도 언로드를 막지 않는다.
        (void)suspendModulesInternal( scope, bReleaseAPITable, false, reason );
    }

    bool GameHostLoop::suspendModulesInternal( ModuleScope scope, bool bReleaseAPITable, bool bKeepGameOnCaptureFailure, FlushReason reason )
    {
        flushRenderWorkers( reason );

        const bool bSuspendHostModule = scope != ModuleScope::Game;
        const bool bSuspendGame       = scope != ModuleScope::Host;

        // 무엇을 언로드하든 호스트 모듈(에디터)에 먼저 묻는다 — 플레이 세션을 이을지(리로드), 멈출지(종료). 이유는 `EditorHostModule::onBeforeSuspendModules` 에 있다.
        const bool bKeepWorldPlaying = _hostModule != nullptr && _hostModule->onBeforeSuspendModules( reason );

        // 무엇이든 언로드하기 전에 저장한다. 저장하지 못했으면(리로드 직전일 때만) 여기서 멈춘다. 아직 아무것도 언로드하지 않았다.
        // 종료는 저장하지 않는다 — 되찾을 게임이 없어 월드 전체를 직렬화한 바이트가 호스트 칸에 프로세스 끝까지 남기만 한다.
        const bool bCaptureState          = bSuspendGame && reason != FlushReason::Shutdown;
        const bool bAbortOnCaptureFailure = bCaptureState && captureGameState() == false && bKeepGameOnCaptureFailure;
        if ( bAbortOnCaptureFailure )
            return false;
        if ( bSuspendHostModule )
        {
            if ( _hostModule != nullptr )
                _hostModule->suspend( bReleaseAPITable );
            // 세션을 잇지 않는 내리기(종료)는 월드가 플레이 중으로 남지 않게 한다. 호스트 모듈 없이 다시 돌면 beginFrame 이 다시 켠다.
            // 잇는 내리기(PIE 중 리로드)는 월드를 그대로 둔다 — 끄면 endPlay 가 돌아 게임 상태가 바뀐다(언리얼 Live Coding 이 PIE 를 잇는 것과 같다).
            SceneSubsystem* const pScenes = bKeepWorldPlaying ? nullptr : GameHostLoopInternal::findSceneSubsystem();
            if ( pScenes != nullptr && pScenes->isWorldPlaying() )
                pScenes->setScenePlaying( false );
        }
        if ( bSuspendGame )
            destroyGameInstance( bReleaseAPITable );
        return true;
    }

    bool GameHostLoop::restartGame( const GameInstanceEndedDelegate& onInstanceEnded )
    {
        if ( _game == nullptr )
        {
            SW_LOG_ERROR_ID( "GameHostLoop.RestartGameNoGameInstance", "restartGame: there is no game instance to restart" );
            return false;
        }
        flushRenderWorkers( FlushReason::Restart );
        destroyGameInstance( false );
        SceneSubsystem& sceneManager = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>();
        sceneManager.closeLoadedScenes();
        // 앞 게임의 되찾지 못한 스냅숏도 함께 버린다 — 남기면 다음 리로드가 새 게임에 앞 게임의 상태를 얹고, 앞 실패가 건 씬 저장 막기가 새 게임에도 남는다.
        if ( IModuleStateTable* const pStateStore = engine::EngineScopeUtil::findSubsystem<IModuleStateTable>() )
        {
            vector<uint8> listDiscarded;
            (void)pStateStore->take( kGameStateKey, listDiscarded ); // 맡긴 것이 없으면 버릴 것도 없다
        }
        sceneManager.setSaveBlockReason( {} );
        // 기동처럼 월드를 플레이 전으로 두고 새 게임을 세운다 — 다음 `beginFrame` 이 켠다. 켜 둔 채면 게임이 세우는 오브젝트가 하나씩 플레이를 시작해
        // 기동(다 세운 뒤 한꺼번에 `beginPlay`)과 컴포넌트 틱 순서가 달라지고, 그림이 한 프레임 어긋난다(벤치 kaykit 의 애니메이션 알림).
        if ( _hostModule == nullptr || _hostModule->canControlWorldPlay() == false )
            sceneManager.setScenePlaying( false );
        // 게임과 함께 사라져야 하는 엔진 · 모듈 상태를 비운다 — 씬이 내려간 뒤라 컴포넌트가 놓으며 남긴 것까지 비운다.
        engine::EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary::Ended );
        engine::EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary::Starting );
        if ( onInstanceEnded.isBound() )
            onInstanceEnded();
        if ( createGameInstance() == false )
        {
            SW_LOG_ERROR_ID( "GameHostLoop.RestartGameGameInstanceCould", "restartGame: the game instance could not be created again" );
            return false;
        }
        SW_LOG_INFO_ID( "GameHostLoop.GameInstanceRestarted", "Game instance restarted" );
        return true;
    }

    bool GameHostLoop::captureGameState()
    {
        if ( _game == nullptr || _gameAPI.serializeState == nullptr )
            return true;

        // 모듈이 직렬화를 한 번 돌리고 크기가 정해진 뒤 싱크로 버퍼를 받는다. 실패하면 이전 저장본을 그대로 둔다.
        vector<uint8>                  bytes;
        const GameAPI::StateBufferSink sink{ &bytes, &GameHostLoopInternal::allocateStateBuffer };
        if ( _gameAPI.serializeState( _game, &sink ) == false )
            return false;
        if ( bytes.empty() )
            return true;
        // 호스트 범위를 세우는 곳(`HostLaunch::initializeHostScope`)이 App · Server 모두 칸을 건다 — 없으면 호스트 결함이라 리로드 앞에서 멈춘다.
        IModuleStateTable* const pStateStore = engine::EngineScopeUtil::findSubsystem<IModuleStateTable>();
        if ( pStateStore == nullptr )
        {
            SW_LOG_ERROR_ID( "GameHostLoop.CaptureGameStateNoStore", "The host scope has no IModuleStateTable - the game state cannot be carried across the reload" );
            return false;
        }
        pStateStore->store( kGameStateKey, std::move( bytes ) );
        return true;
    }

    void GameHostLoop::restoreGameState()
    {
        if ( _game == nullptr )
            return;
        // 복원할 것이 없으면(상태 직렬화가 없는 게임, 스냅샷이 비었다) 막을 이유도 없다. 상태 직렬화가 없는 게임이면 칸에서 꺼내지 않는다(다음 리로드까지 남는다).
        IModuleStateTable* const pStateStore = engine::EngineScopeUtil::findSubsystem<IModuleStateTable>();
        vector<uint8>            listSavedState;
        const bool               bHasSavedState = _gameAPI.deserializeState != nullptr && pStateStore != nullptr &&
                                                  pStateStore->take( kGameStateKey, listSavedState ) && listSavedState.empty() == false;
        if ( bHasSavedState )
        {
            if ( _gameAPI.deserializeState( _game, listSavedState.data(), static_cast<uint32>( listSavedState.size() ) ) == false )
            {
                SW_LOG_ERROR_ID( "GameHostLoop.FailedRestoreGameState", "Failed to restore game state — keeping saved state for subsequent reload." );
                pStateStore->store( kGameStateKey, std::move( listSavedState ) ); // 꺼내며 비운 칸을 되돌린다 — 저장 막기도 그대로 둔다
                return;
            }
            SW_LOG_INFO_ID( "GameHostLoop.GameObjectStateRestored", "Scene object state restored from %# bytes.", listSavedState.size() );
        }
        if ( SceneSubsystem* const pScenes = GameHostLoopInternal::findSceneSubsystem() )
            pScenes->setSaveBlockReason( {} );
    }

    bool GameHostLoop::applyPendingDeviceChange( QuitRequestSubsystem& quitRequest )
    {
        if ( _pEngineRenderer == nullptr )
            return true; // 렌더러가 없는 호스트(전용 서버)는 장치가 없다
        DeviceChangeSequence sequence;
        // API 표는 놓지 않는다. 모듈을 언로드하지 않고 같은 표로 다시 만든다(편집기는 리로드와 같은 길로 상태를 맡겼다 되찾는다 — `IModuleStateTable`).
        sequence._suspendModules  = SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
        { suspendModules( ModuleScope::Both, false, FlushReason::BackendSwap ); } );
        sequence._recreateModules = SW_DELEGATE_LAMBDA( Delegate<bool()>, [this]()
        {
            // 기동과 같은 순서다. 게임이 먼저 스폰되고 호스트 모듈(에디터)이 그 타입과 서비스를 본다. 하나가 실패해도 다른 하나는 세운다(끝내기 전 로그가 둘 다 남는다).
            const bool bGameRecreated = recreateGameInstance();
            const bool bHostRecreated = _hostModule == nullptr || _hostModule->recreate();
            return bGameRecreated && bHostRecreated;
        } );
        return sequence.apply( *_pEngineRenderer, quitRequest );
    }

    bool GameHostLoop::recreateGameInstance()
    {
        // 테이블이 비었으면(앞 바인딩 실패) 리로드 경로가 모듈 핸들로 다시 바인딩한다. 핸들은 모듈 수명을 아는 이 클래스가 찾는다(배포는 정적 링크라 nullptr).
        if ( _gameAPI.create == nullptr || _gameAPI.initialize == nullptr )
        {
            const expected<void> started = onAfterGameReload( getLoadedModuleHandle( sw::config::kTargetGameModule ) );
            if ( started.has_value() == false )
                SW_LOG_ERROR_ID( "GameHostLoop.GameNotRecreated", "The game could not be created again after the device change: %#", started.error() );
            return started.has_value();
        }

        if ( createGameInstance() == false )
            return false;

        restoreGameState();
        return true;
    }

    // ======================================================================
    // 인스턴스 생성과 파괴. 리로드 경로와 RHI 핫스왑 경로가 같은 코드를 쓴다.
    // ======================================================================

    void GameHostLoop::fillModuleSubsystemScope( SubsystemCollection& outScope, bool bGameModule ) const
    {
        engine::EngineScopeUtil::getRegistrationList().linkModuleSubsystems( outScope, bGameModule );
        // 모듈이 공개한 서브시스템(`SW_MODULE_SUBSYSTEM` — GameFramework 의 암호 제공자 …)은 목록의 행이 아니다. 모듈 범위의 부모를 그 창구로 두어 타입으로 찾게 한다 —
        // 호스트 범위 자체를 부모로 두면 게임 모듈이 호스트 전용 서비스까지 본다. 에디터 모듈의 창구는 호스트 모듈에 보인다고 스스로 선언한 서브시스템
        // (`SubsystemVisibility::HostOnly`: 설정 테이블, 개발 도구의 HUD · 리로드 집계 …)도 보므로 손 목록이 없다.
        const ModuleRegistrationHostSubsystem* const pRegistrationHost = engine::EngineScopeUtil::findSubsystem<ModuleRegistrationHostSubsystem>();
        if ( pRegistrationHost == nullptr )
            outScope.setParentScope( nullptr );
        else
            outScope.setParentScope( bGameModule ? &pRegistrationHost->getMountedLocator() : &pRegistrationHost->getHostModuleLocator() );
        // 리로드 · 인스턴스 재생성 사이에 데이터를 맡기는 호스트 칸 — 게임 · 에디터 모듈 모두 쓴다. 호스트 범위를 세우는 곳(`HostLaunch::initializeHostScope`)이
        // App · Server 모두 건다 — 없으면 호스트 결함이다.
        IModuleStateTable* const pStateStore = engine::EngineScopeUtil::findSubsystem<IModuleStateTable>();
        if ( pStateStore == nullptr )
            SW_LOG_ERROR_ID( "GameHostLoop.HostScopeNoIModuleStateTable", "The host scope has no IModuleStateTable - module state is not carried across reloads" );
        else
            (void)outScope.registerBorrowed( pStateStore );
        // 서버 키트 창구 — 전용 서버(Server)만 호스트 범위에 건다. 게임 서버 코드가 키트 인터페이스(백필 …)를 찾는다. 창구는 호스트 소유라 리로드에 매달리지 않는다.
        IServerKitLocator* const pKitLocator = engine::EngineScopeUtil::findSubsystem<IServerKitLocator>();
        if ( bGameModule && pKitLocator != nullptr )
            (void)outScope.registerBorrowed( pKitLocator );
        // 호스트 전용 서비스 — 에디터 모듈만 찾는다(게임 모듈의 범위에는 걸지 않는다).
        if ( bGameModule == false )
            (void)outScope.registerBorrowed( _moduleLoader->findModuleCompiler() ); // 엔진 행과 타입이 달라 겹치지 않는다(없으면 걸지 않는다) — 서브시스템이 아니라 적재기의 멤버라 직접 건다
    }

    void GameHostLoop::relinkModuleSubsystems( void ( *registerService )( const ISubsystemLocator* pService ), unique_ptr<SubsystemCollection>& inoutServices, bool bGameModule ) const
    {
        if ( registerService == nullptr )
            return;

        // 새 범위를 채워 넘긴 뒤에 앞 범위를 놓는다 — 모듈이 앞 범위를 들고 있는 동안 사라지지 않게.
        unique_ptr<SubsystemCollection> services = make_unique<SubsystemCollection>();
        fillModuleSubsystemScope( *services, bGameModule );
        registerService( services.get() );
        inoutServices = std::move( services );
    }

    void GameHostLoop::destroyGameInstance( bool bReleaseAPITable )
    {
        ModuleInstanceUtil::destroyInstance( _gameAPI, _game, bReleaseAPITable, [this]()
        { _moduleLoader->unregisterModuleTypes( sw::config::kTargetGameModule ); } );
        // 게임 컴포넌트를 모든 씬에서 제거했다. 복원할 때까지(`restoreGameState`) 씬을 저장하면 그것들이 빠진 채 저장된다. 리로드가 실패하거나
        // 중단되면 복원하는 쪽이 오지 않으므로 여기서 막는다. 정적 링크(배포 · 웹 · Android 개발)는 다시 올 리로드도 없다.
        SceneSubsystem* const pScenes = bReleaseAPITable && build::kStaticModules == false ? GameHostLoopInternal::findSceneSubsystem() : nullptr;
        if ( pScenes != nullptr )
            pScenes->setSaveBlockReason( "the game module's components were removed for a reload and have not been restored yet" );
    }

    bool GameHostLoop::createGameInstance()
    {
        // RHI 를 받은 호스트(App)는 디바이스가 있어야 만든다. 전용 서버는 RHI 가 없고 게임을 디바이스 없이 만든다.
        const auto linkGameSubsystemSlots = [this]()
        { relinkModuleSubsystems( _gameAPI.registerService, _gameServices, true ); }; // 게임에 허용된 것만 건다
        const auto initializeGame = [this]( void* pHandle )
        { return _gameAPI.initialize( pHandle, _pWindow ); };
        return ModuleInstanceUtil::createInstance( _gameAPI, _game, linkGameSubsystemSlots, initializeGame, _pRHI, _pRHI != nullptr, "Game" );
    }
} // namespace sw
