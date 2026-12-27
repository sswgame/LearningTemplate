#include "pch.h"

#include "Engine/World/Scene/SceneSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Diagnostics/ScopedTimer.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Asset/PreloadJob.h"
#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetWriteKey.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/ISceneRenderBinding.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneLaunchVariables.h"
#include "Engine/World/Scene/ScenePlaySnapshot.h"
#include "Engine/World/Scene/ScenePreloadList.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        constexpr int32 kPreloadAheadFrames             = 3600; ///< 열기 전에 미리 읽은 씬을 붙드는 기본 프레임 수(60 fps 1 분)
        constexpr int32 kRegisterBudgetMicrosecondsBase = 4000; ///< 받은 씬의 등록에 프레임마다 쓰는 기본 시간(60 fps 프레임의 4 분의 1)
        constexpr int32 kPreloadAheadCount              = 4;    ///< 함께 미리 읽어 두는 씬의 기본 수
        constexpr int32 kMaxPreloadAheadCount           = 64;
    } // namespace

    /**
     * @brief `"-gv_firstScene=<guid:… 나 에셋 경로>"` 인자입니다. 팩 설정(gamesettings)의 시작 씬 대신 이 씬을 처음 엽니다(읽는 곳은 게임 프레임워크의 `GameSceneSubsystem`).
     * @details 배포 전용 서버가 띄울 맵을 고르는 길이라 배포에도 있다(언리얼 `Server.exe <맵>` · 실행 인자 URL 의 맵 자리, `gv_netConnectAddress` 와 같은 일반 변수).
     *          에디터 새 창 플레이 · 멀티 프로세스 재생 · 시나리오(`<Launch>`)도 이것으로 시작 씬을 준다 — 게임 모듈을 링크하지 않는 쪽도 쓰므로 엔진에 둔다.
     * @note PowerShell 은 점이 든 인자를 쪼개므로 따옴표로 감싸야 한다.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_firstScene, "", "팩 설정의 시작 씬 대신 처음 열 씬 (guid: 참조나 에셋 경로, 비우면 사용 안 함)" );
    SW_GLOBAL_VARIABLE( bool, gv_scenePreload, true, "씬 로드 요청 때 쿠킹이 구운 프리로드 목록(<씬>.preload.json)의 파일을 미리 읽는다 (끄면 씬이 에셋을 잡을 때 읽는다)" );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadInFlight, 8, "씬 프리로드가 한 번에 걸어 두는 읽기 요청 수 (프레임에 IO 를 몰지 않는 예산)", 1, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadPinMegabytes, 256, "씬 프리로드가 캐시에 붙드는 에셋 바이트 합의 상한 (MB, 넘으면 오래 안 쓴 것부터 놓는다)", 0, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadHoldFrames, 120, "로드가 끝난 뒤 프리로드를 붙들고 있는 프레임 수 (씬이 에셋을 잡을 시간)", 0, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadAheadFrames, kPreloadAheadFrames, "열기 전에 미리 읽은 씬(preloadScene)을 열지 않고 붙들고 있는 프레임 수 (지나면 놓는다)", 0, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadAheadCount, kPreloadAheadCount, "함께 미리 읽어 두는 씬 수의 상한 (씬마다 붙드는 예산은 gv_scenePreloadPinMegabytes)", 1, kMaxPreloadAheadCount );
    // 언리얼 PIE 가 에디터 데이터로 World Partition 을 스트리밍하는 자리 — 셀은 쿠킹본에만 있어 소스 콘텐츠 실행(개발 · 시나리오)은 셀 경계를 밟지 못한다.
    SW_GLOBAL_VARIABLE( bool, gv_sceneStreamSourceCells, false, "스트리밍하는 씬을 소스(XML)로 열 때 쿠커처럼 메모리에서 셀로 나눠 스트리밍한다 (쿠킹본은 이미 셀이 있다)" );
    SW_GLOBAL_VARIABLE( int32, gv_sceneRegisterComponentsPerFrame, 2000, "비동기로 지은 씬을 받을 때 프레임마다 부르는 컴포넌트 등록 · 로드 뒤 처리 수 (0 = 한 프레임에 모두)" );
    // 개수만으로는 hub_portals 의 등록 한 번이 8 ~ 21 ms 였다(2000 개 안에 다 들었다) — 언리얼 `s.AsyncLoadingTimeLimit`(5 ms) 처럼 시간으로도 끊는다.
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_sceneRegisterBudgetMicroseconds, kRegisterBudgetMicrosecondsBase, "비동기로 지은 씬을 받을 때 프레임마다 컴포넌트 등록 · 로드 뒤 처리에 쓰는 시간 (마이크로초, 0 = 시간 한도 없음)", 0, MathUtil::kMaxInt32 );

    SceneSubsystem::SceneSubsystem()
        : _listLoadedScene{}
        , _pActiveScene{ nullptr }
        , _listPreviewScene{}
        , _pFocusedScene{ nullptr }
        , _sceneSerialAllocator{}
        , _previewKeyAllocator{}
        , _bWorldPlaying{ SW_FALSE }
        , _bShutDown{ SW_FALSE }
        , _bRestartLoad{ SW_FALSE }
        , _sceneGeneration{ 0 }
        , _pRenderBinding{ nullptr }
        , _services{ SceneEngineSubsystems::makeFromBoundEngine() }
        , _asyncLoad{ sw::make_shared<AsyncSceneLoadState>() }
        , _queuedPath{}
        , _inFlightPath{}
        , _inFlightKind{ SceneLoadKind::Travel }
        , _queuedKind{ SceneLoadKind::Travel }
        , _chunkWaitPath{}
        , _queuedPromise{}
        , _bLoadInFlight{ false }
        , _loadHandle{}
        , _loadStage{}
        , _saveBlockReason{}
        , _onGameObjectsInvalidated{}
        , _onSceneLoadRequested{}
        , _onWorldPlayChanged{}
        , _onSceneActivated{}
        , _netLink{}
        , _pScenePreload{}
        , _preloadHeldFrames{ 0 }
        , _listAheadPreload{}
        , _leakCheck{}
        , _heldPlaySnapshot{}
        , _activeUpdateHolds{ SW_DELEGATE_LAMBDA( SubscriptionList<>::ReleaseFunction, [this]( uint64 )
    { --_activeUpdateHoldCount; } ) }
    {
        _asyncLoad->_services = _services;
    }

    SceneSubsystem::~SceneSubsystem()
    {
        shutdown();
    }

    void SceneSubsystem::stashPlaySnapshot( unique_ptr<ScenePlaySnapshot> snapshot )
    {
        _heldPlaySnapshot = std::move( snapshot );
    }

    unique_ptr<ScenePlaySnapshot> SceneSubsystem::takePlaySnapshot()
    {
        return std::move( _heldPlaySnapshot );
    }

    /**
     * @brief 묶인 표의 씬 쪽 묶음을 읽어 매니저를 초기화하고 비동기 로드 슬롯을 준비합니다.
     */
    SubsystemInitResult SceneSubsystem::initializeSubsystem()
    {
        _services = SceneEngineSubsystems::makeFromBoundEngine();
        if ( _asyncLoad == nullptr )
            _asyncLoad = sw::make_shared<AsyncSceneLoadState>();
        _asyncLoad->_services = _services;
        _asyncLoad->_bReady.store( false, std::memory_order_release );
        _asyncLoad->_bAccepting.store( true, std::memory_order_release );
        {
            ScopedLock<mutex> lock{ _asyncLoad->_mutex };
            _asyncLoad->_scene.reset();
        }
        _bLoadInFlight = false;
        _queuedPath.clear();
        _bShutDown = SW_FALSE;

        SW_LOG_INFO_ID( "SceneSubsystem.Initialized", "Initialized." );
        return SubsystemInitResult::Succeeded;
    }

    void SceneSubsystem::shutdownSubsystem()
    {
        shutdown(); // 종료도 알린다(구독자가 씬 오브젝트를 가리키는 기록을 비운다)
    }

    void SceneSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        // 끝난 게임의 영속 오브젝트(플레이어 · 음악)를 타이틀 · 다음 게임의 씬으로 옮기지 않는다 — 옮기면 새 게임이 세운 것과 겹친다.
        if ( boundary == GameInstanceBoundary::Ended )
            _listPersistentObjectID.clear();
    }

    const utf8* SceneSubsystem::findGameInstanceStateName() const
    {
        return _listPersistentObjectID.empty() ? nullptr : "objects kept across scenes";
    }

    /**
     * @brief 진행 중인 비동기 로드가 끝나기를 기다린 뒤 로드된 씬을 모두 해제합니다.
     */
    void SceneSubsystem::shutdown()
    {
        if ( _bShutDown == SW_TRUE )
            return;
        _bShutDown = SW_TRUE;   // 세운 관리자는 늘 쓸 수 있다(생성자가 다 준비한다) — 초기화를 부르지 않은 관리자도 똑같이 로드를 거두고 씬을 내린다
        _pScenePreload.reset(); // 붙든 에셋을 에셋 매니저가 살아 있는 동안 놓는다
        _listAheadPreload.clear();
        // 도는 로드를 기다려 거두고 대기열 · 청크 대기의 약속을 빈 핸들로 채운다(기다리는 쪽이 끝나지 않는 future 를 쥐지 않는다). 그 뒤로는 새 로드를 받지 않는다.
        cancelPendingAsyncLoads();
        if ( _asyncLoad != nullptr )
            _asyncLoad->_bAccepting.store( false, std::memory_order_release );
        // 미리보기 씬이 먼저다 — 로드된 씬과 서비스를 공유하지 않지만, 내리는 순서를 만든 순서의 역으로 둔다.
        while ( _listPreviewScene.empty() == false )
        {
            (void)destroyPreviewScene( _listPreviewScene.back()._scene.get() );
        }
        _pFocusedScene = nullptr;
        // 플레이는 알리는 길(`setScenePlaying`)로 끝낸다. 구독자가 끝 알림을 받고, 영속 표시도 여기서 잊는다(다시 연 매니저의 새 씬에서 같은 id 의 남의 오브젝트를 옮기지 않게).
        // 활성은 씬을 내리기 전에 비운다. 그래서 onEndPlay 는 아직 살아 있는 씬을 본다.
        setScenePlaying( false );
        activateScene( nullptr );
        // 씬 정리는 소멸자 한 곳이 한다. 자리를 먼저 비운 채 소멸시켜, 소멸 중의 조회가 지우는 중인 목록을 보지 않게 한다.
        for ( unique_ptr<Scene>& scene : _listLoadedScene )
        {
            scene.reset();
        }
        _listLoadedScene.clear();
        broadcastGameObjectsInvalidated();
        SW_LOG_INFO_ID( "SceneSubsystem.ShutDown", "Shut down." );
    }

    Scene* SceneSubsystem::createScene( string_view name )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        return applyScene( sw::make_unique<Scene>( name, _services ), SceneRole::Loaded );
    }

    Scene* SceneSubsystem::createEmptyActiveScene( string_view name )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        return applyScene( sw::make_unique<Scene>( name, _services ), SceneRole::Active );
    }

    void SceneSubsystem::closeLoadedScenes()
    {
        cancelPendingAsyncLoads();
        _listAheadPreload.clear();
        _listPersistentObjectID.clear();
        if ( _listLoadedScene.empty() )
            return;
        // 씬을 바꿀 때(`applyScene`)와 같은 순서 — 활성을 비우고 알린 뒤 내린다. 덧붙여 연 씬도 앞 게임의 것이다.
        activateScene( nullptr );
        ++_sceneGeneration;
        broadcastGameObjectsInvalidated();
        while ( _listLoadedScene.empty() == false )
        {
            unloadScene( _listLoadedScene.back().get() );
        }
        if ( _services._pAssetManager != nullptr )
        {
            _services._pAssetManager->clearStreamingCompletionRecord();
            (void)_services._pAssetManager->collectUnusedAssets( 0 );
        }
    }

    Scene* SceneSubsystem::applyScene( unique_ptr<Scene> scene, SceneRole role )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        Scene* const          pScene = scene.get();
        pScene->setHandleSerial( _sceneSerialAllocator.allocate() );
        // 하위 구간은 `GT.Scene.transitions.apply` 봉우리(결정적 실행은 등록을 여기서 한 번에 한다)를 등록 · 기본값 · 시작 · 내리기로 가른다.
        {
            SW_PROFILE_SCOPE( "GT.Scene.apply.register" );
            pScene->finishHeldRegistration(); // 워커에서 지은 씬의 등록 · 로드 뒤 처리(게임 스레드) — 기본값 걸기 · 카메라 고르기가 레지스트리를 본다
        }
        // 기본 머티리얼 · 기본 카메라 · 메시 기본값을 건다(디바이스가 없는 테스트는 건너뛴다). 머티리얼 없는 메시가 그려지려면 필요하다.
        if ( _pRenderBinding != nullptr )
        {
            SW_PROFILE_SCOPE( "GT.Scene.apply.defaults" );
            if ( pScene->initialize() == false )
                SW_LOG_WARNING_ID( "SceneSubsystem.SceneCouldNotAcquire", "Scene '%#' could not acquire its default material", pScene->getName() );
            _pRenderBinding->applySceneDefaults( *pScene );
        }
        if ( role == SceneRole::Preview )
        {
            _listPreviewScene.push_back( PreviewSceneEntry{ _previewKeyAllocator.allocate(), std::move( scene ), ScenePreviewPolicy{} } );
            return pScene;
        }

        Scene* const pPrevious = _pActiveScene;
        _listLoadedScene.push_back( std::move( scene ) );
        if ( role == SceneRole::Loaded && pPrevious != nullptr )
            return pScene;

        {
            SW_PROFILE_SCOPE( "GT.Scene.apply.activate" ); // 나가는 씬의 endPlay · 들어오는 씬의 beginPlay
            activateScene( pScene );
        }
        ++_sceneGeneration;
        if ( role == SceneRole::Loaded )
            return pScene;

