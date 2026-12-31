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

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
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
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/ISceneLoadListener.h"
#include "Engine/World/Scene/ISceneRenderBinding.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneContentPreload.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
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
        constexpr int32 kPreloadAheadFrames   = 3600; ///< 열기 전에 미리 읽은 씬을 붙드는 기본 프레임 수(60 fps 1 분)
        constexpr int32 kPreloadAheadCount    = 4;    ///< 함께 미리 읽어 두는 씬의 기본 수
        constexpr int32 kMaxPreloadAheadCount = 64;
    } // namespace

    /**
     * @brief `"-gv_firstScene=<guid:… 나 에셋 경로>"` 인자입니다. 팩 설정(gamesettings)의 시작 씬 대신 이 씬을 처음 엽니다(읽는 곳은 게임 프레임워크의 `GameSceneSubsystem`).
     * @details 배포 전용 서버가 띄울 맵을 고르는 길이라 배포에도 있다(언리얼 `Server.exe <맵>` · 실행 인자 URL 의 맵 자리, `gv_netConnectAddress` 와 같은 일반 변수).
     *          에디터 새 창 플레이 · 멀티 프로세스 재생 · 시나리오(`<Launch>`)도 이것으로 시작 씬을 준다 — 게임 모듈을 링크하지 않는 쪽도 쓰므로 엔진에 둔다.
     * @note PowerShell 은 점이 든 인자를 쪼개므로 따옴표로 감싸야 한다.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_firstScene, "", "팩 설정의 시작 씬 대신 처음 열 씬 (guid: 참조나 에셋 경로, 비우면 사용 안 함)" );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadHoldFrames, 120, "로드와 프리로드가 모두 끝난 뒤 프리로드를 붙들고 있는 프레임 수 (씬이 에셋을 잡을 시간)", 0, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadAheadFrames, kPreloadAheadFrames, "열기 전에 미리 읽은 씬(preloadScene)을 열지 않고 붙들고 있는 프레임 수 (지나면 놓는다)", 0, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadAheadCount, kPreloadAheadCount, "함께 미리 읽어 두는 씬 수의 상한 (씬마다 붙드는 예산은 gv_scenePreloadPinMegabytes)", 1, kMaxPreloadAheadCount );
    // 언리얼 PIE 가 에디터 데이터로 World Partition 을 스트리밍하는 자리 — 셀은 쿠킹본에만 있어 소스 콘텐츠 실행(개발 · 시나리오)은 셀 경계를 밟지 못한다.
    SW_GLOBAL_VARIABLE( bool, gv_sceneStreamSourceCells, false, "스트리밍하는 씬을 소스(XML)로 열 때 쿠커처럼 메모리에서 셀로 나눠 스트리밍한다 (쿠킹본은 이미 셀이 있다)" );
    // 개수만으로는 hub_portals 의 등록 한 번이 8 ~ 21 ms 였다(2000 개 안에 다 들었다) — 시간 상한(`SceneTransitionSettings::_activationBudgetMicroseconds`)으로도 끊는다.
    SW_GLOBAL_VARIABLE( int32, gv_sceneRegisterComponentsPerFrame, 2000, "비동기로 지은 씬을 받을 때 프레임마다 부르는 컴포넌트 등록 · 로드 뒤 처리 수 (0 = 한 프레임에 모두)" );

    /** @brief 씬이 쓸 파일을 미리 읽는 세트들입니다 — 여는 씬 하나(`begin`), 열기 전에 청한 씬들(`request`), 활성 씬의 플레이 시작(`updatePlayStart`). 게임 스레드에서만 씁니다. */
    class ScenePreloadSet
    {
    public:
        ScenePreloadSet();

        /** @brief 청한 씬 @p path 의 목록을 열어 붙듭니다(`SceneSubsystem::preloadScene`). */
        ScenePreloadResult request( const SceneEngineSubsystems& services, string_view path );
        /** @brief 씬 @p path 를 미리 읽는 세트가 없거나 다 읽었으면 true 입니다. */
        bool isDone( string_view path ) const;
        /** @brief 여는 씬의 프리로드를 시작합니다 — 미리 읽던 씬이면 그 세트를 이어받는다. 목록이 없으면 아무것도 하지 않습니다. */
        void begin( const SceneEngineSubsystems& services, string_view path );
        /** @brief 워커가 지은 씬에서 모은 목록으로 세트를 세우고 첫 요청을 냅니다. 여는 씬의 세트가 이미 있거나 목록이 비었으면 아무것도 하지 않습니다. */
        void beginCollected( const SceneEngineSubsystems& services, vector<string> listAsset );
        /**
         * @brief 여는 씬의 등록 훅을 불러도 되면 true 입니다 — 세트가 없거나 다 읽었다. 훅이 잡는 프리팹 · 공유 에셋은 캐시에 없으면 게임 스레드가 그 자리에서 읽는다.
         * @details 셀 · 하위 레벨이 짓기 앞에 기다리는 문(`SceneContentPreload::update`)과 같다(언리얼 심리스 트래블은 패키지의 하드 참조를 다 읽고 들어간다). 결정적 실행은 요청이 그 자리에서 끝나 늘 true 다.
         */
        bool isOpeningReady() const;
        /** @brief 세트를 한 프레임 진행하고, 로드(@p bLoadInFlight 가 false)와 세트의 읽기가 모두 끝난 뒤 붙든 프레임이 차면 놓습니다. */
        void update( bool bLoadInFlight );
        /** @brief 여는 씬의 진행(0~1)입니다. 세트가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetProgress( float32& outProgress ) const;
        /** @brief 열기 전에 청한 세트를 모두 놓습니다. */
        void clearAhead() { _listAhead.clear(); }
        /** @brief 활성 씬이 도는 동안 붙든 에셋(`_pSceneHold` · `_playStart`)을 놓습니다. 그 씬을 내린 뒤에 부릅니다. */
        void releaseSceneHold()
        {
            _pSceneHold.reset();
            _playStart.release();
        }
        /** @brief 활성 씬 @p scene 의 플레이 시작 앞 미리 읽기를 진행하고, 시작해도 되면 true 입니다(`SceneContentPreload::updateForPlay`). */
        [[nodiscard]] bool updatePlayStart( const Scene& scene ) { return _playStart.updateForPlay( scene ); }
        /** @brief 플레이가 끝났거나 시작을 거뒀습니다. 다음 시작은 그때의 씬에서 다시 모읍니다. */
        void releasePlayStart() { _playStart.release(); }
        /** @brief 붙든 에셋을 모두 놓습니다. */
        void clear();

    private:
        /** @brief 열기 전에 미리 읽는 씬 하나입니다. */
        struct Ahead
        {
            string                 _path;
            unique_ptr<PreloadJob> _pJob;
            uint32                 _heldFrames{ 0 }; ///< 마지막으로 청한 뒤 지난 프레임 수
        };
        /** @brief 씬 @p path 의 프리로드 목록으로 세트를 만듭니다(붙들기 포함). 목록이 없거나 비었거나 껐으면 nullptr 입니다. */
        static unique_ptr<PreloadJob> createJob( const SceneEngineSubsystems& services, string_view path );
        /** @brief 경로 @p listAsset 로 세트를 만듭니다(붙들기 포함). 비었으면 nullptr 입니다. 쿠킹 목록과 워커가 모은 목록이 같은 설정으로 선다. */
        static unique_ptr<PreloadJob> createJob( const SceneEngineSubsystems& services, vector<string> listAsset );

    private:
        unique_ptr<PreloadJob> _pOpening; ///< 로드 중이거나 끝난 지 얼마 안 된 씬의 프리로드. 없으면 nullptr
        /// `_pOpening` 을 놓을 때 이어받은 공유 에셋. 캐시가 약한 참조라 놓으면 플레이 중 스폰 · 첫 접촉이 다시 읽는다 — 씬을 내릴 때까지 쥔다(언리얼 레벨 패키지가 하드 참조를 쥐는 자리)
        unique_ptr<AssetPinSet> _pSceneHold;
        SceneContentPreload     _playStart;  ///< 이미 열린 활성 씬의 플레이 시작 앞 미리 읽기(`SceneSubsystem::prepareScenePlay`). 플레이가 끝날 때까지 붙든다
        uint32                  _heldFrames; ///< 로드가 끝난 뒤 `_pOpening` 을 붙들고 지난 프레임 수
        vector<Ahead>           _listAhead;  ///< 열기 전에 미리 읽는 씬들
    };

    /** @brief 다 지어 활성으로 바꿀 씬과 그 씬이 답인 약속들입니다(`SceneLoadQueue::update`). */
    struct CompletedSceneLoad
    {
        unique_ptr<Scene>                  _scene;
        TaskPromise<SceneHandle>           _promise;
        optional<TaskPromise<SceneHandle>> _queuedPromise; ///< 같은 경로로 대기열에 들어 있던 요청의 약속

        /** @brief 요청자들에게 답 @p handle 을 줍니다. */
        void answer( const SceneHandle& handle )
        {
            _promise.setValue( handle );
            if ( _queuedPromise.has_value() )
                _queuedPromise->setValue( handle );
        }
    };

    /** @brief 활성으로 바꾸는 중인 씬 하나입니다(`SceneSubsystem::advanceActivation`). */
    struct SceneActivation
    {
        CompletedSceneLoad    _load{};                              ///< 씬은 `Accept` 가 로드된 씬 목록으로 옮긴다
        SceneDefaultsProgress _defaults{};                          ///< `Defaults` 의 진행
        Scene*                _pScene{ nullptr };                   ///< 들어오는 씬. `Accept` 뒤에 있다
        Scene*                _pPrevious{ nullptr };                ///< 나가는 씬. `Enter` 가 적는다. 없으면 nullptr
        SceneActivationStep   _step{ SceneActivationStep::Accept }; ///< 다음에 할 단계
    };

    /**
     * @brief 비동기 씬 로드 하나와 한 자리 대기열입니다(언리얼 `FSeamlessTravelHandler` 자리).
     * @details 요청 · 청크 대기 · 워커 잡 · 나눈 등록 · 다시 짓기까지 여기서 끝내고, 활성으로 바꾸는 일은 받은 쪽(`SceneSubsystem::updateTransitions`)이 한다.
     *          워커와 나누는 것은 `AsyncSceneLoadState` 뿐이고 나머지는 게임 스레드에서만 만집니다.
     */
    class SceneLoadQueue
    {
    public:
        explicit SceneLoadQueue( const SceneEngineSubsystems& services );

        SceneLoadQueue( const SceneLoadQueue& )            = delete;
        SceneLoadQueue& operator=( const SceneLoadQueue& ) = delete;

        /** @brief 새 서비스 묶음으로 빈 상태에서 다시 받기 시작합니다(`SceneSubsystem::initializeSubsystem`). */
        void open( const SceneEngineSubsystems& services );
        /** @brief 도는 로드 · 대기열 · 미리 읽기를 거두고 더 받지 않습니다. */
        void close();
        /** @brief `SceneSubsystem::loadSceneAsync` 의 본문입니다. 받아들인 요청은 @p onRequested 로 알립니다. */
        TaskFuture<SceneHandle> request( string_view path, SceneLoadType type, SceneLoadRequestedDelegate& onRequested );
        /** @brief 한 프레임 진행합니다. 나눈 등록은 @p budget 까지만 한다. 활성으로 바꿀 씬이 나왔으면 @p outLoad 에 채우고 true 입니다. */
        [[nodiscard]] bool update( const FrameTimeBudget& budget, CompletedSceneLoad& outLoad );
        /** @brief 로드가 도는 중 · 받기 앞 · 대기열이 있으면 true 입니다. */
        bool isBusy() const;
        /** @brief 워커에서 짓는 중인 로드가 끝날 때까지 기다립니다. @p pReason 은 오래 걸릴 때의 진단 글입니다. */
        void wait( const utf8* pReason ) const;
        void requestStop();
        void suspend();
        void replay( const SceneLoadRequestedHandler& handler ) const;
        void cancel();

        ScenePreloadSet&             getPreloads() { return _preloads; }
        const ScenePreloadSet&       getPreloads() const { return _preloads; }
        const SceneEngineSubsystems& getServices() const { return _asyncLoad->_services; }

    private:
        struct AsyncSceneLoadState
        {
            mutex                    _mutex;
            unique_ptr<Scene> _scene SW_GUARDED_BY( _mutex ); ///< 워커가 지은 씬 — 워커가 넣고 게임 스레드가 꺼낸다
            /// 쿠킹 목록(`ScenePreloadList`)이 없는 씬에서 워커가 지은 씬으로 모은 미리 읽을 에셋 — 게임 스레드가 나눈 등록 앞에서 꺼내 미리 읽기를 세운다
            vector<string> _listPreloadAsset SW_GUARDED_BY( _mutex );
            atomic<bool>                     _bReady{ SW_FALSE };
            atomic<bool>                     _bAccepting{ true };
            uint32                           _typeTableGeneration{ 0 }; ///< 로드를 띄울 때의 `TypeRegistry::getGeneration` — 다르면 짓는 동안 타입(생성 함수)이 바뀌었다
            /// 지금 로드의 중단 원천(`dispatch` 가 로드마다 새로 만들고 토큰을 잡 인자로 넘긴다 — 게임 스레드만 만진다). `requestStop`(종료)과
            /// 다른 경로의 요청이 대기열에 들 때(밀려난 로드) 올린다. `Scene::instantiate` 가 씬 오브젝트마다 읽는다
            StopSource               _stop;
            TaskPromise<SceneHandle> _promise{};
            SceneEngineSubsystems    _services{}; ///< 워커가 짓는 씬에 넘길 묶음(`open` 이 적는다 — 워커는 전역 표를 읽지 않는다)
        };
        /**
         * @brief 워커에 로드를 실제로 띄웁니다. 이 로드의 결과를 받을 약속을 함께 넘깁니다.
         * @details 요청 경로와 대기열 경로가 같은 자리로 모입니다 — 대기열에 넣은 요청자가 쥔 future 와 실제 로드의 약속이
         *          갈리지 않게.
         */
        bool dispatch( string_view path, TaskPromise<SceneHandle> promise, SceneLoadType type );
        /** @brief 워커에서 씬을 로드하는 잡 본문입니다. TaskArgs 는 AsyncSceneLoadState shared_ptr 와 경로 문자열입니다. */
        static void runJob( const TaskArgs& args );
        /** @brief 대기열 요청이 있으면 비우고 그 약속을 빈 핸들로 채웁니다(요청자의 future 가 끝나지 않은 채 남지 않게). */
        void discardQueuedRequest();
        /**
         * @brief 청크를 기다리는 씬(`_chunkWaitPath`)을 한 프레임 진행합니다 — 준비되면 로드를 띄우고, 실패하면 약속을 비우고, 다른 씬이 대기열에 들면 그것으로 바꾼다.
         * @details 언리얼 청크 설치를 기다린 뒤 맵을 여는 흐름 · 유니티 Addressables 의 `LoadSceneAsync` 가 의존 번들을 먼저 받는 것과 같은 자리다.
         */
        void updateChunkWait();
        /** @brief 워커가 모은 목록(`AsyncSceneLoadState::_listPreloadAsset`)을 꺼내, 대기열이 비었으면 미리 읽기를 세웁니다. */
        void beginCollectedPreload();
        /** @brief 여는 씬의 미리 읽기가 끝난 뒤(`ScenePreloadSet::isOpeningReady`) 워커가 지은 씬의 쥔 등록을 이번 프레임 몫만큼 부릅니다(`gv_sceneRegisterComponentsPerFrame` · @p budget). 이제 받아도 되면 true, 남았으면 false 입니다. */
        [[nodiscard]] bool processPendingRegistration( const FrameTimeBudget& budget );

    private:
        shared_ptr<AsyncSceneLoadState> _asyncLoad; ///< 늘 있다(잡이 늦게 끝나도 살아 있게 나눠 든다)
        ScenePreloadSet                 _preloads;
        string                          _queuedPath;
        string                          _inFlightPath;  ///< 지금 도는 로드의 경로(`dispatch`). 대기열 요청이 다른 경로면 그 로드를 멈춘다
        string                          _chunkWaitPath; ///< 미룬 청크(`AssetManager::prepareSceneChunks`)가 준비되기를 기다리는 씬 — 비어 있지 않으면 로드를 아직 띄우지 않았다(약속은 `_asyncLoad`)
        TaskPromise<SceneHandle>        _queuedPromise; ///< 대기열에 든 요청의 약속. 대기열은 한 자리이므로 이것도 하나다
        TaskHandle                      _loadHandle;
        /**
         * @brief 이 매니저가 띄운 씬 로드 태스크 전부를 묶는 그룹입니다(핸들 하나는 다시 띄우면 덮인다). 종료 · 취소는 엔진 전체(`waitAll`)가 아니라 이것만 기다립니다.
         * @details 처음 띄울 때 만들고 게임 스레드에서만 씁니다.
         */
        TaskGroupHandle _loadTaskGroup;
        atomic<bool>    _bLoadInFlight;
        SceneLoadType   _inFlightType;     ///< `_inFlightPath` 를 요청한 까닭
        SceneLoadType   _queuedType;       ///< `_queuedPath` 를 요청한 까닭
        uint8           _bRestartLoad : 1; ///< `suspend` 가 멈춰 둔 로드가 있다 — 다음 `update` 가 같은 약속으로 다시 띄운다
    };

    /** @brief 미리보기 씬(툴 창의 숨은 월드)과 그 키 · 정책입니다. 활성 씬 · 로드된 씬 목록과 따로 삽니다. */
    class PreviewSceneCollection
    {
    public:
        PreviewSceneCollection();

        /** @brief 받아들인 씬에 새 키를 매겨 맨 뒤에 넣습니다. */
        void add( unique_ptr<Scene> scene );
        /** @brief @p pScene 의 플레이를 끝내고 내립니다. 미리보기 씬이 아니면 false 입니다. */
        bool remove( Scene* pScene );
        /** @brief 정책을 바꿉니다. 미리보기 씬이 아니면 false 입니다. 오디오 · 물리 · 플레이 설정은 바로 적용됩니다. */
        bool setPolicy( Scene* pScene, const ScenePreviewPolicy& policy );
        /** @brief 이번 프레임에 그려질 씬(@p listDrawnSceneKey) 가운데 매니저가 틱하는 것을 틱합니다. */
        void update( RealSeconds unscaledDeltaTime, vector_reference<const SceneKey> listDrawnSceneKey );
        /** @brief @p pScene 의 칸입니다. 미리보기 씬이 아니거나 nullptr 이면 nullptr 입니다. */
        const SceneSubsystem::PreviewEntry* findEntry( const Scene* pScene ) const;
        /** @brief 키로 찾습니다. 없거나 활성 씬 키면 nullptr 입니다. */
        Scene*                                      findScene( SceneKey key ) const;
        const vector<SceneSubsystem::PreviewEntry>& getEntries() const { return _listEntry; }

    private:
        /** @brief 정책을 씬에 적용합니다(오디오 · 물리). 틱 방식은 `update` 가 읽는다. */
        static void applyPolicy( Scene& scene, const ScenePreviewPolicy& policy );
        /** @brief 정책의 플레이 설정에 맞춰 씬의 플레이 상태를 맞춥니다. */
        static void syncPlay( Scene& scene, bool bPlay );

    private:
        vector<SceneSubsystem::PreviewEntry> _listEntry;    ///< 만든 순서
        IDAllocator<uint32>                  _keyAllocator; ///< 미리보기 씬 키(다시 쓰지 않는다)
    };

    ScenePreloadSet::ScenePreloadSet()
        : _pOpening{}
        , _pSceneHold{}
        , _playStart{}
        , _heldFrames{ 0 }
        , _listAhead{}
    {
    }

    void ScenePreloadSet::clear()
    {
        _pOpening.reset();
        releaseSceneHold();
        _listAhead.clear();
    }

    SceneLoadQueue::SceneLoadQueue( const SceneEngineSubsystems& services )
        : _asyncLoad{ sw::make_shared<AsyncSceneLoadState>() }
        , _preloads{}
        , _queuedPath{}
        , _inFlightPath{}
        , _chunkWaitPath{}
        , _queuedPromise{}
        , _loadHandle{}
        , _loadTaskGroup{}
        , _bLoadInFlight{ false }
        , _inFlightType{ SceneLoadType::Travel }
        , _queuedType{ SceneLoadType::Travel }
        , _bRestartLoad{ SW_FALSE }
    {
        _asyncLoad->_services = services;
    }

    void SceneLoadQueue::open( const SceneEngineSubsystems& services )
    {
        _asyncLoad->_services = services;
        _asyncLoad->_bReady.store( false, std::memory_order_release );
        _asyncLoad->_bAccepting.store( true, std::memory_order_release );
        {
            scoped_lock<mutex> lock{ _asyncLoad->_mutex };
            _asyncLoad->_scene.reset();
        }
        _bLoadInFlight = false;
        _queuedPath.clear();
    }

    void SceneLoadQueue::close()
    {
        _preloads.clear(); // 붙든 에셋을 에셋 매니저가 살아 있는 동안 놓는다
        // 도는 로드를 기다려 거두고 대기열 · 청크 대기의 약속을 빈 핸들로 채운다(기다리는 쪽이 끝나지 않는 future 를 쥐지 않는다). 그 뒤로는 새 로드를 받지 않는다.
        cancel();
        _asyncLoad->_bAccepting.store( false, std::memory_order_release );
    }

    PreviewSceneCollection::PreviewSceneCollection()
        : _listEntry{}
        , _keyAllocator{}
    {
    }

    void PreviewSceneCollection::applyPolicy( Scene& scene, const ScenePreviewPolicy& policy )
    {
        if ( scene.getObjectManager() != nullptr )
        {
            scene.getObjectManager()->setPhysicsStepEnabled( policy._bPhysics );
            scene.getObjectManager()->applyPreviewPolicy( policy ); // 오디오 켜고 끄기 · 물리 고정 스텝은 그 서비스가 읽는다
        }
    }

    void PreviewSceneCollection::syncPlay( Scene& scene, bool bPlay )
    {
        GameObjectManager* pObjects = scene.getObjectManager();
        if ( pObjects == nullptr || pObjects->hasBegunPlay() == bPlay )
            return;
        if ( bPlay )
            pObjects->beginPlay();
        else
            pObjects->endPlay();
    }

    const SceneSubsystem::PreviewEntry* PreviewSceneCollection::findEntry( const Scene* pScene ) const
    {
        if ( pScene == nullptr )
            return nullptr;
        return VectorUtil::findIf( _listEntry, [pScene]( const SceneSubsystem::PreviewEntry& entry )
        { return entry._scene.get() == pScene; } );
    }

    void PreviewSceneCollection::add( unique_ptr<Scene> scene )
    {
        _listEntry.push_back( SceneSubsystem::PreviewEntry{ _keyAllocator.allocate(), std::move( scene ), ScenePreviewPolicy{} } );
    }

    SceneSubsystem::SceneSubsystem()
        : _listLoadedScene{}
        , _pActiveScene{ nullptr }
        , _pFocusedScene{ nullptr }
        , _sceneSerialAllocator{}
        , _bWorldPlaying{ SW_FALSE }
        , _bShutDown{ SW_FALSE }
        , _sceneGeneration{ 0 }
        , _pRenderBinding{ nullptr }
        , _services{ SceneEngineSubsystems::makeFromBoundEngine() }
        , _pLoads{ make_unique<SceneLoadQueue>( _services ) }
        , _pActivation{}
        , _pPreviews{ make_unique<PreviewSceneCollection>() }
        , _saveBlockReason{}
        , _onGameObjectsInvalidated{}
        , _onSceneLoadRequested{}
        , _onWorldPlayChanged{}
        , _onSceneActivated{}
        , _netLink{}
        , _heldPlaySnapshot{}
        , _activeUpdateSuspensionTarget{}
    {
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
        _pLoads->open( _services );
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
        _bShutDown = SW_TRUE; // 세운 관리자는 늘 쓸 수 있다(생성자가 다 준비한다) — 초기화를 부르지 않은 관리자도 똑같이 로드를 거두고 씬을 내린다
        _pLoads->close();
        discardActivation(); // 내릴 씬이라 마저 시작시키지 않는다
        // 미리보기 씬이 먼저다 — 로드된 씬과 서비스를 공유하지 않지만, 내리는 순서를 만든 순서의 역으로 둔다.
        while ( _pPreviews->getEntries().empty() == false )
        {
            (void)destroyPreviewScene( _pPreviews->getEntries().back()._scene.get() );
        }
        _pFocusedScene = nullptr;
        // 플레이는 알리는 길(`setScenePlaying`)로 끝낸다. 구독자가 끝 알림을 받고, 영속 표시도 여기서 잊는다(다시 연 매니저의 새 씬에서 같은 id 의 남의 오브젝트를 옮기지 않게).
        // 활성은 씬을 내리기 전에 비운다. 그래서 onEndPlay 는 아직 살아 있는 씬을 본다.
        setScenePlaying( false );
        deactivateScene();
        // 씬 정리는 소멸자 한 곳이 한다. 자리를 먼저 비운 채 소멸시켜, 소멸 중의 조회가 지우는 중인 목록을 보지 않게 한다.
        for ( unique_ptr<Scene>& scene : _listLoadedScene )
        {
            scene.reset();
        }
        _listLoadedScene.clear();
        broadcastGameObjectsInvalidated();
        SW_LOG_INFO_ID( "SceneSubsystem.ShutDown", "Shut down." );
    }

    Scene* SceneSubsystem::createEmptyActiveScene( string_view name )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        finishActivation();
        SceneActivation activation{};
        activation._load._scene = sw::make_unique<Scene>( name, _services );
        (void)advanceActivation( activation, FrameTimeBudget{} ); // 무제한 예산은 늘 한 번에 끝난다
        return activation._pScene;
    }

    void SceneSubsystem::closeLoadedScenes()
    {
        _pLoads->cancel();
        discardActivation();
        _pLoads->getPreloads().clearAhead();
        _listPersistentObjectID.clear();
        if ( _listLoadedScene.empty() )
            return;
        // 씬을 바꿀 때(`advanceActivation`)와 같은 순서 — 활성을 비우고 알린 뒤 내린다. 덧붙여 연 씬도 앞 게임의 것이다.
        deactivateScene();
        ++_sceneGeneration;
        broadcastGameObjectsInvalidated();
        while ( _listLoadedScene.empty() == false )
        {
            unloadScene( _listLoadedScene.back().get() );
        }
        if ( _services._pAssetManager != nullptr )
        {
            engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>().clearCompletionRecord();
            _pLoads->getPreloads().releaseSceneHold();
            (void)_services._pAssetManager->getCacheRegistry().collectUnusedAssets( 0 );
        }
    }

    void SceneSubsystem::applyScene( Scene& scene )
    {
        scene.setHandleSerial( _sceneSerialAllocator.allocate() );
        if ( scene.getObjectManager() != nullptr )
            scene.getObjectManager()->setPersistentStartHandler( SW_DELEGATE_METHOD( Delegate<void( GameObject* )>, &SceneSubsystem::markPersistent, this ) );
        // 하위 구간은 `GT.Scene.transitions.apply` 봉우리(결정적 실행은 등록을 여기서 한 번에 한다)를 등록 · 기본값 · 시작 · 내리기로 가른다.
        {
            SW_PROFILE_SCOPE( "GT.Scene.apply.register" );
            scene.finishHeldRegistration(); // 워커에서 지은 씬의 등록 · 로드 뒤 처리(게임 스레드) — 기본값 걸기 · 카메라 고르기가 레지스트리를 본다
        }
        // 기본 머티리얼 · 기본 카메라를 건다(디바이스가 없는 테스트는 건너뛴다). 메시 기본값은 `applySceneDefaults` 가 건다.
        if ( _pRenderBinding != nullptr && scene.initialize() == false )
            SW_LOG_WARNING_ID( "SceneSubsystem.SceneCouldNotAcquire", "Scene '%#' could not acquire its default material", scene.getName() );
    }

    bool SceneSubsystem::applySceneDefaults( Scene& scene, SceneDefaultsProgress& progress, const FrameTimeBudget& budget )
    {
        if ( _pRenderBinding == nullptr )
            return true;
        SW_PROFILE_SCOPE( "GT.Scene.apply.defaults" );
        return _pRenderBinding->applySceneDefaults( scene, progress, budget );
    }

    bool SceneSubsystem::advanceActivation( SceneActivation& activation, const FrameTimeBudget& budget )
    {
        while ( activation._step != SceneActivationStep::Done )
        {
            if ( advanceActivationStep( activation, budget ) == false )
                return false;
            if ( activation._step != SceneActivationStep::Done && budget.isExhausted() )
                return false;
        }
        return true;
    }

    bool SceneSubsystem::advanceActivationStep( SceneActivation& activation, const FrameTimeBudget& budget )
    {
        switch ( activation._step )
        {
            case SceneActivationStep::Accept:
            {
                // 렌더 스레드를 비우지 않는다 — 등록 · 기본값이 만지는 것은 플레이 중 스폰이 프레임마다 만지는 것과 같고(머티리얼은 게임 스레드 객체다), GPU 자원은 렌더 스레드가 만든다.
                activation._pScene = activation._load._scene.get();
                applyScene( *activation._pScene );
                _listLoadedScene.push_back( std::move( activation._load._scene ) );
                activation._step = SceneActivationStep::Defaults;
                return true;
            }
            case SceneActivationStep::Defaults:
            {
                if ( applySceneDefaults( *activation._pScene, activation._defaults, budget ) == false )
                    return false;
                activation._step = SceneActivationStep::Enter;
                return true;
            }
            case SceneActivationStep::Enter:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.carry" );
                activation._pPrevious = _pActiveScene;
                // 플레이 중이면 영속 루트를 들어오는 씬으로 옮겨 심는다 — 나가는 씬이 끝나기(endPlay) 전에, 상태가 살아 있을 때.
                if ( _bWorldPlaying && activation._pPrevious != nullptr )
                    carryPersistentObjects( activation._pPrevious, activation._pScene );
                activation._step = SceneActivationStep::EndPrevious;
                return true;
            }
            case SceneActivationStep::EndPrevious:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.endPrevious" );
                GameObjectManager* const pPreviousManager = Scene::findObjectManager( activation._pPrevious );
                const bool               bEnds            = _bWorldPlaying && pPreviousManager != nullptr;
                if ( bEnds && pPreviousManager->endPlay( budget ) == false )
                    return false;
                activation._step = SceneActivationStep::Activate;
                return true;
            }
            case SceneActivationStep::Activate:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.activate" );
                activateScene( *activation._pScene );
                activation._step = SceneActivationStep::Restore;
                return true;
            }
            case SceneActivationStep::Restore:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.restore" );
                // 내용을 갈아 끼우는 쪽(스냅숏 복원)은 문서 내용이 시작하기 앞인 여기서 한다(`SceneActivatedDelegate`).
                bool bPending = false;
                _onSceneActivated.broadcast( *activation._pScene, budget, bPending );
                if ( bPending )
                    return false;
                // 갈아 끼운 쪽이 비운 매니저를 이미 시작시켰으면 다시 시작하지 않는다.
                const GameObjectManager* const pManager    = activation._pScene->getObjectManager();
                const bool                     bNeedsStart = _bWorldPlaying && pManager != nullptr && pManager->hasBegunPlay() == false;
                activation._step                           = bNeedsStart ? SceneActivationStep::Start : SceneActivationStep::Leave;
                return true;
            }
            case SceneActivationStep::Start:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.start" );
                if ( activation._pScene->getObjectManager()->beginPlay( budget ) == false )
                    return false;
                activation._step = SceneActivationStep::Leave;
                return true;
            }
            case SceneActivationStep::Leave:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.leave" );
                ++_sceneGeneration;
                broadcastGameObjectsInvalidated();
                if ( activation._pPrevious != nullptr && _pFocusedScene == activation._pPrevious )
                    _pFocusedScene = nullptr; // 비우는 동안 툴이 겨누지 않게
                activation._step = SceneActivationStep::Unload;
                return true;
            }
            case SceneActivationStep::Unload:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.unload" );
                // 렌더 스레드를 비우지 않는다 — 오브젝트 해체는 플레이 중 파괴와 같은 길이다. 이전 씬의 자원은 `releaseHandle` 과 해제 큐가 GPU 뒤로 미룬다.
                if ( activation._pPrevious != nullptr && activation._pPrevious->unload( budget ) == false )
                    return false;
                activation._step = SceneActivationStep::Release;
                return true;
            }
            case SceneActivationStep::Release:
            {
                SW_PROFILE_SCOPE( "GT.Scene.apply.release" );
                const bool bHasPrevious = activation._pPrevious != nullptr;
                // 이미 낸 패킷이 이전 씬의 에셋을 읽고 있을 수 있다 — 아래에서 유예 없이 거두므로 렌더 스레드만 비운다.
                if ( bHasPrevious && _pRenderBinding != nullptr )
                    _pRenderBinding->flushRenderThread();
                unloadScene( activation._pPrevious );
                activation._pPrevious = nullptr;
                if ( _services._pAssetManager != nullptr )
                {
                    engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>().clearCompletionRecord();
                    _pLoads->getPreloads().releaseSceneHold(); // 나간 씬의 몫이다 — 들어온 씬의 것은 아직 여는 세트(`_pOpening`)가 쥔다
                    // 나간 씬만 쓰던 에셋은 유예 없이 거둔다(들어온 씬이 이미 잡은 것은 남는다).
                    if ( bHasPrevious )
                        (void)_services._pAssetManager->getCacheRegistry().collectUnusedAssets( 0 );
                }
                activation._step = SceneActivationStep::Done;
                return true;
            }
            case SceneActivationStep::Done:
            {
                break;
            }
        }
        return true;
    }

    void SceneSubsystem::continueActivation( const FrameTimeBudget& budget )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        SW_PROFILE_SCOPE( "GT.Scene.transitions.apply" );
        // 도는 동안 칸을 비운다 — 단계 안의 콜백(활성화 알림 · 컴포넌트 시작)이 보는 전환 상태가 나누지 않을 때와 같고, 거기서 `finishActivation` 이 와도 겹쳐 돌지 않는다.
        unique_ptr<SceneActivation> pActivation = std::move( _pActivation );
        if ( advanceActivation( *pActivation, budget ) == false )
        {
            _pActivation = std::move( pActivation );
            return;
        }
        const Scene& activated = *pActivation->_pScene;
        SW_DEV_CALL( _sceneLoad, onSceneActivated( activated ) );
        SW_LOG_INFO_ID( "SceneSubsystem.ActiveSceneSwapped", "Active scene swapped to '%#'", activated.getName() );
        pActivation->_load.answer( SceneHandle{ activated.getHandleSerial() } );
    }

    void SceneSubsystem::finishActivation()
    {
        if ( _pActivation != nullptr )
            continueActivation( FrameTimeBudget{} );
    }

    void SceneSubsystem::discardActivation()
    {
        const unique_ptr<SceneActivation> pActivation = std::move( _pActivation );
        if ( pActivation != nullptr )
            pActivation->_load.answer( SceneHandle{} );
    }

    bool SceneSubsystem::isStartingActiveScene() const
    {
        return _pActivation != nullptr && _pActivation->_step > SceneActivationStep::Enter;
    }

    /**
     * @brief 씬 파일을 워커 스레드에서 비동기로 로드하도록 요청하고 TaskFuture<SceneHandle> 를 반환합니다.
     */
    TaskFuture<SceneHandle> SceneSubsystem::loadSceneAsync( string_view path, SceneLoadType type )
    {
        return _pLoads->request( path, type, _onSceneLoadRequested );
    }

    TaskFuture<SceneHandle> SceneLoadQueue::request( string_view path, SceneLoadType type, SceneLoadRequestedDelegate& onRequested )
    {
        const SceneEngineSubsystems& services = getServices();
        if ( path.empty() )
        {
            SW_LOG_WARNING_ID( "SceneSubsystem.RequestLoadFutureEmptyPath", "loadSceneAsync: empty path" );
            return {};
        }
        if ( _asyncLoad->_bAccepting.load( std::memory_order_acquire ) == false )
        {
            SW_LOG_WARNING_ID( "SceneSubsystem.RequestLoadFutureManagerShuttingDown", "loadSceneAsync: manager is shutting down" );
            return {};
        }
        // 씬은 모든 타입 공급자가 등록을 끝낸 뒤(기동 단계 `ModuleLoadStage`)에만 읽는다. 그 전에 지으면 아직 오르지 않은 모듈의 컴포넌트가
        // `MissingComponent` 로 지어지고, 그 씬을 저장하면 그대로 남는다.
        // 타입 표를 받지 못한 매니저도 같은 이유로 거절한다 — 무엇으로 지을지 모른다.
        if ( services._pTypeRegistry == nullptr || services._pTypeRegistry->isEveryModuleTypeRegistered() == false )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SceneRequestedBeforeEvery", "Scene '%#' was requested before every module registered its types - refused (load it after the ModuleLoadStage startup step)", path );
            return {};
        }

        bool bExpected{ false };
        if ( _bLoadInFlight.compare_exchange_strong( bExpected, true ) == false )
        {
            // 대기열은 한 자리다. 앞에 있던 요청은 여기서 밀려나므로 그 요청자에게 실패를 알린다.
            discardQueuedRequest();

            // 도는 로드가 다른 경로면 그 결과는 어차피 버린다(`update` 의 대기열 처리) — 끝까지 짓지 않게 멈춘다. 멈춘 로드는 빈 결과를 내고
            // 그 뒤 대기열을 띄운다. 언리얼 `FlushAsyncLoading` 이 아니라 `CancelAsyncLoading` 자리다.
            if ( PathUtil::isSameAssetID( _inFlightPath, path ) == false ) // 씬 경로는 에셋 id 다
                _asyncLoad->_stop.requestStop();

            _queuedPath    = path;
            _queuedType    = type;
            _queuedPromise = TaskPromise<SceneHandle>{};
            SW_LOG_TRACE_ID( "SceneSubsystem.AsyncLoadFlightQueued", "Async load in flight — queued '%#'", path );
            TaskFuture<SceneHandle> queuedFuture = _queuedPromise.getFuture();
            onRequested.broadcast( _queuedPath, type, queuedFuture );
            return queuedFuture;
        }

        // `TaskPromise` 는 공유 상태를 가리키는 핸들이라 복사해도 같은 약속이다. 여기서 복사해 넘기고 원본으로 future 를 뽑는다.
        TaskPromise<SceneHandle> promise{};
        TaskFuture<SceneHandle>  future = promise.getFuture();
        // 띄우기 앞에 알린다 — 워커가 파일을 읽기 시작한 뒤에는 구독한 쪽이 "읽기 전" 의 디스크를 볼 수 없다. 띄우지 못하면 `dispatch` 가 약속을 빈 핸들로 끝낸다.
        onRequested.broadcast( string( path ), type, future );
        if ( dispatch( path, promise, type ) == false )
            return {};
        return future;
    }

    bool SceneLoadQueue::dispatch( string_view path, TaskPromise<SceneHandle> promise, SceneLoadType type )
    {
        const ScopedMemoryTag        memoryScope{ SceneSubsystem::kSubsystemMemoryTag };
        const SceneEngineSubsystems& services = getServices();
        // 로드를 띄울 곳(태스크)과 지을 표(타입)가 없으면 띄우지 않는다. 기다리는 쪽에는 실패로 알린다.
        if ( services._pTaskManager == nullptr || services._pTypeRegistry == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.SceneCannotLoadedScene", "Scene '%#' cannot be loaded - the scene manager has no task manager or type registry", path );
            _bLoadInFlight.store( false, std::memory_order_release );
            promise.setValue( SceneHandle{} );
            return false;
        }
        // 씬이 쓰는 미룬 청크(씬 청크 · 공유 청크)가 마운트될 때까지 로드를 띄우지 않는다 — 씬 파일 · 쿠킹본 · 에셋이 그 청크에 있다.
        if ( services._pAssetManager != nullptr )
        {
            const AsyncLoadState chunks = services._pAssetManager->prepareSceneChunks( path );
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
                _inFlightType        = type;
                _chunkWaitPath       = path;
                SW_LOG_TRACE_ID( "SceneSubsystem.WaitingForChunks", "dispatchLoad: '%#' waits for its pack chunks", path );
                return true;
            }
        }
        _bLoadInFlight.store( true, std::memory_order_release );
        _asyncLoad->_bReady.store( false, std::memory_order_release );
        _asyncLoad->_promise             = std::move( promise );
        _asyncLoad->_typeTableGeneration = services._pTypeRegistry->getGeneration();
        _asyncLoad->_stop                = StopSource{}; // 앞 로드가 밀려나며 올린 중단을 물려받지 않는다
        SW_DEV_CALL( _sceneLoad, onSceneLoadStarted( *this ) );
        _inFlightPath = path;
        _inFlightType = type;
        SW_LOG_TRACE_ID( "SceneSubsystem.DispatchLoad", "dispatchLoad: %#", path );

        shared_ptr<AsyncSceneLoadState> loadState = _asyncLoad;
        _loadHandle                               = services._pTaskManager->launchBackground(
            _loadTaskGroup,
            "SceneLoadAsync",
            SW_DELEGATE_FUNCTION( TaskArgsDelegate, SceneLoadQueue::runJob ),
            TaskArgs::make( loadState, string( path ), _asyncLoad->_stop.getToken() ) );
        if ( _loadHandle.isValid() == false )
        {
            _bLoadInFlight.store( false, std::memory_order_release );
            _asyncLoad->_promise.setValue( SceneHandle{} );
            return false;
        }
        _preloads.begin( services, path );
        return true;
    }

    unique_ptr<PreloadJob> ScenePreloadSet::createJob( const SceneEngineSubsystems& services, string_view path )
    {
        if ( SceneContentPreload::isEnabled() == false )
            return nullptr;
        // 목록은 쿠킹이 굽는다 — 쿠킹 전 Dev 실행은 목록이 없고, 그 씬은 예전처럼 에셋을 잡을 때 읽는다.
        const string listPath = ScenePreloadList::makeListPath( path );
        if ( listPath.empty() || AssetIO::hasAsset( AssetID{ listPath } ) == false )
            return nullptr;
        vector<string> listAsset;
        if ( ScenePreloadList::read( AssetID{ listPath }, listAsset ) == false )
            return nullptr; // 읽지 못한 이유는 읽기가 남겼다. 로드는 그대로 간다
        return createJob( services, std::move( listAsset ) );
    }

    unique_ptr<PreloadJob> ScenePreloadSet::createJob( const SceneEngineSubsystems& services, vector<string> listAsset )
    {
        if ( listAsset.empty() )
            return nullptr;
        if ( services._pAssetManager != nullptr )
            SceneContentPreload::appendDefaultAssetPaths( listAsset );
        return SceneContentPreload::createJob( services._pAssetManager, std::move( listAsset ) );
    }

    void SceneLoadQueue::beginCollectedPreload()
    {
        vector<string> listAsset;
        {
            scoped_lock<mutex> lock{ _asyncLoad->_mutex };
            listAsset.swap( _asyncLoad->_listPreloadAsset );
        }
        if ( _queuedPath.empty() ) // 다른 씬이 대기열에 들었으면 이 결과를 버린다
            _preloads.beginCollected( getServices(), std::move( listAsset ) );
    }

    void ScenePreloadSet::beginCollected( const SceneEngineSubsystems& services, vector<string> listAsset )
    {
        // 쿠킹 목록 · 앞선 미리 읽기가 이미 섰으면 세우지 않는다.
        if ( listAsset.empty() || _pOpening != nullptr )
            return;
        _pOpening   = createJob( services, std::move( listAsset ) );
        _heldFrames = 0;
        // 첫 요청을 지금 낸다 — 등록을 한 프레임에 다 부르면(결정적 실행) 다음 프레임의 `update` 는 등록 훅의 동기 로드보다 늦다.
        AssetStreamingQueueSubsystem* const pQueue = engine::EngineScopeUtil::findSubsystem<AssetStreamingQueueSubsystem>();
        if ( pQueue != nullptr && _pOpening != nullptr )
            _pOpening->update( *pQueue );
    }

    bool ScenePreloadSet::isOpeningReady() const
    {
        const bool bAllRead = _pOpening == nullptr || _pOpening->isComplete();
        if ( bAllRead || DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            return true;
        return engine::EngineScopeUtil::findSubsystem<AssetStreamingQueueSubsystem>() == nullptr; // 읽을 큐가 없으면(도구) 세트가 나아가지 않는다
    }

    void ScenePreloadSet::begin( const SceneEngineSubsystems& services, string_view path )
    {
        _heldFrames = 0;
        // 미리 읽던 씬이면 그 세트를 이어받고, 다른 씬이면 놓는다 — 붙든 파일이 새 씬의 몫을 밀어내지 않게.
        _pOpening.reset();
        for ( Ahead& ahead : _listAhead )
        {
            if ( ahead._path == path )
                _pOpening = std::move( ahead._pJob );
        }
        if ( _pOpening == nullptr )
            _pOpening = createJob( services, path );
        _listAhead.clear();
    }

    ScenePreloadResult ScenePreloadSet::request( const SceneEngineSubsystems& services, string_view path )
    {
        for ( Ahead& ahead : _listAhead )
        {
            if ( ahead._path != path )
                continue;
            ahead._heldFrames = 0;
            return ScenePreloadResult::Reading;
        }
        const bool bFull = _listAhead.size() >= static_cast<size_t>( static_cast<int32>( gv_scenePreloadAheadCount ) );
        size_t     oldest{ 0 };
        if ( bFull )
        {
            for ( size_t index = 1; index < _listAhead.size(); ++index )
            {
                if ( _listAhead[index]._heldFrames > _listAhead[oldest]._heldFrames )
                    oldest = index;
            }
            // 1 은 직전 프레임에 청했고 이번 프레임의 차례가 아직 오지 않은 칸이다. 목록을 열기 전에 거절해야 프레임마다 다시 읽지 않는다.
            if ( _listAhead[oldest]._heldFrames <= 1 )
                return ScenePreloadResult::NoSlot;
        }
        unique_ptr<PreloadJob> pJob = createJob( services, path );
        if ( pJob == nullptr )
            return ScenePreloadResult::NoList;
        if ( bFull )
            VectorUtil::removeAtSwap( _listAhead, oldest );
        _listAhead.push_back( Ahead{ string( path ), std::move( pJob ), 0 } );
        return ScenePreloadResult::Reading;
    }

    bool ScenePreloadSet::isDone( string_view path ) const
    {
        for ( const Ahead& ahead : _listAhead )
        {
            if ( ahead._path == path )
                return ahead._pJob->isComplete();
        }
        return true;
    }

    void ScenePreloadSet::update( const bool bLoadInFlight )
    {
        AssetStreamingQueueSubsystem* const pQueue    = engine::EngineScopeUtil::findSubsystem<AssetStreamingQueueSubsystem>();
        const uint32                        maxFrames = static_cast<uint32>( static_cast<int32>( gv_scenePreloadAheadFrames ) );
        for ( Ahead& ahead : _listAhead )
        {
            if ( pQueue != nullptr )
                ahead._pJob->update( *pQueue );
            ++ahead._heldFrames;
        }
        VectorUtil::removeIf( _listAhead, [maxFrames]( const Ahead& ahead )
        { return ahead._heldFrames >= maxFrames; } );
        if ( _pOpening == nullptr )
            return;
        if ( pQueue != nullptr )
            _pOpening->update( *pQueue );
        // 다 읽기 전에 놓으면 남은 파일이 첫 사용의 동기 로드가 된다(큰 씬은 로드 뒤 120 프레임 안에 다 못 읽었다). 큐가 없으면 더 나아가지 못하므로 프레임만 센다.
        const bool bReading = pQueue != nullptr && _pOpening->isComplete() == false;
        if ( bLoadInFlight || bReading )
            return;
        ++_heldFrames;
        if ( _heldFrames < static_cast<uint32>( static_cast<int32>( gv_scenePreloadHoldFrames ) ) )
            return;
        if ( _pSceneHold == nullptr ) // 남아 있으면 씬이 바뀌지 않은 로드(실패)다 — 도는 씬의 몫을 지킨다
            _pSceneHold = _pOpening->takeWeakPins();
        _pOpening.reset();
    }

    bool ScenePreloadSet::tryGetProgress( float32& outProgress ) const
    {
        if ( _pOpening == nullptr )
            return false;
        outProgress = _pOpening->getProgress();
        return true;
    }

    void SceneLoadQueue::runJob( const TaskArgs& args )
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
        const bool     bCollectPreload = bSuccess && SceneContentPreload::isEnabled() && preloadListPath.empty() == false && AssetIO::hasAsset( AssetID{ preloadListPath } ) == false;
        if ( bCollectPreload )
        {
            ScopedTimer collectTimer{ "Scene.load.preloadCollect" };
            newScene->collectPreloadAssetPaths( listPreloadAsset );
            // 셀로 나눈 씬 오브젝트와 꺼진 데이터 레이어의 것은 지은 씬에 없다. 쿠킹 목록처럼 씬이 그 몫까지 붙든다.
            const auto appendNodeAssetPaths = [&listPreloadAsset]( const vector<SceneDocument::GameObjectNode>& listNode )
            {
                vector<string> listNodeAsset;
                SceneContentPreload::collectNodeAssetPaths( listNode, listNodeAsset );
                listPreloadAsset.insert( listPreloadAsset.end(), listNodeAsset.begin(), listNodeAsset.end() );
            };
            for ( const SceneDocument::StreamingCell& cell : doc._listStreamingCell )
            {
                appendNodeAssetPaths( cell._listGameObjectNode );
            }
            for ( const SceneDataLayerSubsystem::Group& group : newScene->getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().getGroups() )
            {
                if ( group._bBuilt == false )
                    appendNodeAssetPaths( group._listNode );
            }
            VectorUtil::sortUnique( listPreloadAsset );
        }
        {
            scoped_lock<mutex> lock{ loadState->_mutex };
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
        // 로드를 두고 이어 가지 않는다 — 타입 표가 바뀌는 동안 로드가 옛 타입으로 짓는다.
        _pLoads->wait( "SceneSubsystem::waitForPendingLoad (reflected types are about to change)" );
    }

    void SceneSubsystem::releasePreloads()
    {
        // 여기 든 세트가 없어도 기다린다 — 셀 · 하위 레벨의 미리 읽기는 씬 서브시스템이 이 뒤(`onModuleUnloading`)에 놓는다.
        if ( _services._pAssetManager != nullptr )
            _services._pAssetManager->getLoadJobGroup().waitLoadTasks( "SceneSubsystem::releasePreloads" );
        _pLoads->getPreloads().clear();
    }

    void SceneLoadQueue::wait( const utf8* pReason ) const
    {
        // 이 큐가 띄운 로드(`dispatch`)만 기다린다. 로드 잡은 워커에서 파싱 · 인스턴스화만 하고 게임 스레드 일을 기다리지 않는다. 그래도 멈춤이 매달림으로 숨지 않게 시간으로 끊고 알린다.
        // 기다리는 동안 다른 일을 돕는다(양보 루프가 아니다).
        TaskSubsystem* const pTaskManager = getServices()._pTaskManager;
        if ( pTaskManager != nullptr )
            pTaskManager->waitTaskGroup( _loadTaskGroup, pReason );
    }

    void SceneSubsystem::requestAsyncLoadStop()
    {
        _pLoads->requestStop();
    }

    void SceneLoadQueue::requestStop()
    {
        _asyncLoad->_stop.requestStop();
        _asyncLoad->_bAccepting.store( false, std::memory_order_release );
    }

    void SceneSubsystem::suspendPendingLoad()
    {
        finishActivation();
        _pLoads->suspend();
    }

    void SceneLoadQueue::suspend()
    {
        // 청크를 기다리는 로드는 아직 아무것도 짓지 않았다 — 그대로 두면 다음 갱신이 이어 간다.
        const bool bLoading = _bLoadInFlight.load( std::memory_order_acquire );
        if ( bLoading == false || _chunkWaitPath.empty() == false )
            return;
        requestStop();
        wait( "SceneSubsystem::suspendPendingLoad" );
        {
            scoped_lock<mutex> lock{ _asyncLoad->_mutex };
            _asyncLoad->_scene.reset(); // 내릴 모듈의 컴포넌트로 지은 씬이다 — 코드가 있는 지금 없앤다
        }
        _asyncLoad->_bAccepting.store( true, std::memory_order_release );
        _bRestartLoad = SW_TRUE;
        _asyncLoad->_bReady.store( true, std::memory_order_release ); // 다음 `update` 가 같은 약속으로 다시 띄운다
    }

    void SceneSubsystem::replayPendingLoadRequests( const SceneLoadRequestedHandler& handler ) const
    {
        _pLoads->replay( handler );
    }

    void SceneLoadQueue::replay( const SceneLoadRequestedHandler& handler ) const
    {
        if ( handler.isBound() == false )
            return;
        if ( _bLoadInFlight.load( std::memory_order_acquire ) )
            handler( _inFlightPath, _inFlightType, _asyncLoad->_promise.getFuture() );
        if ( _queuedPath.empty() == false )
            handler( _queuedPath, _queuedType, _queuedPromise.getFuture() );
    }

    void SceneSubsystem::cancelPendingAsyncLoads()
    {
        finishActivation(); // 이미 바뀐 활성 씬은 되돌릴 수 없다
        _pLoads->cancel();
    }

    void SceneLoadQueue::cancel()
    {
        _bRestartLoad = SW_FALSE;
        _asyncLoad->_bAccepting.store( false, std::memory_order_release );

        // 엔진 전체를 기다리면 영구 태스크(오디오 등)가 취소를 막는다. 로드 잡은 `_bAccepting` 이 꺼진 것을
        // 보면 씬을 스스로 내리고 돌아와 약속을 건드리지 않는다 — 약속은 아래에서 한 번만 채운다(이중 해제 없음).
        wait( "SceneSubsystem::cancelPendingAsyncLoads" );

        _bLoadInFlight.store( false, std::memory_order_release );
        _chunkWaitPath.clear(); // 기다리던 씬의 약속은 아래에서 비운다
        discardQueuedRequest();

        scoped_lock<mutex> lock{ _asyncLoad->_mutex };
        _asyncLoad->_scene.reset();
        _asyncLoad->_bReady.store( false, std::memory_order_release );
        _asyncLoad->_bAccepting.store( true, std::memory_order_release );
        _asyncLoad->_promise.setValue( SceneHandle{} );
    }

    void SceneLoadQueue::discardQueuedRequest()
    {
        if ( _queuedPath.empty() )
            return;
        _queuedPath.clear();
        _queuedPromise.setValue( SceneHandle{} );
    }

    ScenePreloadResult SceneSubsystem::preloadScene( string_view path )
    {
        return _pLoads->getPreloads().request( _services, path );
    }

    bool SceneSubsystem::isScenePreloadDone( string_view path ) const
    {
        return _pLoads->getPreloads().isDone( path );
    }

    bool SceneSubsystem::tryGetLoadProgress( float32& outProgress ) const
    {
        return _pLoads->getPreloads().tryGetProgress( outProgress );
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
        const optional<DiskPath> absPath = engine::EngineScopeUtil::getSubsystem<AssetPaths>().toDiskPath( sourceID );
        return absPath.has_value() && writeActiveScene( AssetWriteKey{}.toWritablePath( *absPath ), sourceID );
    }

    bool SceneSubsystem::saveActiveSceneAs( const AbsolutePath& absPath )
    {
        const optional<AbsolutePath> outPath  = AbsolutePath::tryMake( AssetCookPath::toSourcePath( absPath.str(), SceneDocument::kAssetType ) );
        const string                 sourceID = outPath.has_value() ? engine::EngineScopeUtil::getSubsystem<AssetPaths>().toAssetID( *outPath ) : string{};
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
            // 씬 상속: 부모를 같은 길로 지어 다시 쓴 것과의 차이만 적는다.
            SceneDocument parent{};
            bool          bParentMade = false;
            {
                ScopedTimer parentTimer{ "Scene.save.base" };
                bParentMade = pScene->tryMakeInheritedDocuments( doc, parent );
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

    void SceneLoadQueue::updateChunkWait()
    {
        // 다른 씬이 대기열에 들었으면 기다리던 씬은 버린다(`update` 의 대기열 규칙과 같다).
        if ( _queuedPath.empty() == false && PathUtil::isSameAssetID( _queuedPath, _chunkWaitPath ) == false )
        {
            _chunkWaitPath.clear();
            _asyncLoad->_promise.setValue( SceneHandle{} );
            const string nextPath = std::move( _queuedPath );
            _queuedPath.clear();
            dispatch( nextPath, std::move( _queuedPromise ), _queuedType );
            return;
        }
        const AsyncLoadState chunks = getServices()._pAssetManager->prepareSceneChunks( _chunkWaitPath );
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
        dispatch( path, std::move( _asyncLoad->_promise ), _inFlightType );
    }

    /**
     * @brief 백그라운드에서 끝난 비동기 로드 결과를 메인 스레드의 안전한 시점에 활성 씬으로 바꿔 넣습니다.
     */
    void SceneSubsystem::updateTransitions()
    {
        updateTransitions( ClockReference::realTime() );
    }

    void SceneSubsystem::updateTransitions( const ClockReference& clock )
    {
        const ScopedMemoryTag     memoryScope{ kSubsystemMemoryTag };
        const EngineConfig* const pConfig = ISubsystemLocator::findSubsystemFrom<EngineConfig>( _services._pEngineSubsystems );
        // 엔진 설정이 없는 범위(도구 · 손으로 묶은 테스트)는 보여 줄 프레임이 없어 나누지 않는다.
        FrameTimeBudget budget = pConfig != nullptr ? FrameTimeBudget::fromMicroseconds( pConfig->_sceneTransition._activationBudgetMicroseconds, clock ) : FrameTimeBudget{};
        budget.start();
        if ( _pActivation == nullptr )
        {
            CompletedSceneLoad load{};
            if ( _pLoads->update( budget, load ) == false )
                return;
            _pActivation        = make_unique<SceneActivation>();
            _pActivation->_load = std::move( load );
        }
        continueActivation( budget );
    }

    bool SceneLoadQueue::update( const FrameTimeBudget& budget, CompletedSceneLoad& outLoad )
    {
        // 하위 구간은 `GT.Scene.transitions` 의 평균(미리 읽기 · 나눈 등록)과 봉우리(씬 교체)를 갈라 보게 한다.
        {
            SW_PROFILE_SCOPE( "GT.Scene.transitions.preload" );
            _preloads.update( _bLoadInFlight.load( std::memory_order_acquire ) );
        }
        if ( _chunkWaitPath.empty() == false )
        {
            updateChunkWait();
            return false;
        }
        if ( _asyncLoad->_bReady.load( std::memory_order_acquire ) == false )
            return false;
        {
            SW_PROFILE_SCOPE( "GT.Scene.transitions.collectedPreload" );
            beginCollectedPreload();
        }
        bool bRegistrationDone = false;
        {
            SW_PROFILE_SCOPE( "GT.Scene.transitions.register" );
            bRegistrationDone = processPendingRegistration( budget );
        }
        if ( bRegistrationDone == false )
            return false; // 남은 등록은 다음 프레임에 — 그동안 로드는 진행 중으로 보인다(`isTransitioning`)

        unique_ptr<Scene> pendingScene;
        {
            scoped_lock<mutex> lock{ _asyncLoad->_mutex };
            pendingScene = std::move( _asyncLoad->_scene );
        }
        _asyncLoad->_bReady.store( false, std::memory_order_release );
        _bLoadInFlight.store( false, std::memory_order_release );
        _loadHandle = {};

        // 짓는 동안 타입 표가 바뀌었으면(핫 리로드가 키트 · SWGame 을 내렸다 다시 올렸다) 그 씬은 워커가 지을 때의
        // 표로 지어져, 아직 오르지 않은 모듈의 컴포넌트가 빠진다(못 만든 컴포넌트는 `MissingComponent` 로 남는다). 버리고 같은 경로를 다시
        // 띄운다. 대기열이 다른 경로면 어차피 이 결과를 버리므로 아래에 맡긴다. 대기열이 같은 경로면 아래는 이 결과를 그대로 쓰므로
        // 여기서 다시 짓는다. 대기열은 그대로 두어, 다시 지은 결과가 두 요청자를 함께 채운다.
        // 리로드가 멈춰 둔 로드(`suspend`)도 같은 길이다 — 지은 것은 코드가 있을 때 이미 없앴다.
        const bool bSuspended             = _bRestartLoad == SW_TRUE;
        _bRestartLoad                     = SW_FALSE;
        const string loadedPath           = pendingScene != nullptr ? pendingScene->getSourcePath() : ( bSuspended ? _inFlightPath : string{} );
        const bool   bQueuedSamePath      = _queuedPath.empty() == false && loadedPath.empty() == false && PathUtil::isSameAssetID( loadedPath, _queuedPath );
        const bool   bTypeTableChanged    = getServices()._pTypeRegistry != nullptr && _asyncLoad->_typeTableGeneration != getServices()._pTypeRegistry->getGeneration();
        const bool   bReloadForTypeChange = ( _queuedPath.empty() || bQueuedSamePath ) && ( bSuspended || ( pendingScene != nullptr && bTypeTableChanged ) );
        if ( bReloadForTypeChange )
        {
            SW_LOG_INFO_ID( "SceneSubsystem.ReflectedTypesChangedWhile", "Modules or reflected types changed while '%#' was loading — loading it again", loadedPath );
            pendingScene.reset();
            dispatch( loadedPath, std::move( _asyncLoad->_promise ), _inFlightType );
            return false;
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
                _asyncLoad->_promise.setValue( SceneHandle{} );
                pendingScene.reset();
                // 대기열 요청자의 약속을 그대로 들고 간다. `loadSceneAsync` 를 다시 불러 약속을 새로 만들면
                // 대기열에 넣은 쪽이 쥔 future 는 바로 위에서 nullptr 로 닫힌 것이 되어, 자기 씬이 활성이 되는데도 실패를 받는다.
                dispatch( nextPath, std::move( _queuedPromise ), _queuedType );
                return false;
            }
        }

        if ( pendingScene == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneSubsystem.AsyncLoadFailed", "Async load failed" );
            _asyncLoad->_promise.setValue( SceneHandle{} );
            if ( bQueuedSatisfiedByThisLoad )
                _queuedPromise.setValue( SceneHandle{} );
            return false;
        }

        // 약속은 교체 앞에 넘긴다(복사해도 같은 약속) — 교체 안의 알림(`onSceneActivated` 의 깨진 복원 뒤 다시 열기 · 컴포넌트 시작)이 새 로드를 맡기면 칸의 약속이 그 로드의 것으로 바뀐다.
        outLoad._scene   = std::move( pendingScene );
        outLoad._promise = _asyncLoad->_promise;
        if ( bQueuedSatisfiedByThisLoad )
            outLoad._queuedPromise = _queuedPromise;
        SW_DEV_CALL( _sceneLoad, onSceneBuilt( *this, *outLoad._scene ) );
        return true;
    }

    bool SceneLoadQueue::processPendingRegistration( const FrameTimeBudget& budget )
    {
        // 결정적 실행은 `FrameCountLimit` 이 상한을 풀어 한 프레임에 모두 부른다(언리얼 FlushAsyncLoading 자리).
        const FrameCountLimit limit      = gv_sceneRegisterComponentsPerFrame <= 0 ? FrameCountLimit{} : FrameCountLimit::fromCount( static_cast<uint32>( gv_sceneRegisterComponentsPerFrame ) );
        const bool            bAllAtOnce = limit.isUnlimited();
        // 어차피 버릴 결과(다른 경로가 대기 · 타입 표가 바뀜)는 훅을 부르지 않는다 — 내릴 모듈의 훅을 돌리지 않는다.
        const bool bTypeTableChanged = getServices()._pTypeRegistry != nullptr && _asyncLoad->_typeTableGeneration != getServices()._pTypeRegistry->getGeneration();
        Scene*     pScene{ nullptr };
        {
            scoped_lock<mutex> lock{ _asyncLoad->_mutex }; // 워커는 끝났다(`_bReady`) — 칸만 읽고 훅은 잠금 밖에서 부른다
            pScene = _asyncLoad->_scene.get();
        }
        const bool bDiscard = pScene == nullptr || bTypeTableChanged || ( _queuedPath.empty() == false && PathUtil::isSameAssetID( pScene->getSourcePath(), _queuedPath ) == false );
        if ( bDiscard == false && _preloads.isOpeningReady() == false )
            return false;
        if ( bAllAtOnce || bDiscard )
            return true; // `applyScene` 이 끝낸다
        return pScene->processHeldRegistration( limit.getMaxCount(), budget );
    }

    /**
     * @brief 활성 씬을 매 프레임 갱신합니다.
     */
    void SceneSubsystem::update( GameSeconds deltaTime )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        const bool            bHeld = _activeUpdateSuspensionTarget.hasSubscription() || isStartingActiveScene();
        if ( _pActiveScene == nullptr || bHeld )
            return;

        _pActiveScene->update( deltaTime );
    }

    Subscription SceneSubsystem::suspendActiveSceneUpdate()
    {
        return _activeUpdateSuspensionTarget.makeSubscription();
    }

    Scene* SceneSubsystem::createPreviewScene( string_view name, const ScenePreviewPolicy& policy )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        unique_ptr<Scene>     scene  = sw::make_unique<Scene>( name, _services );
        Scene* const          pScene = scene.get();
        // 메시 기본값(`applySceneDefaults`)은 걸지 않는다 — 막 만든 씬에는 메시가 없고, 그 함수의 무제한 예산은 이 씬과 무관하게 캐시에 쌓인 머티리얼의 셰이더를 게임 스레드에서 모두 기다린다(4 ~ 25 ms).
        applyScene( *pScene );
        _pPreviews->add( std::move( scene ) );
        (void)_pPreviews->setPolicy( pScene, policy ); // 방금 넣은 미리보기 씬이라 늘 찾는다
        return pScene;
    }

    bool SceneSubsystem::destroyPreviewScene( Scene* pScene )
    {
        if ( _pPreviews->findEntry( pScene ) == nullptr )
            return false;
        if ( _pFocusedScene == pScene )
            _pFocusedScene = nullptr;
        return _pPreviews->remove( pScene );
    }

    bool PreviewSceneCollection::remove( Scene* pScene )
    {
        const SceneSubsystem::PreviewEntry* const pEntry = findEntry( pScene );
        if ( pEntry == nullptr )
            return false;
        const size_t index = static_cast<size_t>( pEntry - _listEntry.data() );
        syncPlay( *pScene, false );       // 씬이 살아 있는 동안 끝낸다
        _listEntry[index]._scene.reset(); // 정리는 소멸자 한 곳이 한다. 목록을 옮기기 전에 소멸시킨다
        VectorUtil::removeAt( _listEntry, index );
        return true;
    }

    const vector<SceneSubsystem::PreviewEntry>& SceneSubsystem::getPreviewScenes() const
    {
        return _pPreviews->getEntries();
    }

    optional<SceneKey> SceneSubsystem::getPreviewSceneKey( const Scene* pScene ) const
    {
        const PreviewEntry* const pEntry = _pPreviews->findEntry( pScene );
        if ( pEntry == nullptr )
            return nullopt;
        return SceneKey::makePreview( pEntry->_key );
    }

    optional<SceneKey> SceneSubsystem::findSceneKeyOf( const GameObjectManager* pManager ) const
    {
        if ( pManager == nullptr )
            return nullopt;
        for ( const PreviewEntry& entry : _pPreviews->getEntries() )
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
        outListScene.reserve( _listLoadedScene.size() + _pPreviews->getEntries().size() );
        for ( const unique_ptr<Scene>& scene : _listLoadedScene )
        {
            if ( scene != nullptr )
                outListScene.push_back( scene.get() );
        }
        for ( const PreviewEntry& entry : _pPreviews->getEntries() )
        {
            if ( entry._scene != nullptr )
                outListScene.push_back( entry._scene.get() );
        }
    }

    Scene* SceneSubsystem::findPreviewScene( const SceneKey key ) const
    {
        return _pPreviews->findScene( key );
    }

    Scene* PreviewSceneCollection::findScene( const SceneKey key ) const
    {
        if ( key.isActive() )
            return nullptr;
        const SceneSubsystem::PreviewEntry* const pEntry = VectorUtil::findBy<&SceneSubsystem::PreviewEntry::_key>( _listEntry, key.getPreviewKey() );
        return pEntry != nullptr ? pEntry->_scene.get() : nullptr;
    }

    bool PreviewSceneCollection::setPolicy( Scene* pScene, const ScenePreviewPolicy& policy )
    {
        const SceneSubsystem::PreviewEntry* const pEntry = findEntry( pScene );
        if ( pEntry == nullptr )
            return false;
        _listEntry[static_cast<size_t>( pEntry - _listEntry.data() )]._policy = policy;
        applyPolicy( *pScene, policy );
        syncPlay( *pScene, policy._bPlay );
        return true;
    }

    const ScenePreviewPolicy* SceneSubsystem::findPreviewPolicy( const Scene* pScene ) const
    {
        const PreviewEntry* const pEntry = _pPreviews->findEntry( pScene );
        return pEntry != nullptr ? &pEntry->_policy : nullptr;
    }

    void SceneSubsystem::updatePreviewScenes( RealSeconds unscaledDeltaTime, vector_reference<const SceneKey> listDrawnSceneKey )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        _pPreviews->update( unscaledDeltaTime, listDrawnSceneKey );
    }

    void PreviewSceneCollection::update( RealSeconds unscaledDeltaTime, vector_reference<const SceneKey> listDrawnSceneKey )
    {
        for ( SceneSubsystem::PreviewEntry& entry : _listEntry )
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
        for ( const PreviewEntry& entry : _pPreviews->getEntries() )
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
        return _pLoads->isBusy() || _pActivation != nullptr;
    }

    bool SceneLoadQueue::isBusy() const
    {
        const bool bPendingReady = _asyncLoad->_bReady.load( std::memory_order_acquire );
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

    void SceneSubsystem::activateScene( Scene& scene )
    {
        _pActiveScene = &scene;
        // 넷 링크는 플레이가 시작되기 전(`beginPlay` 앞)에 활성 씬에만 올린다 — 올리는 것이 곧 월드를 여는 것이라, 활성이 아닌 씬이 월드를 바꾸지 않는다.
        // 미리보기 씬은 만드는 쪽(가상 서버 하니스)이 자기 링크를 올린다.
        GameObjectManager* const pManager = scene.getObjectManager();
        if ( _netLink.isComplete() && pManager != nullptr )
            (void)pManager->getSubsystem<SceneNetContextSubsystem>().link( _netLink, SceneNetContextSubsystem::computeSceneID( scene.getSourcePath() ) );
    }

    void SceneSubsystem::deactivateScene()
    {
        // 플레이 중이면 나가는 씬을 끝낸다(씬을 내리기 전 — 언로드는 활성을 먼저 비운다). 나눠 끝내던 씬이면 남은 것부터 잇는다.
        GameObjectManager* const pManager = findActiveObjectManager();
        if ( _bWorldPlaying && pManager != nullptr )
            pManager->endPlay();
        _pActiveScene = nullptr;
    }

    void SceneSubsystem::setNetContext( const SceneNetContext& value )
    {
        finishActivation();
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

    bool SceneSubsystem::prepareScenePlay()
    {
        const bool bNothingToRead = _bWorldPlaying || _pActiveScene == nullptr || isTransitioning();
        return bNothingToRead || _pLoads->getPreloads().updatePlayStart( *_pActiveScene );
    }

    void SceneSubsystem::setScenePlaying( bool bPlaying )
    {
        if ( bPlaying == false )
            _pLoads->getPreloads().releasePlayStart();
        if ( _bWorldPlaying == bPlaying )
            return;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 호스트 루프 · 에디터가 부르고 월드의 시작 · 끝 콜백이 이 안에서 돈다
        finishActivation();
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
            deactivateScene();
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
            const SceneSubsystem* pSceneManager = EngineScopeUtil::findSubsystem<SceneSubsystem>();
            return pSceneManager != nullptr ? pSceneManager->findActiveObjectManager() : nullptr;
        }

        Scene* ActiveSceneUtil::findActiveScene()
        {
            const SceneSubsystem* pSceneManager = EngineScopeUtil::findSubsystem<SceneSubsystem>();
            return pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
        }
    } // namespace engine

    // 씬 매니저가 서브시스템이다 — 씬이 바뀌면 되돌리기 기록을 비우는 구독도 그것이 건다.
    SW_ENGINE_SUBSYSTEM( SceneSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