#if defined( SW_DO_CHECKS )
        _activeLoadDuration = nullopt; // 비동기 읽기로 바꾼 씬은 부른 쪽이 다시 적는다
#endif
        broadcastGameObjectsInvalidated();
        if ( pPrevious != nullptr )
        {
            SW_PROFILE_SCOPE( "GT.Scene.apply.unload" );
            unloadScene( pPrevious );
        }
        if ( _services._pAssetManager != nullptr )
        {
            _services._pAssetManager->clearStreamingCompletionRecord();
            // 나간 씬만 쓰던 에셋은 유예 없이 거둔다(들어온 씬이 이미 잡은 것은 남는다).
            if ( pPrevious != nullptr )
                (void)_services._pAssetManager->collectUnusedAssets( 0 );
        }
        return pScene;
    }

    /**
     * @brief 씬 파일을 워커 스레드에서 비동기로 로드하도록 요청하고 TaskFuture<SceneHandle> 를 반환합니다.
     */
    TaskFuture<SceneHandle> SceneSubsystem::loadSceneAsync( string_view path, SceneLoadKind kind )
    {
        if ( path.empty() )
        {
            SW_LOG_WARNING_ID( "SceneSubsystem.RequestLoadFutureEmptyPath", "loadSceneAsync: empty path" );
            return {};
        }
        if ( _asyncLoad == nullptr || _asyncLoad->_bAccepting.load( std::memory_order_acquire ) == false )
        {
            SW_LOG_WARNING_ID( "SceneSubsystem.RequestLoadFutureManagerShuttingDown", "loadSceneAsync: manager is shutting down" );
            return {};
        }
        // 씬은 모든 타입 공급자가 등록을 끝낸 뒤(기동 단계 `ModuleLoadStage`)에만 읽는다. 그 전에 지으면 아직 오르지 않은 모듈의 컴포넌트가
        // `MissingComponent` 로 지어지고, 그 씬을 저장하면 그대로 남는다.
        // 타입 표를 받지 못한 매니저도 같은 이유로 거절한다 — 무엇으로 지을지 모른다.
        if ( _services._pTypeRegistry == nullptr || _services._pTypeRegistry->isEveryModuleTypeRegistered() == false )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SceneRequestedBeforeEvery", "Scene '%#' was requested before every module registered its types - refused (load it after the ModuleLoadStage startup step)", path );
            return {};
        }

        bool bExpected{ false };
        if ( _bLoadInFlight.compare_exchange_strong( bExpected, true ) == false )
        {
            // 대기열은 한 자리다. 앞에 있던 요청은 여기서 밀려나므로 그 요청자에게 실패를 알린다.
            discardQueuedRequest();

            // 도는 로드가 다른 경로면 그 결과는 어차피 버린다(`updateTransitions` 의 대기열 처리) — 끝까지 짓지 않게 멈춘다. 멈춘 로드는 빈 결과를 내고
            // 그 뒤 대기열을 띄운다. 언리얼 `FlushAsyncLoading` 이 아니라 `CancelAsyncLoading` 자리다.
            if ( PathUtil::isSameAssetID( _inFlightPath, path ) == false ) // 씬 경로는 에셋 id 다
                _asyncLoad->_stop.requestStop();

            _queuedPath    = path;
            _queuedKind    = kind;
            _queuedPromise = TaskPromise<SceneHandle>{};
            SW_LOG_TRACE_ID( "SceneSubsystem.AsyncLoadFlightQueued", "Async load in flight — queued '%#'", path );
            TaskFuture<SceneHandle> queuedFuture = _queuedPromise.getFuture();
            _onSceneLoadRequested.broadcast( _queuedPath, kind, queuedFuture );
            return queuedFuture;
        }

        // `TaskPromise` 는 공유 상태를 가리키는 핸들이라 복사해도 같은 약속이다. 여기서 복사해 넘기고 원본으로 future 를 뽑는다.
        TaskPromise<SceneHandle> promise{};
        TaskFuture<SceneHandle>  future = promise.getFuture();
        // 띄우기 앞에 알린다 — 워커가 파일을 읽기 시작한 뒤에는 구독한 쪽이 "읽기 전" 의 디스크를 볼 수 없다. 띄우지 못하면 `dispatchLoad` 가 약속을 빈 핸들로 끝낸다.
        _onSceneLoadRequested.broadcast( string( path ), kind, future );
        if ( dispatchLoad( path, promise, kind ) == false )
            return {};
        return future;
    }

    bool SceneSubsystem::dispatchLoad( string_view path, TaskPromise<SceneHandle> promise, SceneLoadKind kind )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        // 로드를 띄울 곳(태스크)과 지을 표(타입)가 없으면 띄우지 않는다. 기다리는 쪽에는 실패로 알린다.
        if ( _services._pTaskManager == nullptr || _services._pTypeRegistry == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SceneCannotLoadedScene", "Scene '%#' cannot be loaded - the scene manager has no task manager or type registry", path );
            _bLoadInFlight.store( false, std::memory_order_release );
            promise.setValue( SceneHandle{} );
            return false;
        }
        // 씬이 쓰는 미룬 청크(씬 청크 · 공유 청크)가 마운트될 때까지 로드를 띄우지 않는다 — 씬 파일 · 쿠킹본 · 에셋이 그 청크에 있다.
        if ( _services._pAssetManager != nullptr )
        {
            const AsyncLoadState chunks = _services._pAssetManager->prepareSceneChunks( path );
            if ( chunks == AsyncLoadState::Failed )
            {
                SW_LOG_ERROR_ID( "SceneSubsystem.SceneChunksFailed", "Scene '%#' cannot be loaded - a pack chunk it needs could not be fetched or mounted", path );
                _bLoadInFlight.store( false, std::memory_order_release );
                promise.setValue( SceneHandle{} );
                return false;
            }
            if ( chunks == AsyncLoadState::Pending )
            {
                _bLoadInFlight.store( true, std::memory_order_release );
                _asyncLoad->_bReady.store( false, std::memory_order_release );
                _asyncLoad->_promise = std::move( promise );
                _inFlightPath        = path;
                _inFlightKind        = kind;
                _chunkWaitPath       = path;
                SW_LOG_TRACE_ID( "SceneSubsystem.WaitingForChunks", "dispatchLoad: '%#' waits for its pack chunks", path );
                return true;
            }
        }
        _bLoadInFlight.store( true, std::memory_order_release );
        _asyncLoad->_bReady.store( false, std::memory_order_release );
        _asyncLoad->_promise             = std::move( promise );
        _asyncLoad->_typeTableGeneration = _services._pTypeRegistry->getGeneration();
        _asyncLoad->_stop                = StopSource{}; // 앞 로드가 밀려나며 올린 중단을 물려받지 않는다
#if defined( SW_DO_CHECKS )
        _loadStartTime = MonotonicClock::now();
#endif
        _inFlightPath = path;
        _inFlightKind = kind;
        SW_LOG_TRACE_ID( "SceneSubsystem.DispatchLoad", "dispatchLoad: %#", path );

        shared_ptr<AsyncSceneLoadState> loadState = _asyncLoad;
        _loadHandle                               = _services._pTaskManager->emplaceTask(
            "SceneLoadAsync",
            SW_DELEGATE_FUNCTION( TaskArgsDelegate, SceneSubsystem::loadSceneAsyncJob ),
            TaskArgs::make( loadState, string( path ), _asyncLoad->_stop.getToken() ) );

        _services._pTaskManager->addToTaskGroup( _loadStage, _loadHandle, "SceneLoadAsync" ); // 제출 전에 넣는다
        _loadHandle.submit();
        if ( _loadHandle.isValid() == false )
        {
            _bLoadInFlight.store( false, std::memory_order_release );
            _asyncLoad->_promise.setValue( SceneHandle{} );
            return false;
        }
        beginScenePreload( path );
        return true;
    }

    unique_ptr<PreloadJob> SceneSubsystem::createScenePreload( string_view path ) const
    {
        if ( gv_scenePreload == false )
            return nullptr;
        // 목록은 쿠킹이 굽는다 — 쿠킹 전 Dev 실행은 목록이 없고, 그 씬은 예전처럼 에셋을 잡을 때 읽는다.
        const string listPath = ScenePreloadList::makeListPath( path );
        if ( listPath.empty() || AssetIO::hasAsset( AssetID{ listPath } ) == false )
            return nullptr;
        vector<string> listAsset;
        if ( ScenePreloadList::read( AssetID{ listPath }, listAsset ) == false )
            return nullptr; // 읽지 못한 이유는 읽기가 남겼다. 로드는 그대로 간다
        return createScenePreload( std::move( listAsset ) );
    }

    unique_ptr<PreloadJob> SceneSubsystem::createScenePreload( vector<string> listAsset ) const
    {
        if ( listAsset.empty() )
            return nullptr;
        unique_ptr<PreloadJob> pPreload = make_unique<PreloadJob>( std::move( listAsset ), Priority::Normal, static_cast<uint32>( static_cast<int32>( gv_scenePreloadInFlight ) ) );
        if ( _services._pAssetManager != nullptr )
            pPreload->enablePinning( *_services._pAssetManager, static_cast<uint64>( static_cast<int32>( gv_scenePreloadPinMegabytes ) ) * constant::memory::kBytesPerMegabyte );
        return pPreload;
    }

    void SceneSubsystem::beginCollectedScenePreload()
    {
        vector<string> listAsset;
        {
            ScopedLock<mutex> lock{ _asyncLoad->_mutex };
            listAsset.swap( _asyncLoad->_listPreloadAsset );
        }
        // 쿠킹 목록 · 앞선 미리 읽기가 이미 섰거나 다른 씬이 대기열에 들었으면(이 결과를 버린다) 세우지 않는다.
        const bool bBegin = listAsset.empty() == false && _pScenePreload == nullptr && _queuedPath.empty();
        if ( bBegin == false )
            return;
        _pScenePreload     = createScenePreload( std::move( listAsset ) );
        _preloadHeldFrames = 0;
        // 첫 요청을 지금 낸다 — 등록을 한 프레임에 다 부르면(결정적 실행) 다음 프레임의 `updateScenePreload` 는 등록 훅의 동기 로드보다 늦다.
        AssetStreamingQueueSubsystem* const pQueue = engine::findSubsystem<AssetStreamingQueueSubsystem>();
        if ( pQueue != nullptr && _pScenePreload != nullptr )
            _pScenePreload->update( *pQueue );
    }

    void SceneSubsystem::beginScenePreload( string_view path )
    {
        _preloadHeldFrames = 0;
        // 미리 읽던 씬이면 그 세트를 이어받고, 다른 씬이면 놓는다 — 붙든 파일이 새 씬의 몫을 밀어내지 않게.
        _pScenePreload.reset();
        for ( AheadPreload& ahead : _listAheadPreload )
        {
            if ( ahead._path == path )
                _pScenePreload = std::move( ahead._pJob );
        }
        if ( _pScenePreload == nullptr )
            _pScenePreload = createScenePreload( path );
        _listAheadPreload.clear();
    }

    ScenePreloadResult SceneSubsystem::preloadScene( string_view path )
    {
        for ( AheadPreload& ahead : _listAheadPreload )
        {
            if ( ahead._path != path )
                continue;
            ahead._heldFrames = 0;
            return ScenePreloadResult::Reading;
        }
        const bool bFull = _listAheadPreload.size() >= static_cast<size_t>( static_cast<int32>( gv_scenePreloadAheadCount ) );
        size_t     oldest{ 0 };
        if ( bFull )
        {
            for ( size_t index = 1; index < _listAheadPreload.size(); ++index )
            {
                if ( _listAheadPreload[index]._heldFrames > _listAheadPreload[oldest]._heldFrames )
                    oldest = index;
            }
            // 1 은 직전 프레임에 청했고 이번 프레임의 차례가 아직 오지 않은 칸이다. 목록을 열기 전에 거절해야 프레임마다 다시 읽지 않는다.
            if ( _listAheadPreload[oldest]._heldFrames <= 1 )
                return ScenePreloadResult::NoSlot;
        }
        unique_ptr<PreloadJob> pJob = createScenePreload( path );
        if ( pJob == nullptr )
            return ScenePreloadResult::NoList;
        if ( bFull )
            VectorUtil::removeAtSwap( _listAheadPreload, oldest );
        _listAheadPreload.push_back( AheadPreload{ string( path ), std::move( pJob ), 0 } );
        return ScenePreloadResult::Reading;
    }

    bool SceneSubsystem::isScenePreloadDone( string_view path ) const
    {
        for ( const AheadPreload& ahead : _listAheadPreload )
        {
            if ( ahead._path == path )
                return ahead._pJob->isComplete();
        }
        return true;
    }

    void SceneSubsystem::updateScenePreload()
    {
        AssetStreamingQueueSubsystem* const pQueue    = engine::findSubsystem<AssetStreamingQueueSubsystem>();
        const uint32                        maxFrames = static_cast<uint32>( static_cast<int32>( gv_scenePreloadAheadFrames ) );
        for ( AheadPreload& ahead : _listAheadPreload )
        {
            if ( pQueue != nullptr )
                ahead._pJob->update( *pQueue );
            ++ahead._heldFrames;
        }
        VectorUtil::removeIf( _listAheadPreload, [maxFrames]( const AheadPreload& ahead )
        { return ahead._heldFrames >= maxFrames; } );
        if ( _pScenePreload == nullptr )
            return;
        if ( pQueue != nullptr )
            _pScenePreload->update( *pQueue );
        if ( _bLoadInFlight.load( std::memory_order_acquire ) )
            return;
        ++_preloadHeldFrames;
        if ( _preloadHeldFrames >= static_cast<uint32>( static_cast<int32>( gv_scenePreloadHoldFrames ) ) )
            _pScenePreload.reset();
    }

    bool SceneSubsystem::tryGetLoadProgress( float32& outProgress ) const
    {
        if ( _pScenePreload == nullptr )
            return false;
        outProgress = _pScenePreload->getProgress();
        return true;
    }

    void SceneSubsystem::loadSceneAsyncJob( const TaskArgs& args )
    {
        shared_ptr<AsyncSceneLoadState> loadState  = args.get<shared_ptr<AsyncSceneLoadState>>( 0 );
        const string                    pathString = args.get<string>( 1 );
        const StopToken                 stop       = args.get<StopToken>( 2 ); // 잡은 원천(`loadState->_stop`)을 읽지 않는다 — 게임 스레드가 로드마다 바꾼다
        if ( loadState == nullptr || loadState->_bAccepting.load( std::memory_order_acquire ) == false )
            return;

        // 로드는 프레임 밖에서 한 번 일어난다. 그래서 `SW_PROFILE_SCOPE` 의 프레임 집계에는
        // 잡히지 않으므로 여기서 따로 측정한다.
        //
        // 측정하는 것은 `ScopedTimer` 가 한다. 스코프 동안 재고 소멸할 때 남긴다. 로그가
        // 사라지는 빌드에서는 경과 계산도 함께 사라지므로 따로 가려 줄 것이 없다.
        SceneDocument doc{};
        bool          bOk = false;
        {
            ScopedTimer parseTimer{ "Scene.load.parse" };
            bOk = doc.load( AssetID{ pathString } );
        }
        // 소스 문서는 셀이 없다 — 켜 두면 쿠커와 같은 나누기로 셀을 만든다(셀 내용은 메모리에 든다). 나누지 못하면 쿠킹과 같은 오류이고 씬을 짓지 않는다.
        // 쿠킹본은 나누지 않는다 — 셀 없이 구워진 씬을 여기서 나누면 쿠킹의 결함이 가려진다.
        const bool bFromSource       = AssetIO::getContentSource() == ContentSource::Source;
        const bool bSplitSourceCells = bOk && bFromSource && gv_sceneStreamSourceCells && doc._sceneSettings._bStreaming && doc._listStreamingCell.empty();
        if ( bSplitSourceCells && SceneCellSplitter::split( loadState->_services, doc, doc._name ) == false )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SourceCellsNotSplit", "[SceneLoad] '%#' could not be split into streaming cells (gv_sceneStreamSourceCells) - it is not loaded", pathString );
            bOk = false;
        }

        if ( loadState->_bAccepting.load( std::memory_order_acquire ) == false )
            return; // 종료가 시작됐다 — 인스턴스화(긴 일)를 하지 않고 돌아간다

        sw::unique_ptr<Scene> newScene;
        if ( bOk && stop.isStopRequested() == false ) // 밀려난 로드는 파싱 뒤 인스턴스화(긴 일)를 하지 않는다
        {
            ScopedTimer instantiateTimer{ "Scene.load.instantiate" };
            newScene = sw::make_unique<Scene>( doc._name.empty() ? "LoadedScene" : doc._name, loadState->_services );
            newScene->setSourcePath( pathString );
            newScene->deferRegistration(); // 훅은 씬을 받는 게임 스레드가 부른다(`applyScene`)
            const bool bInstantiated = newScene->instantiate( doc, stop );
            if ( bInstantiated == false && stop.isStopRequested() == false ) // 종료 · 밀려남으로 멈춘 것은 실패가 아니다
                SW_LOG_WARNING_ID( "SceneSubsystem.CouldNotInstantiated", "[SceneLoad] '%#' could not be instantiated", pathString );
        }
        const bool bSuperseded = stop.isStopRequested();
        if ( bSuperseded )
            newScene.reset(); // 중간에 멈춘 부분 씬은 여기서 소멸하며 정리된다 — 게임 스레드는 빈 결과를 받고 대기열을 띄운다

        SW_LOG_INFO_ID( "SceneSubsystem.Entities", "[SceneLoad] '%#' %# entities", pathString, static_cast<uint32>( doc._listGameObjectNode.size() ) );

        if ( loadState->_bAccepting.load( std::memory_order_acquire ) == false )
            return; // 지은 씬(중간에 멈춘 부분 씬 포함)은 여기서 소멸하며 정리된다

        const bool bSuccess = ( newScene != nullptr );
        // 쿠킹 목록이 없는 씬(소스 Dev 실행)은 지은 씬에서 쿠커와 같은 모음을 여기서 만든다 — 없으면 프리팹 · 메시가 등록 훅에서 하나씩 동기로 읽혔다.
        // 워커가 짓는 동안 씬은 워커 것이라 순회가 겹치지 않는다(등록은 쥐었다).
        vector<string> listPreloadAsset;
        const string   preloadListPath = ScenePreloadList::makeListPath( pathString );
        const bool     bCollectPreload = bSuccess && gv_scenePreload && preloadListPath.empty() == false && AssetIO::hasAsset( AssetID{ preloadListPath } ) == false;
        if ( bCollectPreload )
        {
            ScopedTimer collectTimer{ "Scene.load.preloadCollect" };
            newScene->collectPreloadAssetPaths( listPreloadAsset );
        }
        {
            ScopedLock<mutex> lock{ loadState->_mutex };
            loadState->_scene            = std::move( newScene );
            loadState->_listPreloadAsset = std::move( listPreloadAsset );
        }
        loadState->_bReady.store( true, std::memory_order_release );
        if ( bSuccess )
            SW_LOG_TRACE_ID( "SceneSubsystem.AsyncLoadTaskCompleted", "Async load task completed for '%#'", pathString );
        else if ( bSuperseded )
            SW_LOG_TRACE_ID( "SceneSubsystem.AsyncLoadTaskSuperseded", "Async load task for '%#' stopped - a different scene was requested", pathString );
        else
            SW_LOG_ERROR_ID( "SceneSubsystem.AsyncLoadTaskFailed", "Async load task failed for '%#'", pathString );
    }

    void SceneSubsystem::waitForPendingLoad() const
    {
        // 로드 잡은 워커에서 파싱 · 인스턴스화만 하고 게임 스레드 일을 기다리지 않는다. 그래도 멈춤이 매달림으로 숨지 않게 시간으로 끊고 알린다.
        // 기다리는 동안 다른 일을 돕는다(양보 루프가 아니다). 로드를 두고 이어 가지 않는다 — 타입 표가 바뀌는 동안 로드가 옛 타입으로 짓는다.
        if ( _services._pTaskManager != nullptr )
            _services._pTaskManager->waitTaskGroup( _loadStage, "SceneSubsystem::waitForPendingLoad (reflected types are about to change)" );
    }

    void SceneSubsystem::requestAsyncLoadStop()
    {
        if ( _asyncLoad != nullptr )
        {
            _asyncLoad->_stop.requestStop();
            _asyncLoad->_bAccepting.store( false, std::memory_order_release );
        }
    }

    void SceneSubsystem::suspendPendingLoad()
    {
        // 청크를 기다리는 로드는 아직 아무것도 짓지 않았다 — 그대로 두면 다음 갱신이 이어 간다.
        const bool bLoading = _asyncLoad != nullptr && _bLoadInFlight.load( std::memory_order_acquire );
        if ( bLoading == false || _chunkWaitPath.empty() == false )
            return;
        _asyncLoad->_stop.requestStop();
        _asyncLoad->_bAccepting.store( false, std::memory_order_release );
        if ( _services._pTaskManager != nullptr )
            _services._pTaskManager->waitTaskGroup( _loadStage, "SceneSubsystem::suspendPendingLoad" );
        {
            ScopedLock<mutex> lock{ _asyncLoad->_mutex };
            _asyncLoad->_scene.reset(); // 내릴 모듈의 컴포넌트로 지은 씬이다 — 코드가 있는 지금 없앤다
        }
        _asyncLoad->_bAccepting.store( true, std::memory_order_release );
        _bRestartLoad = SW_TRUE;
        _asyncLoad->_bReady.store( true, std::memory_order_release ); // 다음 `updateTransitions` 가 같은 약속으로 다시 띄운다
    }

    void SceneSubsystem::replayPendingLoadRequests( const SceneLoadRequestedHandler& handler ) const
    {
        if ( handler.isBound() == false || _asyncLoad == nullptr )
            return;
        if ( _bLoadInFlight.load( std::memory_order_acquire ) )
            handler( _inFlightPath, _inFlightKind, _asyncLoad->_promise.getFuture() );
        if ( _queuedPath.empty() == false )
            handler( _queuedPath, _queuedKind, _queuedPromise.getFuture() );
    }

    void SceneSubsystem::cancelPendingAsyncLoads()
    {
        _bRestartLoad = SW_FALSE;
        if ( _asyncLoad != nullptr )
            _asyncLoad->_bAccepting.store( false, std::memory_order_release );

        // 이 매니저가 띄운 로드(`dispatchLoad`)만 기다린다. 엔진 전체를 기다리면 영구 태스크(오디오 등)가 취소를 막는다. 로드 잡은 `_bAccepting` 이 꺼진 것을
        // 보면 씬을 스스로 내리고 돌아와 약속을 건드리지 않는다 — 약속은 아래에서 한 번만 채운다(이중 해제 없음).
        if ( _services._pTaskManager != nullptr )
            _services._pTaskManager->waitTaskGroup( _loadStage, "SceneSubsystem::cancelPendingAsyncLoads" );

        _bLoadInFlight.store( false, std::memory_order_release );
        _chunkWaitPath.clear(); // 기다리던 씬의 약속은 아래에서 비운다
        discardQueuedRequest();

        if ( _asyncLoad != nullptr )
        {
            ScopedLock<mutex> lock{ _asyncLoad->_mutex };
            _asyncLoad->_scene.reset();
            _asyncLoad->_bReady.store( false, std::memory_order_release );
            _asyncLoad->_bAccepting.store( true, std::memory_order_release );
            _asyncLoad->_promise.setValue( SceneHandle{} );
        }
    }

    void SceneSubsystem::discardQueuedRequest()
    {
        if ( _queuedPath.empty() )
            return;
        _queuedPath.clear();
        _queuedPromise.setValue( SceneHandle{} );
    }

    bool SceneSubsystem::saveActiveScene()
    {
        const Scene* pScene = getActiveScene();
        if ( pScene == nullptr || pScene->getSourcePath().empty() )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SaveActiveSceneActiveSceneNo", "saveActiveScene: the active scene has no source - give it a place with saveActiveSceneAs; nothing is saved" );
            return false;
        }
        // 쓰는 이름은 쿠커가 쿠킹하는 씬 이름이다(`AssetCookPath::toSourcePath` - 쿠킹본에서 연 씬은 원본 이름으로 쓴다).
        const string sourceID = AssetCookPath::toSourcePath( pScene->getSourcePath(), SceneDocument::kAssetType );
        if ( sourceID != pScene->getSourcePath() )
            SW_LOG_WARNING_ID( "SceneSubsystem.ScenePathNotName", "Scene path '%#' is not a name the cooker cooks - saving as '%#'", pScene->getSourcePath(), sourceID );
        const optional<DiskPath> absPath = engine::getSubsystem<AssetPaths>().toDiskPath( sourceID );
        return absPath.has_value() && writeActiveScene( AssetWriteKey{}.toWritablePath( *absPath ), sourceID );
    }

    bool SceneSubsystem::saveActiveSceneAs( const AbsolutePath& absPath )
    {
        const optional<AbsolutePath> outPath  = AbsolutePath::tryMake( AssetCookPath::toSourcePath( absPath.str(), SceneDocument::kAssetType ) );
        const string                 sourceID = outPath.has_value() ? engine::getSubsystem<AssetPaths>().toAssetID( *outPath ) : string{};
        if ( sourceID.empty() )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SaveSceneOutsideContent", "Save Scene As: '%#' is outside the content root and every mounted disk domain - a scene saved there cannot be opened again", absPath.str() );
            return false;
        }
        if ( *outPath != absPath )
            SW_LOG_WARNING_ID( "SceneSubsystem.ScenePathNotName", "Scene path '%#' is not a name the cooker cooks - saving as '%#'", absPath.str(), outPath->str() );
        return writeActiveScene( *outPath, sourceID );
    }

    bool SceneSubsystem::saveActiveSceneCopy( const AbsolutePath& absPath )
    {
        return writeActiveScene( absPath, {} );
    }

    bool SceneSubsystem::writeActiveScene( const AbsolutePath& absPath, const string& sourceID )
    {
        if ( _saveBlockReason.empty() == false )
        {
            SW_LOG_ERROR_ID( "Scene.SaveRefused", "Scene save refused — %#", _saveBlockReason );
            return false;
        }
        // 플레이 중인 씬은 저작 상태가 아니다 — 원본 파일에는 쓰지 않는다(사본은 쓴다 - 버그 보고).
        if ( _bWorldPlaying && sourceID.empty() == false )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SceneSaveWhilePlaying", "Scene save refused - the world is playing, '%#' would be overwritten with the play state", sourceID );
            return false;
        }
        Scene* pScene = getActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
        {
            SW_LOG_WARNING_ID( "SceneSubsystem.SceneSaveNoActive", "Scene save: no active scene" );
            return false;
        }
        // 씬 저장은 에디터 명령이라 끝날 때까지 기다린다(언리얼 · 유니티의 씬 저장도 동기다 — 저장이 끝난 것을 명령이 보고한다). 단계별 시간은 시나리오 `scenesave` 가 본다.
        SceneDocument doc{};
        {
            ScopedTimer serializeTimer{ "Scene.save.serialize" };
            if ( pScene->serializeToDocument( doc ) == false )
                return false;
        }
        doc._sourcePath = sourceID.empty() ? pScene->getSourcePath() : sourceID;
        if ( doc._baseScenePath.empty() )
        {
            ScopedTimer writeTimer{ "Scene.save.write" };
            if ( doc.saveToFile( absPath ) == false )
                return false;
        }
        else
        {
            // 씬 상속: 부모를 같은 길로 지어 다시 쓴 것과의 차이만 적는다 — 손으로 쓴 부모 글과 비교하면 값이 같아도 모두 다르게 나온다.
            SceneDocument parentSource{};
            SceneDocument parent{};
            bool          bParentMade = false;
            {
                ScopedTimer parentTimer{ "Scene.save.base" };
                Scene       parentScene{ "SceneSave.Base", pScene->getSceneEngineSubsystems() };
                bParentMade = parentSource.load( AssetID{ doc._baseScenePath }, SerializeFormat::XML ) && parentScene.instantiateAllDataLayers( parentSource ) && parentScene.serializeToDocument( parent );
            }
            bool bWritten = false;
            if ( bParentMade )
            {
                ScopedTimer writeTimer{ "Scene.save.write" };
                bWritten = doc.saveDelta( absPath, parent );
            }
            if ( bWritten == false )
            {
                SW_LOG_ERROR_ID( "SceneSubsystem.SceneBaseNotSaved", "Scene '%#' could not be saved as a difference from '%#' - nothing is written", doc._name, doc._baseScenePath );
                return false;
            }
        }
        if ( sourceID.empty() == false )
            pScene->setSourcePath( sourceID );
        return true;
    }

    /**
     * @brief 백그라운드에서 끝난 비동기 로드 결과를 메인 스레드의 안전한 시점에 활성 씬으로 바꿔 넣습니다.
     */
    void SceneSubsystem::updateChunkWait()
    {
        // 다른 씬이 대기열에 들었으면 기다리던 씬은 버린다(`updateTransitions` 의 대기열 규칙과 같다).
        if ( _queuedPath.empty() == false && PathUtil::isSameAssetID( _queuedPath, _chunkWaitPath ) == false )
        {
            _chunkWaitPath.clear();
            _asyncLoad->_promise.setValue( SceneHandle{} );
            const string nextPath = std::move( _queuedPath );
            _queuedPath.clear();
            dispatchLoad( nextPath, std::move( _queuedPromise ), _queuedKind );
            return;
        }
        const AsyncLoadState chunks = _services._pAssetManager->prepareSceneChunks( _chunkWaitPath );
        if ( chunks == AsyncLoadState::Pending )
            return;
        const string path = std::move( _chunkWaitPath );
        _chunkWaitPath.clear();
        if ( chunks == AsyncLoadState::Failed )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SceneChunksFailedWhileWaiting", "Scene '%#' cannot be loaded - a pack chunk it needs could not be fetched or mounted", path );
            _bLoadInFlight.store( false, std::memory_order_release );
            _asyncLoad->_promise.setValue( SceneHandle{} );
            discardQueuedRequest(); // 같은 경로의 대기열 요청도 같은 청크를 기다린다
            return;
        }
        dispatchLoad( path, std::move( _asyncLoad->_promise ), _inFlightKind );
    }

    void SceneSubsystem::updateTransitions()
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        // 하위 구간은 `GT.Scene.transitions` 의 평균(미리 읽기 · 나눈 등록)과 봉우리(씬 교체)를 갈라 보게 한다.
        {
            SW_PROFILE_SCOPE( "GT.Scene.transitions.preload" );
            updateScenePreload();
        }
        if ( _chunkWaitPath.empty() == false )
        {
            updateChunkWait();
            return;
        }
        if ( _asyncLoad == nullptr || _asyncLoad->_bReady.load( std::memory_order_acquire ) == false )
            return;
        {
            SW_PROFILE_SCOPE( "GT.Scene.transitions.collectedPreload" );
            beginCollectedScenePreload();
        }
        bool bRegistrationDone = false;
        {
            SW_PROFILE_SCOPE( "GT.Scene.transitions.register" );
            bRegistrationDone = processPendingSceneRegistration();
        }
        if ( bRegistrationDone == false )
            return; // 남은 등록은 다음 프레임에 — 그동안 로드는 진행 중으로 보인다(`isTransitioning`)

        unique_ptr<Scene> pendingScene;
        {
            ScopedLock<mutex> lock{ _asyncLoad->_mutex };
            pendingScene = std::move( _asyncLoad->_scene );
        }
        _asyncLoad->_bReady.store( false, std::memory_order_release );
        _bLoadInFlight.store( false, std::memory_order_release );
        _loadHandle = {};

        // 짓는 동안 타입 표가 바뀌었으면(핫 리로드가 키트 · SWGame 을 내렸다 다시 올렸다) 그 씬은 워커가 지을 때의
        // 표로 지어져, 아직 오르지 않은 모듈의 컴포넌트가 빠진다(못 만든 컴포넌트는 `MissingComponent` 로 남는다). 버리고 같은 경로를 다시
        // 띄운다. 대기열이 다른 경로면 어차피 이 결과를 버리므로 아래에 맡긴다. 대기열이 같은 경로면 아래는 이 결과를 그대로 쓰므로
        // 여기서 다시 짓는다. 대기열은 그대로 두어, 다시 지은 결과가 두 요청자를 함께 채운다.
        // 리로드가 멈춰 둔 로드(`suspendPendingLoad`)도 같은 길이다 — 지은 것은 코드가 있을 때 이미 없앴다.
        const bool bSuspended             = _bRestartLoad == SW_TRUE;
        _bRestartLoad                     = SW_FALSE;
        const string loadedPath           = pendingScene != nullptr ? pendingScene->getSourcePath() : ( bSuspended ? _inFlightPath : string{} );
        const bool   bQueuedSamePath      = _queuedPath.empty() == false && loadedPath.empty() == false && PathUtil::isSameAssetID( loadedPath, _queuedPath );
        const bool   bTypeTableChanged    = _services._pTypeRegistry != nullptr && _asyncLoad->_typeTableGeneration != _services._pTypeRegistry->getGeneration();
        const bool   bReloadForTypeChange = ( _queuedPath.empty() || bQueuedSamePath ) && ( bSuspended || ( pendingScene != nullptr && bTypeTableChanged ) );
        if ( bReloadForTypeChange )
        {
            SW_LOG_INFO_ID( "SceneSubsystem.ReflectedTypesChangedWhile", "Modules or reflected types changed while '%#' was loading — loading it again", loadedPath );
            pendingScene.reset();
            dispatchLoad( loadedPath, std::move( _asyncLoad->_promise ), _inFlightKind );
            return;
        }

        // 씬 전환 요청이 대기열에 있으면 이번 로드 결과를 버리고 다음 요청을 바로 띄운다
        bool bQueuedSatisfiedByThisLoad{ false };
        if ( _queuedPath.empty() == false )
        {
            const string nextPath = std::move( _queuedPath );
            _queuedPath.clear();
            if ( pendingScene != nullptr && PathUtil::isSameAssetID( pendingScene->getSourcePath(), nextPath ) )
            {
                // 같은 경로가 이미 로드됐다(대소문자 무관). 아래 스왑에서 대기열 요청자도 같이 채운다.
                bQueuedSatisfiedByThisLoad = true;
            }
            else
            {
                SW_LOG_TRACE_ID( "SceneSubsystem.DiscardingCompletedLoadFavor", "Discarding completed load in favor of queued '%#'", nextPath );
                if ( _asyncLoad != nullptr )
                    _asyncLoad->_promise.setValue( SceneHandle{} );
                pendingScene.reset();
                // 대기열 요청자의 약속을 그대로 들고 간다. `loadSceneAsync` 를 다시 불러 약속을 새로 만들면
                // 대기열에 넣은 쪽이 쥔 future 는 바로 위에서 nullptr 로 닫힌 것이 되어, 자기 씬이 활성이 되는데도 실패를 받는다.
                dispatchLoad( nextPath, std::move( _queuedPromise ), _queuedKind );
                return;
            }
        }

        if ( pendingScene == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.AsyncLoadFailed", "Async load failed" );
            if ( _asyncLoad != nullptr )
                _asyncLoad->_promise.setValue( SceneHandle{} );
            if ( bQueuedSatisfiedByThisLoad )
                _queuedPromise.setValue( SceneHandle{} );
            return;
        }

        // 렌더 스레드만 비운다 — 새 씬이 기본 자원을 표에 올리는 동안 기록하지 않게 한다. 이전 씬의 자원은 `releaseHandle` 과 해제 큐가 GPU 뒤로 미루므로 GPU 를 기다리지 않는다.
        SW_PROFILE_SCOPE( "GT.Scene.transitions.apply" );
        if ( _pRenderBinding != nullptr )
            _pRenderBinding->flushRenderThread();

        // 활성 교체 · 이전 씬 언로드 · 에셋 정리는 `applyScene` 이 한다. 약속은 교체가 끝난 뒤에 채운다.
        // 약속은 교체 앞에 쥔다(복사해도 같은 약속) — 교체 안의 알림(`onSceneActivated` 의 깨진 복원 뒤 다시 열기 · 컴포넌트 시작)이 새 로드를 맡기면 칸의 약속이 그 로드의 것으로 바뀐다.
        TaskPromise<SceneHandle> loadedPromise = _asyncLoad->_promise;
        TaskPromise<SceneHandle> queuedPromise = _queuedPromise;
        Scene* const             pActivated    = applyScene( std::move( pendingScene ), SceneRole::Active );
#if defined( SW_DO_CHECKS )
        _activeLoadDuration = MonotonicClock::now() - _loadStartTime;
#endif
        SW_LOG_INFO_ID( "SceneSubsystem.ActiveSceneSwapped", "Active scene swapped to '%#'", pActivated->getName() );
        loadedPromise.setValue( SceneHandle{ pActivated->getHandleSerial() } );
        // 대기열이 같은 경로를 가리키고 있었으면 그 요청자도 이 씬이 답이다.
        if ( bQueuedSatisfiedByThisLoad )
            queuedPromise.setValue( SceneHandle{ pActivated->getHandleSerial() } );
    }

    bool SceneSubsystem::processPendingSceneRegistration()
    {
        // 결정적 실행은 `FrameCountLimit` 이 상한을 풀어 한 프레임에 모두 부른다(언리얼 FlushAsyncLoading 자리).
        const FrameCountLimit limit      = gv_sceneRegisterComponentsPerFrame <= 0 ? FrameCountLimit{} : FrameCountLimit::fromCount( static_cast<uint32>( gv_sceneRegisterComponentsPerFrame ) );
        const bool            bAllAtOnce = limit.isUnlimited();
        // 어차피 버릴 결과(다른 경로가 대기 · 타입 표가 바뀜)는 훅을 부르지 않는다 — 내릴 모듈의 훅을 돌리지 않는다.
        const bool bTypeTableChanged = _services._pTypeRegistry != nullptr && _asyncLoad->_typeTableGeneration != _services._pTypeRegistry->getGeneration();
        Scene*     pScene{ nullptr };
        {
            ScopedLock<mutex> lock{ _asyncLoad->_mutex }; // 워커는 끝났다(`_bReady`) — 칸만 읽고 훅은 잠금 밖에서 부른다
            pScene = _asyncLoad->_scene.get();
        }
        const bool bDiscard = pScene == nullptr || bTypeTableChanged || ( _queuedPath.empty() == false && PathUtil::isSameAssetID( pScene->getSourcePath(), _queuedPath ) == false );
        if ( bAllAtOnce || bDiscard )
            return true; // `applyScene` 이 끝낸다
        FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( gv_sceneRegisterBudgetMicroseconds );
        budget.start();
        return pScene->processHeldRegistration( limit.getMaxCount(), budget );
    }

    /**
     * @brief 활성 씬을 매 프레임 갱신합니다.
     */
    void SceneSubsystem::update( GameSeconds deltaTime )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        if ( _leakCheck.isRunning() )
            _leakCheck.update( *this ); // 활성 씬이 없는 프레임에도 진행한다(로드 사이)
        if ( _pActiveScene == nullptr || _activeUpdateHoldCount > 0 )
            return;

        _pActiveScene->update( deltaTime );
    }

    Subscription SceneSubsystem::suspendActiveSceneUpdate()
    {
        ++_activeUpdateHoldCount;
        return _activeUpdateHolds.issue( 0 );
    }

    namespace
    {
        /** @brief @p pScene 의 미리보기 칸입니다(const 여부는 목록을 따른다). 미리보기 씬이 아니거나 nullptr 이면 nullptr 입니다. */
        template <typename TList>
        auto findPreviewEntry( TList& listPreviewScene, const Scene* pScene ) -> decltype( &listPreviewScene[0] )
        {
            if ( pScene == nullptr )
                return nullptr;
            return VectorUtil::findIf( listPreviewScene, [pScene]( const PreviewSceneEntry& entry )
            { return entry._scene.get() == pScene; } );
        }

        /** @brief 정책을 씬에 적용합니다(오디오 · 물리). 틱 방식은 `updatePreviewScenes` 가 읽는다. */
        void applyPreviewPolicy( Scene& scene, const ScenePreviewPolicy& policy )
        {
            if ( scene.getObjectManager() != nullptr )
            {
                scene.getObjectManager()->setPhysicsStepEnabled( policy._bPhysics );
                scene.getObjectManager()->applyPreviewPolicy( policy ); // 오디오 켜고 끄기 · 물리 고정 스텝은 그 서비스가 읽는다
            }
        }

        /** @brief 정책의 플레이 설정에 맞춰 씬의 플레이 상태를 맞춥니다. */
        void syncPreviewPlay( Scene& scene, bool bPlay )
        {
            GameObjectManager* pObjects = scene.getObjectManager();
            if ( pObjects == nullptr || pObjects->hasBegunPlay() == bPlay )
                return;
            if ( bPlay )
                pObjects->beginPlay();
            else
                pObjects->endPlay();
        }
    } // namespace

    Scene* SceneSubsystem::createPreviewScene( string_view name, const ScenePreviewPolicy& policy )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        Scene* const          pScene = applyScene( sw::make_unique<Scene>( name, _services ), SceneRole::Preview );
        (void)setPreviewPolicy( pScene, policy ); // 방금 넣은 미리보기 씬이라 늘 찾는다
        return pScene;
    }

    bool SceneSubsystem::destroyPreviewScene( Scene* pScene )
    {
        PreviewSceneEntry* const pEntry = findPreviewEntry( _listPreviewScene, pScene );
        if ( pEntry == nullptr )
            return false;
        if ( _pFocusedScene == pScene )
            _pFocusedScene = nullptr;
        syncPreviewPlay( *pScene, false ); // 씬이 살아 있는 동안 끝낸다
        pEntry->_scene.reset();            // 정리는 소멸자 한 곳이 한다. 목록을 옮기기 전에 소멸시킨다
        VectorUtil::removeAt( _listPreviewScene, static_cast<size_t>( pEntry - _listPreviewScene.data() ) );
        return true;
    }

    optional<SceneKey> SceneSubsystem::getPreviewSceneKey( const Scene* pScene ) const
    {
        const PreviewSceneEntry* const pEntry = findPreviewEntry( _listPreviewScene, pScene );
        if ( pEntry == nullptr )
            return nullopt;
        return SceneKey::makePreview( pEntry->_key );
    }

    optional<SceneKey> SceneSubsystem::findSceneKeyOf( const GameObjectManager* pManager ) const
    {
        if ( pManager == nullptr )
            return nullopt;
        for ( const PreviewSceneEntry& entry : _listPreviewScene )
        {
            if ( entry._scene->getObjectManager() == pManager )
                return SceneKey::makePreview( entry._key );
        }
        if ( _pActiveScene != nullptr && _pActiveScene->getObjectManager() == pManager )
            return SceneKey::makeActive();
        return nullopt;
    }

    Scene* SceneSubsystem::findScene( const SceneKey key ) const
    {
        return key.isActive() ? _pActiveScene : findPreviewScene( key );
    }

    void SceneSubsystem::collectAllScenes( vector<Scene*>& outListScene ) const
    {
        outListScene.clear();
        outListScene.reserve( _listLoadedScene.size() + _listPreviewScene.size() );
        for ( const unique_ptr<Scene>& scene : _listLoadedScene )
        {
            if ( scene != nullptr )
                outListScene.push_back( scene.get() );
        }
        for ( const PreviewSceneEntry& entry : _listPreviewScene )
        {
            if ( entry._scene != nullptr )
                outListScene.push_back( entry._scene.get() );
        }
    }

    Scene* SceneSubsystem::findPreviewScene( const SceneKey key ) const
    {
        if ( key.isActive() )
            return nullptr;
        const PreviewSceneEntry* const pEntry = VectorUtil::findBy<&PreviewSceneEntry::_key>( _listPreviewScene, key.getPreviewKey() );
        return pEntry != nullptr ? pEntry->_scene.get() : nullptr;
    }

    bool SceneSubsystem::setPreviewPolicy( Scene* pScene, const ScenePreviewPolicy& policy )
    {
        PreviewSceneEntry* const pEntry = findPreviewEntry( _listPreviewScene, pScene );
        if ( pEntry == nullptr )
            return false;
        pEntry->_policy = policy;
        applyPreviewPolicy( *pScene, policy );
        syncPreviewPlay( *pScene, policy._bPlay );
        return true;
    }

    const ScenePreviewPolicy* SceneSubsystem::findPreviewPolicy( const Scene* pScene ) const
    {
        const PreviewSceneEntry* const pEntry = findPreviewEntry( _listPreviewScene, pScene );
        return pEntry != nullptr ? &pEntry->_policy : nullptr;
    }

    void SceneSubsystem::updatePreviewScenes( RealSeconds unscaledDeltaTime, vector_reference<const SceneKey> listDrawnSceneKey )
    {
        if ( _listPreviewScene.empty() )
            return;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        for ( PreviewSceneEntry& entry : _listPreviewScene )
        {
            const bool bManagerTicks = entry._policy._tick == ScenePreviewTick::WhenDrawn;
            if ( bManagerTicks == false || VectorUtil::contains( listDrawnSceneKey, SceneKey::makePreview( entry._key ) ) == false )
                continue;
            entry._scene->update( GameSeconds{ unscaledDeltaTime.count() } ); // 배속은 그 씬의 세계 시계가 곱한다
            ++entry._tickCount;
        }
    }

    Scene* SceneSubsystem::resolveScene( const SceneHandle& handle ) const
    {
        if ( handle.isValid() == false )
            return nullptr;
        // 진행을 프레임마다 읽는 쪽(`readLoadProgress`)이 있어 목록 사본을 만들지 않고 두 목록을 바로 훑는다.
        for ( const unique_ptr<Scene>& scene : _listLoadedScene )
        {
            if ( scene != nullptr && scene->getHandleSerial() == handle._serial )
                return scene.get();
        }
        for ( const PreviewSceneEntry& entry : _listPreviewScene )
        {
            if ( entry._scene != nullptr && entry._scene->getHandleSerial() == handle._serial )
                return entry._scene.get();
        }
        return nullptr;
    }

    SceneLoadProgress SceneSubsystem::readLoadProgress( const TaskFuture<SceneHandle>& future ) const
    {
        if ( future.isReady() == false )
            return SceneLoadProgress::Loading;
        const Scene* const pLoaded = resolveScene( future.get() );
        if ( pLoaded == nullptr )
            return SceneLoadProgress::Failed;
        return pLoaded == _pActiveScene ? SceneLoadProgress::Active : SceneLoadProgress::Loaded;
    }

    GameObjectManager* SceneSubsystem::findActiveObjectManager() const
    {
        return Scene::findObjectManager( _pActiveScene );
    }

    GameObject* SceneSubsystem::findActiveObject( const hashed_string& name ) const
    {
        GameObjectManager* pManager = findActiveObjectManager();
        return pManager != nullptr ? pManager->findGameObjectByName( name ) : nullptr;
    }

    bool SceneSubsystem::focusScene( Scene* pScene )
    {
        if ( pScene == nullptr )
            return false;
        bool bKnown = getPreviewSceneKey( pScene ).has_value();
        for ( const unique_ptr<Scene>& loaded : _listLoadedScene )
        {
            bKnown = bKnown || loaded.get() == pScene;
        }
        if ( bKnown == false )
            return false;
        _pFocusedScene = pScene;
        return true;
    }

    /**
     * @brief 비동기 씬 로드나 전환이 진행 중인지 반환합니다.
     */
    bool SceneSubsystem::isTransitioning() const
    {
        const bool bPendingReady = _asyncLoad && _asyncLoad->_bReady.load( std::memory_order_acquire );
        return _bLoadInFlight.load( std::memory_order_acquire ) ||
               bPendingReady ||
               _queuedPath.empty() == false;
    }

    void SceneSubsystem::markPersistent( GameObject* pRoot )
    {
        if ( pRoot == nullptr )
            return;
        // 편집 중에는 받지 않는다(유니티도 플레이 모드에서만). 받아 두면 편집 중 씬을 바꿀 때 옮겨 간다.
        if ( _bWorldPlaying == false )
        {
            SW_LOG_WARNING_ID( "SceneSubsystem.MarkPersistentIgnoredObjectsCarry", "markPersistent: '%#' ignored - objects carry across scene loads only while the world is playing", pRoot->getName().c_str() );
            return;
        }
        if ( pRoot->getParent() != nullptr )
        {
            SW_LOG_WARNING_ID( "SceneSubsystem.MarkPersistentNotRootObject", "markPersistent: '%#' is not a root object - only roots (with their children) carry across scene loads",
                               pRoot->getName().c_str() );
            return;
        }
        if ( isPersistent( pRoot ) )
            return;
        _listPersistentObjectID.push_back( pRoot->getObjectID() );
        // 씬이 내려도 남는 것이라 씬 안의 단위(스트리밍 셀 · 레이어 묶음 · 하위 레벨)와 함께 내려가지 않는다 — 내려가면 id 가 바뀌어 다음 전환에서 잃는다.
        for ( const unique_ptr<Scene>& scene : _listLoadedScene )
        {
            if ( scene != nullptr && scene->getObjectManager() == pRoot->getManager() )
                scene->releaseFromParts( *pRoot );
        }
    }

    bool SceneSubsystem::isPersistent( const GameObject* pObject ) const
    {
        return pObject != nullptr &&
               VectorUtil::contains( _listPersistentObjectID, pObject->getObjectID() );
    }

    void SceneSubsystem::carryPersistentObjects( Scene* pFrom, Scene* pTo )
    {
        GameObjectManager* pSource         = ( pFrom != nullptr ) ? pFrom->getObjectManager() : nullptr;
        GameObjectManager* pTarget         = ( pTo != nullptr ) ? pTo->getObjectManager() : nullptr;
        const bool         bNothingToCarry = pSource == nullptr || pTarget == nullptr || _listPersistentObjectID.empty();
        if ( bNothingToCarry )
            return;

        struct CarriedObject
        {
            GameObject*    _pSource{ nullptr };
            ObjectIdentity _identity{};
            vector<uint8>  _bytes{};
            vector<uint8>  _componentStateBytes{}; ///< PROPERTY 밖 상태(`ComponentStateCodec`)
            GameObject*    _pTarget{ nullptr };
        };
        // 절대 자리를 지킨다 — 나가는 씬의 원점이 옮겨져 있으면 들어오는 씬의 원점 기준으로 다시 놓는다(스트리밍 셀 · 세이브가 떠 둔 상태와 같은 규칙).
        const double3& sourceOrigin = pFrom->getWorldOrigin();
        const double3& targetOrigin = pTo->getWorldOrigin();
        const float3   originShift{ static_cast<float32>( sourceOrigin._x - targetOrigin._x ), static_cast<float32>( sourceOrigin._y - targetOrigin._y ),
                                    static_cast<float32>( sourceOrigin._z - targetOrigin._z ) };

        vector<uint64> listKept;
        for ( const uint64 rootID : _listPersistentObjectID )
        {
            GameObject* pRoot = pSource->findGameObjectByID( rootID );
            if ( pRoot == nullptr )
                continue; // 그새 파괴됐다

            // 루트와 자손(부모 먼저).
            vector<CarriedObject> listCarried;
            vector<GameObject*>   listChild;
            listCarried.push_back( CarriedObject{ pRoot } );
            for ( size_t cursor = 0; cursor < listCarried.size(); ++cursor )
            {
                listCarried[cursor]._pSource->getChildren( listChild );
                for ( GameObject* pChild : listChild )
                {
                    if ( pChild->isTransient() == false ) // 세운 쪽이 상태에서 다시 세우는 파생이다 — 옮기면 다시 세운 것과 겹친다
                        listCarried.push_back( CarriedObject{ pChild } );
                }
            }

            // 상태를 모두 찍은 뒤에 만든다 — 만드는 동안 원본은 그대로다.
            for ( CarriedObject& carried : listCarried )
            {
                carried._identity = ObjectStateSerializer::captureIdentity( carried._pSource );
                if ( ObjectStateSerializer::save( carried._pSource, carried._bytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) == false )
                    carried._bytes.clear(); // 아래 로드가 실패로 알린다
                // 못 뜬 컴포넌트 상태는 옮기지 않는다 — 씬 사이 옮기기는 저장물을 만들지 않고 원본은 나가는 씬과 함께 사라져 막을 곳이 없다(유니티 DontDestroyOnLoad · 언리얼 심리스 트래블은 살아 있는 것을 옮겨 이 경우가 없다).
                if ( ComponentStateCodec::captureObject( *carried._pSource, carried._componentStateBytes ) == false )
                {
                    SW_LOG_WARNING_ID( "SceneSubsystem.PersistentStateNotCarried", "Persistent object '%#': its component state could not be captured - it is carried into '%#' without it and those components start from their data",
                                       carried._pSource->getName().c_str(), pTo->getName() );
                }
            }
            // 옮겨 심은 것끼리의 부착(부모 · 소켓 · 오브젝트 안)은 묶음이 원래 id 로 잇는다. 이름으로 찾지 않는다 — 들어오는 씬에 같은
            // 이름이 있으면 옮긴 오브젝트의 이름이 바뀌어(`MusicPlayer_2`), 이름으로 찾으면 들어오는 씬의 것에 붙는다.
            ObjectStateBatch batch( ObjectIDSpace::Live );
            for ( CarriedObject& carried : listCarried )
            {
                carried._pTarget = pTarget->createGameObjectWithID( carried._pSource->getName(), carried._identity._objectID );
                ObjectLoadContext context{ SerializePurpose::Snapshot };
                context._pIdentity = &carried._identity;
                context._pBatch    = &batch;
                if ( carried._pTarget == nullptr ||
                     ObjectStateSerializer::load( carried._pTarget, carried._bytes.data(), carried._bytes.size(), context ) == 0 )
                    SW_LOG_WARNING_ID( "SceneSubsystem.PersistentObjectCouldNot", "Persistent object '%#' could not be carried into '%#'", carried._pSource->getName().c_str(), pTo->getName() );
            }
            batch.finishLive();
            SceneComponent* const pRootScene = listCarried.front()._pTarget != nullptr ? listCarried.front()._pTarget->getPrimarySceneComponent() : nullptr;
            if ( pRootScene != nullptr && originShift != float3{} )
                pRootScene->setLocalPosition( pRootScene->getLocalPosition() + originShift );
            for ( const CarriedObject& carried : listCarried )
            {
                if ( carried._pTarget != nullptr && carried._componentStateBytes.empty() == false )
                    ComponentStateCodec::restoreObject( *carried._pTarget, carried._componentStateBytes );
            }
            // 중첩 프리팹 부품 표시도 같은 id 로 옮긴다 — 없으면 들어온 씬을 저장할 때 부품이 따로 씬 오브젝트로 적혀 다음 로드에서 두 벌이 된다.
            const PrefabInstanceRegistrySubsystem& sourceParts = pSource->getSubsystem<PrefabInstanceRegistrySubsystem>();
            PrefabInstanceRegistrySubsystem&       targetParts = pTarget->getSubsystem<PrefabInstanceRegistrySubsystem>();
            for ( const CarriedObject& carried : listCarried )
            {
                const PrefabNestedPart* pPart = ( carried._pTarget != nullptr ) ? sourceParts.findNestedPart( carried._identity._objectID ) : nullptr;
                if ( pPart != nullptr )
                    targetParts.registerNestedPart( carried._pTarget->getObjectID(), pPart->_ownerObjectID, pPart->_prefabPath, pPart->_partKey, pPart->_sourceHash );
            }
            if ( listCarried.front()._pTarget != nullptr )
                listKept.push_back( rootID );
        }
        _listPersistentObjectID = std::move( listKept );
    }

    void SceneSubsystem::activateScene( Scene* pScene )
    {
        if ( _pActiveScene == pScene )
            return;
        // 플레이 중이면 영속 루트를 들어오는 씬으로 옮겨 심는다 — 나가는 씬이 끝나기(endPlay) 전에, 상태가 살아 있을 때.
        const bool bCarryPersistent = _bWorldPlaying && _pActiveScene != nullptr && pScene != nullptr;
        if ( bCarryPersistent )
            carryPersistentObjects( _pActiveScene, pScene );
        // 플레이 중이면 나가는 씬을 끝내고 들어오는 씬을 시작한다(씬을 내리기 전 — 언로드는 활성을 먼저 비운다).
        const bool bEndOutgoingPlay = _bWorldPlaying && _pActiveScene != nullptr && _pActiveScene->getObjectManager() != nullptr;
        if ( bEndOutgoingPlay )
            _pActiveScene->getObjectManager()->endPlay();
        _pActiveScene = pScene;
        // 넷 링크는 플레이가 시작되기 전(`beginPlay` 앞)에 활성 씬에만 올린다 — 올리는 것이 곧 월드를 여는 것이라, 겹쳐 올린 씬(`Loaded`)이 월드를 바꾸지 않는다.
        // 미리보기 씬은 만드는 쪽(가상 서버 하니스)이 자기 링크를 올린다.
        GameObjectManager* const pNewManager = Scene::findObjectManager( pScene );
        if ( _netLink.isComplete() && pNewManager != nullptr )
            (void)pNewManager->getSubsystem<SceneNetContextSubsystem>().link( _netLink, SceneNetContextSubsystem::computeSceneID( pScene->getSourcePath() ) );
        if ( pNewManager == nullptr )
            return;
        // 내용을 갈아 끼우는 쪽(스냅숏 복원)은 문서 내용이 시작하기 앞인 여기서 한다(`SceneActivatedDelegate`). 그쪽이 비운 매니저를 이미 시작시켰으면 다시 부르지 않는다.
        _onSceneActivated.broadcast( *pScene );
        if ( _bWorldPlaying && pNewManager->hasBegunPlay() == false )
            pNewManager->beginPlay();
    }

    void SceneSubsystem::setNetContext( const SceneNetContext& value )
    {
        _netLink                         = value;
        GameObjectManager* const pActive = findActiveObjectManager();
        if ( pActive == nullptr )
            return;
        SceneNetContextSubsystem& link = pActive->getSubsystem<SceneNetContextSubsystem>();
        if ( value.isComplete() )
            (void)link.link( value, SceneNetContextSubsystem::computeSceneID( _pActiveScene->getSourcePath() ) );
        else
            link.unlink();
    }

    void SceneSubsystem::setScenePlaying( bool bPlaying )
    {
        if ( _bWorldPlaying == bPlaying )
            return;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 호스트 루프 · 에디터가 부르고 월드의 시작 · 끝 콜백이 이 안에서 돈다
        _bWorldPlaying = bPlaying;
        // 플레이를 멈추면 영속 표시를 잊는다(유니티는 플레이 모드를 나가면 영속 씬을 비운다). 편집 중 씬을 바꿀 때 옮겨 가면 안 된다.
        if ( bPlaying == false )
            _listPersistentObjectID.clear();
        if ( bPlaying )
            _onWorldPlayChanged.broadcast( true );
        GameObjectManager* const pObjects = ( _pActiveScene != nullptr ) ? _pActiveScene->getObjectManager() : nullptr;
        if ( pObjects != nullptr && bPlaying )
            pObjects->beginPlay();
        else if ( pObjects != nullptr )
            pObjects->endPlay();
        if ( bPlaying == false )
            _onWorldPlayChanged.broadcast( false );
    }

    /**
     * @brief 지정한 씬을 해제하고 로드된 씬 목록에서 뺍니다.
     */
    void SceneSubsystem::unloadScene( Scene* pScene )
    {
        if ( pScene == nullptr )
            return;

        if ( _pActiveScene == pScene )
            activateScene( nullptr );
        if ( _pFocusedScene == pScene )
            _pFocusedScene = nullptr;

        // 자리를 비운 채 소멸시킨 뒤(정리는 소멸자 한 곳) 빈 자리를 지운다 — 소멸 중의 조회가 지우는 중인 목록을 보지 않게.
        for ( unique_ptr<Scene>& owned : _listLoadedScene )
        {
            if ( owned.get() == pScene )
                owned.reset();
        }
        VectorUtil::removeIf( _listLoadedScene, []( const unique_ptr<Scene>& owned )
        { return owned == nullptr; } );
    }

    void SceneSubsystem::broadcastGameObjectsInvalidated()
    {
        _onGameObjectsInvalidated.broadcast();
    }

    span<const utf8* const> SceneSubsystem::getSubsystemDependencies() const
    {
        // 오디오 · 물리는 그쪽이 `getSubsystemDependents` 로 씬 매니저를 자기 뒤에 둔다(씬은 기능 이름을 모른다).
        // 엔진 기본 에셋: 초기화가 씬 서브시스템 묶음(`SceneEngineSubsystems::makeFromBoundEngine`)에 그 표를 담는다.
        static constexpr const utf8* kArrDependency[] = { AssetStreamingQueueSubsystem::kSubsystemName, AsyncFileIOSubsystem::kSubsystemName, InputSubsystem::kSubsystemName,
                                                          AssetManager::kSubsystemName, EngineDefaultAssetsSubsystem::kSubsystemName, TaskSubsystem::kSubsystemName };
        return kArrDependency;
    }

    namespace engine
    {
        GameObjectManager* ActiveSceneUtil::findActiveObjectManager()
        {
            const SceneSubsystem* pSceneManager = findSubsystem<SceneSubsystem>();
            return pSceneManager != nullptr ? pSceneManager->findActiveObjectManager() : nullptr;
        }

        Scene* ActiveSceneUtil::findActiveScene()
        {
            const SceneSubsystem* pSceneManager = findSubsystem<SceneSubsystem>();
            return pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
        }

        GameObject* ActiveSceneUtil::findActiveObject( const hashed_string& name )
        {
            const SceneSubsystem* pSceneManager = findSubsystem<SceneSubsystem>();
            return pSceneManager != nullptr ? pSceneManager->findActiveObject( name ) : nullptr;
        }
    } // namespace engine

    // 씬 매니저가 서브시스템이다 — 씬이 바뀌면 되돌리기 기록을 비우는 구독도 그것이 건다.
    SW_ENGINE_SUBSYSTEM_SLOT( SceneSubsystem );
    SW_ENGINE_SUBSYSTEM( SceneSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
