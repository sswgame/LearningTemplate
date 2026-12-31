#include "pch.h"

#include "Engine/System/Launch/Engine.h"

#include "Core/Base/BuildConfig.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/thread.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Diagnostics/SubsystemTimingReport.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Animation/Retarget/PoseRetargeter.h"
#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Audio/Interface/IEngineAudio.h"
#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Base/Subsystem/QuitRequestSubsystem.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Content/ScopedGameplayFrame.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/MemoryBudgetSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"
#include "Engine/Diagnostics/Telemetry/TelemetrySubsystem.h"
#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Rendering/Graphics/Diagnostics/IVisualLogger.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIInitResult.h"
#include "Engine/Rendering/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/View/FrameSkipSubsystem.h"
#include "Engine/Rendering/Graphics/View/FrameViewports.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/DevOnlyArguments.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/GameSelection.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/System/Module/ModuleAutoRegisterHeads.h"
#include "Engine/System/Subsystem/CommandLineSubsystem.h"
#include "Engine/System/Subsystem/ContentRootSubsystem.h"
#include "Engine/System/Subsystem/CrashHandlerSubsystem.h"
#include "Engine/System/Subsystem/DiagnosticsSubsystem.h"
#include "Engine/System/Subsystem/HashedStringPoolSubsystem.h"
#include "Engine/System/Subsystem/LoggerSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/StringTable.h"
#include "Engine/UI/Interface/IEngineUI.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "sw/config/BuildTarget.gen.h"
#include "sw/config/ConfigConstants.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /**
     * @struct Engine::Frame
     * @brief 엔진 루프 한 번이 도는 단계들입니다. 순서와 할당의 용도는 `runBegin` · `runGameStep` · `runUpdate` · `runEnd` 의 단계 표가 말하고, 루프 함수는 표만 돌립니다(`FrameStep`).
     */
    struct Engine::Frame
    {
        using Step = FrameStep<Frame>;

        Engine&                           _engine;
        const Borrowed&                   _borrowed;                            ///< 엔진이 찾아 둔 것
        FrameTiming&                      _timing;                              ///< 이번 프레임의 시간
        const FrameViewports*             _pViews{ nullptr };                   ///< `runUpdate` 에만 있다
        const ViewCameraProviderDelegate* _pSceneViewCameraProvider{ nullptr }; ///< `runUpdate` 에만 있다
        GameSeconds                       _deltaTime{};                         ///< 이번 걸음의 게임 시간
        uint32                            _viewWidth{ 0 };                      ///< 게임이 그려지는 픽셀 크기(`Engine::update` 가 정한다)
        uint32                            _viewHeight{ 0 };
        SceneTick                         _sceneTick{ SceneTick::Run };

        void         runBegin();
        GameStepFlow runGameStep();
        void         runUpdate();
        void         runEnd();

    private:
        // 프레임 시작
        void notifyFrameBegin();
        void beginInput();
        void processUIInput();
        // 게임 걸음마다 — `runGameStep` 과 `runUpdate` 가 같이 쓴다.
        /**
         * @brief 걸음 몫(에셋 도착 · 스트리밍 · 씬 전환 · 이벤트)을 돌아야 하면 true 입니다.
         * @details `Done` 이면 방금 닫은 걸음이 `advanceGameStep` 에서 이미 돌렸다. 씬 틱 없이 한 번 더 돌면 걸음 처리기가 본 상태가 프레임 끝 전에 바뀐다.
         */
        bool isGameStepDue() const { return _sceneTick != SceneTick::Done; }
        /** @brief 결정적 실행이면 걸린 에셋 일을 모두 끝냅니다. */
        void finishDeterministicAssetJobs();
        void updateAssetStreaming();
        void updateSceneTransitions();
        void processEvents();
        /** @brief 이 프레임의 게임 단계가 동기 읽기 없이 돌아야 하는지입니다(`ScopedGameplayFrame`). */
        bool isGameplayRunning() const;
        /** @brief 활성 씬을 한 걸음 틱합니다. */
        void         tickActiveScene();
        void         tickGameStepScene();
        GameStepFlow finishGameStep();
        // 갱신
        void beginGlyphFrame();
        void reloadDependentAssets();
        void collectUnusedAssets();
        void updateAudio();
        /**
         * @brief 활성 씬을 틱합니다. 게임 카메라와 입력이 쓰는 게임 화면 크기를 틱 전에 적고, 미리보기 씬은 활성 씬의 정지 · 재생과 무관하게 돌립니다.
         * @details 미리보기 씬은 호스트가 이번 프레임에 그려 달라고 한 씬만 틱합니다(`ScenePreviewTick::WhenDrawn`).
         */
        void updateScenes();
        /** @brief 오디오 갱신이 워커에 넘긴 장치 없는 렌더와 합류합니다. */
        void completeAudio();
        void notifyAfterSceneTick();
        /** @brief 런타임 UI 를 이번 프레임의 게임 상태로 돌립니다(게임 틱 뒤 · 렌더 패킷 앞). 뷰포트는 게임이 그려지는 화면으로 정합니다. */
        void updateRuntimeUI();
        void submitRenderFrame();
        void completeRuntimeUI();
        // 프레임 끝
        void endProfiler();
        void updateMemoryBudget();
        void notifyFrameEnd();
        void endInput();
        void endDebugDraw();
    };

    Engine::Engine()
        : _coreScope{}
        , _sharedScope{}
        , _configReloadedSubscription{}
        , _listFrameListener{}
        , _headlessState{}
        , _rhiInitResult{ RHIInitResult::NotStarted }
        , _timing{}
        , _startup{}
        , _borrowed{}
    {
    }

    Engine::~Engine() = default;

    CommandLine* Engine::getCommandLine() const
    {
        return _borrowed._pCommandLineSubsystem != nullptr ? &_borrowed._pCommandLineSubsystem->getCommandLine() : nullptr;
    }

    // 길이를 나누지 않는다: 기동 순서(코어 → 역할 → 공용 범위 → 기동 단계 구성 → 서브시스템 칸 표 → 기동 → 관찰자)가 곧 뜻인 기동 열이다. 단계 사이를 지역값
    // (`hostMask` · `startupParts` · `bDedicatedServer`)이 이어 주고 단계마다 실패하면 바로 나가므로, 함수로 가르면 같은 값을 넘기는 매개변수 묶음만 늘고
    // 순서가 호출자 한 곳에서 안 보인다. 공용 · 기동 단계에 무엇이 서는지는 서브시스템마다 제 .cpp 의 등록 줄이 말한다(`EngineSubsystemRegistration.h`).
    bool Engine::initialize( int32 argc, utf8* pArgv[], SubsystemHostMask hostMask, SubsystemCollection* pHostScope )
    {
        // 범위는 호스트 아래 셋이다. 호스트(엔진을 띄운 쪽이 들고, 엔진보다 먼저 서서 나중에 사라진다 — 모듈 라이브러리 창구 · 자동화 실행기) 아래로
        // 코어(진단 도구 · 이름 풀 · 로거 · 명령줄 · 크래시 핸들러 · 콘텐츠 루트) → 공용(엔진 범위의 모든 것보다 오래 사는
        // 공용 서브시스템) → 엔진(기동 단계). 아래 범위가 모두 선 뒤에 위 범위를 세우고, 위 범위가 모두 사라진 뒤에 아래 범위를 내린다 — 범위 사이의
        // 순서는 의존으로 적지 않는다. 공용 범위의 객체는 이름 풀 · 로거가 선 뒤에 만든다(생성자가 이름 · 블록을 잡는다). 테스트 하네스도 같은 세 범위다(호스트 범위는 없다).
        _coreScope.setParentScope( pHostScope );
        // 코어 범위는 호스트 값(명령줄 인자)을 서로 넘겨 만들고 수가 적어 등록 줄 없이 여기서 채운다. 안의 객체를 묶는 서브시스템 칸은 주인 서브시스템의 .cpp 가 등록한다(`SW_ENGINE_SUBSYSTEM_SLOT`).
        // 교착 탐지(`-deadlock-detection`)는 명령줄 표가 서기 전에 읽는다 — 진단 서브시스템이 코어 범위의 첫째라, 잠금 추적을 그보다 늦게 켜면 이미 쥔 잠금을 놓친다.
        // 할당 추적(`-memory-tracking`)도 같다 — 늦게 켜면 그 앞에 잡힌 블록을 세지 않아 살아 있는 양이 0 에 가깝게 나온다.
        const bool            bDeadlockDetection = build::kDiagnosticArguments && CommandLine::isFlagGivenBeforeParse( argc, pArgv, DevOnlyArguments::kDeadlockDetection );
        const bool            bMemoryTracking    = build::kDiagnosticArguments && CommandLine::isFlagGivenBeforeParse( argc, pArgv, DevOnlyArguments::kMemoryTracking );
        DiagnosticsSubsystem& diagnostics        = _coreScope.emplaceSubsystem<DiagnosticsSubsystem>( build::kMemoryDiagnostics, bDeadlockDetection, bMemoryTracking );
        _coreScope.emplaceSubsystem<HashedStringPoolSubsystem>();
        CommandLineSubsystem& commandLine = _coreScope.emplaceSubsystem<CommandLineSubsystem>( argc, pArgv );
        _borrowed._pCommandLineSubsystem  = &commandLine;
        _coreScope.emplaceSubsystem<LoggerSubsystem>( commandLine );
        CrashHandlerSubsystem& crashHandler = _coreScope.emplaceSubsystem<CrashHandlerSubsystem>( &commandLine );
        ContentRootSubsystem&  contentRoot  = _coreScope.emplaceSubsystem<ContentRootSubsystem>( crashHandler, ISubsystemLocator::findSubsystemFrom<const IContentFileSource>( pHostScope ) );
        _borrowed._pMemoryBudget            = &_coreScope.emplaceSubsystem<MemoryBudgetSubsystem>( crashHandler );
        // 서브시스템 안의 객체도 서브시스템 칸이다 — 그 타입으로 건다(새 범위라 겹치지 않는다).
        (void)_coreScope.exposeMember( commandLine, commandLine.getCommandLine() );      // 명령줄 — 주인은 명령줄 서브시스템이다(초기화 중 조회는 그 의존을 선언해야 한다)
        (void)_coreScope.exposeMember( commandLine, commandLine.getGlobalVariables() );  // 전역 변수 표 — 같은 주인
        (void)_coreScope.exposeMember( contentRoot, contentRoot.getAssetPaths() );       // 에셋 경로 상태 — 주인은 콘텐츠 루트 서브시스템 하나다
        (void)_coreScope.exposeMember( contentRoot, contentRoot.getAssetTags() );        // 에셋 조건 태그 — 같은 주인
        (void)_coreScope.exposeMember( contentRoot, contentRoot.getAssetComposition() ); // 합성 기록 · 덮어쓰기 층 — 같은 주인
        (void)_coreScope.exposeMember( contentRoot, contentRoot.getAssetIOPolicy() );    // 읽기 · 저장 정책의 사본 — 같은 주인
        (void)_coreScope.exposeMember( crashHandler, crashHandler.getHandler() );        // 크래시 처리기 — 주인은 크래시 서브시스템 하나다
        if ( _coreScope.initializeAll( SubsystemHostMask::All ) == false )
        {
            // 정렬 오류(선언 오타 · 순환)는 로거가 서기 전일 수 있다 — 낮은 층 보고는 stderr 에 동기로 쓰고 로거가 있으면 로그에도 남긴다.
            SW_LOW_LEVEL_ERROR_ID( "Engine.CoreScopeFailed", "Engine core scope failed: %s", _coreScope.getError().c_str() );
            return false;
        }
        (void)_coreScope.registerBorrowed( diagnostics.findMemoryProfiler() ); // 진단 도구를 껐으면(배포본) 없어(nullptr) 걸지 않는다 — 선택 칸이다
        // 렌더 진단 정책을 명령줄(`-gv_…`, 코어 범위의 명령줄이 막 적용했다)이 든 값으로 내보낸다 — 기동 단계(셰이더 캐시 · 렌더러 초기화)가 이 사본을 읽는다.
        RenderDiagnostics::publish();
        // 크래시 보고 프로세스(`-crash-reporter=<폴더>`)는 헤드리스다 — 공용 · 기동 단계를 세우지 않고 App 이 묶음을 보내고 끝낸다.
        // 이 모드에서는 크래시 핸들러(죽으면 보고 프로세스를 또 띄운다) · 콘텐츠 루트를 세우지 않았다.
        if ( crashHandler.isCrashReporterProcess() )
        {
            _headlessState.enterHeadless( diagnostics.findMemoryProfiler() );
            return true;
        }
        // 파일 세션을 연다 — 끝난 프로세스가 남긴 임시를 시나리오 쓰기 게이트 · 첫 저장보다 먼저 거둔다. 앱 · 서버 · 도구 · Android 가 모두 여기를 지난다.
        (void)FileSession::get();
        // 호스트는 공용 서브시스템을 만들기 전에 정한다 — 오디오 장치 · 기동 표 대상 · 읽지 않는 에셋 종류가 이것을 본다. 빌드에 없는 호스트로는 서지 않는다.
        // 하나만 받는다(`kClient` · `kServer`) — 비트 여럿이나 `kTestHarness` 는 엔진이 띄우는 호스트가 아니다.
        if ( hostMask != EngineSubsystemHost::kClient && hostMask != EngineSubsystemHost::kServer )
        {
            SW_LOG_ERROR_ID( "Engine.NotAnEngineHost", "The engine starts as the client or the dedicated server host only (host mask %#)", static_cast<uint32>( hostMask ) );
            return false;
        }
        const bool bDedicatedServer   = hostMask == EngineSubsystemHost::kServer;
        const bool bServerCodeMissing = bDedicatedServer && build::kWithServerCode == false;
        const bool bClientCodeMissing = bDedicatedServer == false && build::kWithClientCode == false;
        if ( bServerCodeMissing || bClientCodeMissing )
        {
            SW_LOG_ERROR_ID( "Engine.BuildCannotHostRole", "The %# build cannot host the %# role", build::kTargetName, bDedicatedServer ? "dedicated server" : "client" );
            return false;
        }
        // 서버 패키지에 없는 에셋 종류(텍스처 · 셰이더 바이너리 · 오디오 — 쿠킹 표의 target_excluded_asset_types)는 서버가 읽지 않는다.
        // 서브시스템 칸 표가 서기 전이라 경로 상태의 주인(코어 범위의 콘텐츠 루트)에게 직접 건넨다.
        contentRoot.getAssetPaths().setHostTarget( bDedicatedServer ? BuildTarget::Server : BuildTarget::Client );
        // 에셋 조건의 쿠킹 축(`AssetTags`) — 쿠커와 런타임이 같은 자리에서 같은 값을 넣는다. 그래서 쿠킹본에 남은 쿠킹 축 조건도 런타임이 쿠커와 같은 답을 낸다.
        // 서브시스템 칸 표가 서기 전이라 태그의 주인(코어 범위의 콘텐츠 루트)에게 직접 건넨다.
        AssetTags& assetTags       = contentRoot.getAssetTags();
        const bool bPlatformTagged = assetTags.setAxisValue( AssetTags::kPlatformAxis, build::kPlatformID );
        const bool bTargetTagged   = assetTags.setAxisValue( AssetTags::kTargetAxis, bDedicatedServer ? AssetTags::kServerTarget : AssetTags::kClientTarget );
        if ( bPlatformTagged == false || bTargetTagged == false )
            return false; // 까닭은 `setAxisValue` 가 남겼다
        // 외부 프로파일러(공용 범위의 `ProfilerBackend`)의 스레드 이름 — 공용 범위가 서기 전에 둔다.
        ThreadUtil::setCurrentThreadName( "GameThread" );
        // 코어 범위만 쓰는 헤드리스 작업(Core 자식 역할)은 여기서 돌고 끝낸다 — 자식 프로세스 시간은 대부분 공용 · 기동 단계(에셋 색인 · 현지화)였다.
        CommandletRegistration::Context coreContext{ commandLine.getCommandLine(), _headlessState, hostMask };
        if ( CommandletRegistration::runRequestedOnCoreScope( coreContext, diagnostics.findMemoryProfiler() ) != CommandletSelection::NotRequested )
            return true;

        BLOCK( "공용 범위" )
        {
            // 초기화 · 종료할 것이 없고 수명만 있는 공용 서브시스템다 — 엔진 범위의 어느 것보다 먼저 서고 나중에 사라진다(누가 소멸자에서 부르든 살아 있다).
            _sharedScope.setParentScope( &_coreScope );
            // 무엇을 만드는지와 만드는 법은 서브시스템마다 제 .cpp 의 등록 줄이다(중앙 목록이 없다). 만드는 순서는 공장이 받는 타입(`get<T>`)이 정한다. 호스트가 직접 쓰는 것은 범위에서 타입으로 찾는다.
            engine::EngineSubsystemFactoryContext serviceBuild{ hostMask };
            engine::EngineScopeUtil::getRegistrationList().createSubsystems( engine::EngineSubsystemPhase::Shared, _sharedScope, serviceBuild );
            _borrowed._pEventDispatcher = _sharedScope.find<EventDispatcherSubsystem>();
            // 모듈 서브시스템의 자식 범위를 매다는 자리 — 기동 단계(모듈을 올리고 내리는 단계)보다 오래 살아야 해 공용 범위에 둔다. 프로세스 범위는 범위 사슬의
            // 뿌리다: 호스트가 범위를 넘겼으면 그것, 넘기지 않은 실행(테스트 하네스)은 코어 범위가 뿌리다.
            _sharedScope.emplaceSubsystem<ModuleRegistrationHostSubsystem>( pHostScope != nullptr ? *pHostScope : _coreScope, _startup, hostMask );
            SubsystemTimingReport::enableTiming( _sharedScope, "EngineShared" ); // 시동 요약의 서브시스템별 시간 · 종료 단계 줄
            if ( _sharedScope.initializeAll( hostMask ) == false )
            {
                SW_LOG_ERROR_ID( "Engine.EngineServicesFailed", "Engine services failed: %#", _sharedScope.getError().c_str() );
                return false;
            }
        }

        // 기동 단계는 서브시스템이다 — 서브시스템이 스스로 이름 · 의존 · 호스트를 선언한다. 추가 순서는 뜻이 없다(의존이 정한다). 해제는 그 역순이다.
        BLOCK( "기동 단계 구성" )
        {
            _startup.setParentScope( &_sharedScope );
            // 전용 서버 역할은 창 · RHI · 렌더러를 두지 않는다(그 구성은 렌더러를 짓지도 않는다) — 호스트 마스크(`hostMask`)와 겹치지 않는 등록은 목록이 공장을 부르지 않는다.
            engine::EngineSubsystemFactoryContext::StartupContext startupContext{ _headlessState, CommandletRegistration::isAnyRequested( commandLine.getCommandLine() ), commandLine.getCommandLine().isArgumentProvided( DevOnlyArguments::kScenario ) };
            engine::EngineSubsystemFactoryContext                 startupBuild{ hostMask };
            startupBuild._pStartupContext = &startupContext;
            engine::EngineScopeUtil::getRegistrationList().createSubsystems( engine::EngineSubsystemPhase::Startup, _startup, startupBuild );
            // 호스트가 건 확장(개발 도구 `DevTools` 의 셰이더 · 설정 리로드 · 디버그 HUD)이 같은 범위에 더한다 — 엔진은 무엇인지 모른다.
            if ( _startupExtension.isBound() )
                _startupExtension( _startup );
            // 엔진 루프가 프레임마다 쓰는 것은 범위에서 타입으로 한 번 찾아 둔다. 서지 않는 것(전용 서버의 렌더러 · 오디오 · UI 창구)은 nullptr 다.
            // 다시 읽기 알림은 엔진 루프가 받는다.
            _borrowed._pConfigSubsystem = &_startup.get<ConfigSubsystem>();
            _configReloadedSubscription = _borrowed._pConfigSubsystem->onConfigReloaded().add( SW_DELEGATE_METHOD( Delegate<void( const hashed_string& )>, &Engine::onConfigReloaded, this ) );
            _borrowed._pInputSubsystem  = _startup.find<InputSubsystem>();
            _borrowed._pEngineAudio     = _startup.find<IEngineAudio>();
            _borrowed._pSceneManager    = _startup.find<SceneSubsystem>();
            _borrowed._pFontSubsystem   = _startup.find<FontSubsystem>();
            _borrowed._pEngineUI        = _startup.find<IEngineUI>();
            _borrowed._pEngineRenderer  = _startup.find<IEngineRenderer>();
        }
        // 서브시스템 칸 표는 엔진 범위(부모 범위까지)에서 행마다 한 번 찾아 둔다. 필수 행이 비면 서지 않는다 — 넣지 않은 서브시스템이다.
        // 칸은 타입마다 프로세스에 하나다 — 이미 엔진이 묶였으면 서지 않는다(프로세스당 엔진 하나가 계약이다).
        const engine::EngineSubsystemLinkResult linkResult = engine::EngineScopeUtil::getRegistrationList().linkEngineSubsystems( _startup );
        if ( linkResult._type == engine::EngineSubsystemLinkType::AlreadyLinked )
        {
            SW_LOG_ERROR_ID( "Engine.SecondEngineInProcess", "Another Engine already bound the engine services in this process - one Engine per process is the contract" );
            return false;
        }
        if ( linkResult._type == engine::EngineSubsystemLinkType::MissingRequired )
        {
            SW_LOG_ERROR_ID( "Engine.RequiredEngineServiceNot", "Required engine service '%#' is not in any subsystem scope", linkResult._pTypeName );
            return false;
        }
        _borrowed._pQuitRequest              = &engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>();
        TelemetrySubsystem& telemetryService = _startup.get<TelemetrySubsystem>();

        // 초기화의 순서는 손으로 적지 않는다. 서브시스템마다 먼저 서야 하는 것을 적고, 여기서는 위상 순서로 부른다. 종료와 해제는 그 역순이다(`shutdown`).
        SubsystemTimingReport::enableTiming( _startup, "Engine" );
        const bool bStarted = _startup.initializeAll( hostMask );
        // 서지 않은 것(전용 서버 · 헤드리스 · 실패)은 nullptr 다. 실패의 이유는 App 이 종료 코드를 고를 때 읽는다.
        // Server 타깃 — 렌더러 창구가 없다. RHI 는 nullptr 로 남고, 아래 루프는 그것을 보고 건너뛴다.
        if ( _borrowed._pEngineRenderer != nullptr )
        {
            _borrowed._pEngineRenderer->onStartupFinished();
            _borrowed._pRHI = _borrowed._pEngineRenderer->findRHI();
            _rhiInitResult  = _borrowed._pEngineRenderer->getRHIInitResult();
        }
        if ( bStarted == false )
        {
            SW_LOG_ERROR_ID( "Engine.EngineStartupFailed", "Engine startup failed: %#", _startup.getError().c_str() );
            return false;
        }
        // 장면별 프레임 시간 · flush 는 프레임 훅으로 돈다(씬 틱 뒤 — `TelemetrySubsystem::onAfterSceneTick` 훅). 텔레메트리가 섰을 때만 붙인다.
        // 떼는 것은 `shutdown` 이 단계 종료 전에 구독을 모두 끊는 것으로 끝난다.
        if ( telemetryService.isInitialized() )
        {
            EngineFrameListener telemetryListener{};
            telemetryListener._onAfterSceneTick = SW_DELEGATE_METHOD( EngineFrameDelegate, &TelemetrySubsystem::onAfterSceneTick, &telemetryService );
            _telemetryFrameSubscription         = _listFrameListener.add( telemetryListener );
        }
        if ( bDedicatedServer )
        {
            // 실제 바이너리에서 단계가 빠졌는지 테스트(ServerBootTest)가 이 줄로 본다. 초기화 순서대로 적는다.
            const SubsystemCollection& subsystems = _startup;
            string                     skipped;
            for ( const uint32 index : subsystems.getInitializeOrder() )
            {
                const Subsystem& subsystem = subsystems.getSubsystem( index );
                if ( Subsystem::overlapsHostMask( subsystem.getSubsystemHost(), EngineSubsystemHost::kServer ) )
                    continue;
                if ( skipped.empty() == false )
                    skipped += " ";
                skipped += subsystem.getSubsystemName();
            }
            SW_LOG_INFO_ID( "Engine.DedicatedServerStartupSteps", "Dedicated server: startup steps not run - %#", skipped.c_str() );
        }
        // 헤드리스 작업(셰이더 · 씬 쿠킹, 텍스처 임포트)은 RHI 이후 단계를 건너뛰고 여기서 끝난다. 누수 기준선은 그 작업 직전에 잡았다.
        if ( _headlessState.isHeadless() )
            return true;

        // 클라이언트 호스트의 넷 세션 일(리슨 호스트의 로그 꼬리표, 서버 틱 번호로 남기는 상태 해시)은 세션이 프레임 훅으로 한다. 전용 서버는 자기 틱 루프가 같은 일을 한다(`ServerApp::run`).
        // 언리얼도 넷 드라이버 틱은 런처가 아니라 월드 틱이 돌린다(기억).
        if ( bDedicatedServer == false )
            _netFrameSubscription = _listFrameListener.add( engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().makeClientHostFrameListener() );

        MemoryProfiler::captureMemoryLeakBaseline( diagnostics.findMemoryProfiler() );

        return true;
    }

    void Engine::shutdown( SubsystemCollection& hostScope )
    {
        // 프레임 관찰자는 붙인 쪽이 서브시스템보다 먼저 내린다(로그 리스너 · 입력을 빌려 쓴다). 남은 것은 더 부르지 않는다.
        // 목록의 용량은 기동 뒤에 잡았으므로 누수 보고 전에 해제한다.
        _listFrameListener.clear(); // 남은 구독을 무효화하고 저장소를 놓는다
        if ( _borrowed._pEngineRenderer != nullptr )
            _borrowed._pEngineRenderer->onShutdownBegin(); // 창(MainWindow 단계가 파괴)과 RHI 보다 먼저 놓는다
        // 초기화한 단계만 역순으로 내린다: UI → 텔레메트리 → 씬의 디바이스 → 렌더 스레드 → 렌더러 → RHI → 씬 → 입력 · 오디오 → 모듈 라이브러리 → 태스크 → 셰이더 캐시.
        // 범위째 내린다 — 모듈 서브시스템의 자식 범위(배포는 정적 링크한 모듈이 여기 남아 있다)가 기동 단계보다 먼저 내려간다.
        _startup.shutdownAll();
        // 단계가 소유한 객체를 초기화 순서의 역순으로 소멸시킨다: UI → 텔레메트리 → 렌더러 쪽 → RHI →
        // 글꼴 → 씬 → 입력 · 오디오 → 태스크 → 셰이더 캐시 → 엔진 데이터 → 리소스 → 설정 → 리플렉션 → 압축. 기동이 어디서 멈췄든 모든 단계를 해제한다.
        _configReloadedSubscription.reset();
        // 찾아 둔 것은 여기서 통째로 놓는다. 아래 소멸이 도는 동안 엔진에 되묻는 쪽은 사라지는 객체 대신 nullptr 를 받는다(종료 코드는 내리기 전에 읽는다).
        _borrowed = Borrowed{};
        _startup.destroyAll();
        // 공용 범위 → (표 끊기) → 코어 범위. 테스트 하네스와 같은 끝 정리다.
        _sharedScope.destroyAll();
        engine::EngineScopeUtil::getRegistrationList().unlinkEngineSubsystems( _startup );
        // 호스트 범위는 엔진 범위가 사라진 뒤(모듈 라이브러리 창구는 위 기동 단계 종료가 마지막으로 썼다), 종료 누수 창을 닫는 코어보다 먼저 비운다.
        hostScope.destroyAll();
        // 남은 렌더 리소스는 누수다(레지스트리 저장소는 마지막 리소스가 사라질 때 스스로 돌아간다 — 남았으면 돌아가지 않은 채로 보고에 보인다).
        // 코어 범위를 닫기 전, 렌더 리소스를 가질 수 있는 범위가 모두 사라진 자리에서 센다 — 코어 층은 그래픽을 모른다.
        const uint32 registeredCount = RHIRenderResource::getRegisteredCount();
        if ( registeredCount != 0 )
            SW_LOG_WARNING_ID( "Engine.RHIRenderResourcesStill", "%# RHI render resources are still registered at shutdown - a mesh, texture or material leaked", registeredCount );
        _coreScope.destroyAll();

        MemoryProfiler::reportMemoryLeaks( "Engine::shutdown" );
    }

    // NOLINTNEXTLINE(readability-make-member-function-const): 설정 알림 처리기이고 빌린 장치의 수직 동기화를 바꾼다
    void Engine::onConfigReloaded( const hashed_string& configTypeName )
    {
        // 엔진 설정 · 게임 프리셋은 Config 가 든 자리(서브시스템 칸 표가 가리키는 칸)에서 제자리로 바뀌었다 - 읽는 쪽이 다음에 읽을 때 보므로 옮겨 적을 사본이 없다.
        // 이 알림에서 따로 할 일은 엔진 설정이 바꾼 값을 이미 만들어 둔 장치에 다시 알리는 것뿐이다.
        if ( configTypeName != EngineConfig::StaticType()->_fullyQualifiedName )
            return;
        // 수직 동기화: 사용자 설정이 적은 값이 설정 파일보다 이긴다(기동의 `RHISubsystem` 과 같은 차례). 서 있는 장치에 곧바로 적용하므로 렌더 스레드를 먼저 비운다.
        if ( _borrowed._pRHI == nullptr || engine::EngineScopeUtil::getSubsystem<UserSettingsSubsystem>().getDisplayRequest()._bHasVSync )
            return;
        const bool bVSync        = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._window._bVSync;
        const bool bVSyncChanged = _borrowed._pRHI->hasDevice() && _borrowed._pRHI->getDevice().isVSyncEnabled() != bVSync;
        if ( bVSyncChanged && _borrowed._pEngineRenderer != nullptr )
            _borrowed._pEngineRenderer->waitRenderThreadIdle( RHIWaitIdleReason::Tool );
        _borrowed._pRHI->setVSync( bVSync );
    }

    EngineFrameContext Engine::makeFrameContext() const
    {
        EngineFrameContext context;
        context._pInput            = _borrowed._pInputSubsystem;
        context._deltaTime         = _timing._deltaTime;
        context._unscaledDeltaTime = _timing._unscaledDeltaTime;
        const Scene* pActiveScene  = _borrowed._pSceneManager != nullptr ? _borrowed._pSceneManager->getActiveScene() : nullptr;
        if ( pActiveScene != nullptr )
            context._activeSceneID = pActiveScene->getSourcePath().empty() ? pActiveScene->getName() : pActiveScene->getSourcePath();
        return context;
    }

    void Engine::onWindowClosed()
    {
        if ( _listFrameListener.isBound() == false )
            return;
        // 처음으로 코드를 낸 관찰자에서 멈춘다. 관찰자의 결과가 앞선 종료 요청(프로파일 세션)의 코드보다 이긴다.
        const EngineFrameExit observerExitCode = _listFrameListener.notifyWindowClosed( makeFrameContext() );
        if ( observerExitCode.has_value() == false || _borrowed._pQuitRequest == nullptr )
            return;
        _borrowed._pQuitRequest->replaceRequest( *observerExitCode );
    }

    void Engine::beginFrame( GameSeconds deltaTime, RealSeconds unscaledDeltaTime )
    {
        _timing._deltaTime         = deltaTime;
        _timing._unscaledDeltaTime = unscaledDeltaTime;
        _timing._steppedDeltaTime  = GameSeconds{};
        // 실제 경과는 호스트가 따로 적는 단계가 아니라 프레임 시작의 인자다 — 적지 않은 호스트가 생길 수 없다.
        engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().setUnscaledDeltaTime( unscaledDeltaTime );
        Frame frame{ *this, _borrowed, _timing };
        frame.runBegin();
    }

    GameStepFlow Engine::advanceGameStep( GameSeconds deltaTime )
    {
        if ( _headlessState.isHeadless() )
            return GameStepFlow::Continue;
        Frame frame{ *this, _borrowed, _timing };
        frame._deltaTime = deltaTime;
        return frame.runGameStep();
    }

    void Engine::update( GameSeconds deltaTime, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, SceneTick sceneTick )
    {
        // 주 출력 — 게임 뷰가 있으면 그것(게임 카메라 · 화면 UI · 화면 사각형 뷰), 씬 뷰만 있으면 씬 뷰, 둘 다 없으면 백버퍼다.
        const ViewportTarget& mainOutput = views.getMainOutput();
        // 게임이 그려지는 픽셀 크기 — 주 출력이 있으면 그 크기(에디터 게임 뷰의 이미지), 없으면 백버퍼(게임 창)다. 창 크기가 아니다:
        // 에디터의 게임 뷰는 창의 일부라 창 크기로 종횡비를 세면 카메라가 늘어난다. 카메라(종횡비 · 픽셀 퍼펙트)와 런타임 UI 가 이 값 하나를 쓴다.
        const GenericWindow* const pMainWindow = MainWindowSubsystem::findMainWindow();
        const bool                 bHasDevice  = _borrowed._pRHI != nullptr && _borrowed._pRHI->hasDevice();
        const bool                 bHasOutput  = mainOutput._width > 0 && mainOutput._height > 0;
        const uint32               vpWidth     = bHasOutput ? mainOutput._width : ( bHasDevice ? _borrowed._pRHI->getDevice().getBackBufferExtent()._width : ( pMainWindow != nullptr ? pMainWindow->getWidth() : 0 ) );
        const uint32               vpHeight    = bHasOutput ? mainOutput._height : ( bHasDevice ? _borrowed._pRHI->getDevice().getBackBufferExtent()._height : ( pMainWindow != nullptr ? pMainWindow->getHeight() : 0 ) );
        _timing._deltaTime                     = _timing._steppedDeltaTime + deltaTime;
        // 게임 시간이 선 동안(정지 메뉴 · 포토 모드, `GameTimeScaleSubsystem`, 함께 쓰는 시간은 서지 않는다) 게임 소리와 자막도 선다. 에디터가 씬을 틱하지 않는 동안은 일시정지가 아니다. 패널의 소리 미리듣기가 난다.
        _timing._bGamePaused = sceneTick != SceneTick::Pause && engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().get() <= 0.0f;

        if ( _headlessState.isHeadless() )
            return;

        FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
        profiler.beginFrame();

        // 게임 스레드 전체를 한 구간으로 잡는다. 보고서가 RT 구간만 보여 주면 "프레임의 몇 % 를 측정했나" 에
        // 답할 수 없다. 그 답이 없으면 다음 최적화 대상을 고르는 근거도 없다.
        SW_PROFILE_SCOPE( ProfileKey::kGameFrame.c_str() );

        _timing._sceneDeltaTime = sceneTick == SceneTick::Pause ? GameSeconds{} : _timing._deltaTime; // 모든 걸음의 합 — 디버그 도형의 지속 시간
        Frame frame{ *this, _borrowed, _timing };
        frame._pViews                   = &views;
        frame._pSceneViewCameraProvider = &sceneViewCameraProvider;
        frame._deltaTime                = deltaTime;
        frame._viewWidth                = vpWidth;
        frame._viewHeight               = vpHeight;
        frame._sceneTick                = sceneTick;
        frame.runUpdate();
    }

    void Engine::endFrame()
    {
        Frame frame{ *this, _borrowed, _timing };
        frame.runEnd();
    }

    void Engine::Frame::runBegin()
    {
        static constexpr Step kArrStep[] = {
            Step::of<MemoryTag::EngineMisc>( &Frame::notifyFrameBegin ),
            Step::of<InputSubsystem::kSubsystemMemoryTag>( &Frame::beginInput ),
            Step::of<MemoryTag::UI>( &Frame::processUIInput ), // UI 는 게임 틱보다 먼저 입력을 받는다 — UI 가 먹은 행동 · 마우스 버튼은 이번 프레임 폰의 의도에 들지 않는다(플레이어 조종자가 본다)
        };
        (void)Step::run( *this, kArrStep );
    }

    GameStepFlow Engine::Frame::runGameStep()
    {
        static constexpr Step kArrStep[] = {
            Step::of<AssetManager::kSubsystemMemoryTag>( &Frame::finishDeterministicAssetJobs ),
            Step::of<AssetStreamingQueueSubsystem::kSubsystemMemoryTag>( &Frame::updateAssetStreaming ),
            Step::of<SceneSubsystem::kSubsystemMemoryTag>( &Frame::updateSceneTransitions ),
            Step::of<EventDispatcherSubsystem::kSubsystemMemoryTag>( &Frame::processEvents ),
            Step::of<SceneSubsystem::kSubsystemMemoryTag>( &Frame::tickGameStepScene ),
            Step::of<MemoryTag::EngineMisc>( &Frame::finishGameStep ),
        };
        return Step::run( *this, kArrStep );
    }

    void Engine::Frame::runUpdate()
    {
        // 프레임 순서가 곧 의미다: 공용 서브시스템 → 씬 틱 → 관찰자 → 런타임 UI → 렌더 패킷.
        static constexpr Step kArrStep[] = {
            Step::of<FontSubsystem::kSubsystemMemoryTag>( &Frame::beginGlyphFrame ),
            Step::of<AssetManager::kSubsystemMemoryTag>( &Frame::finishDeterministicAssetJobs ),
            Step::of<AssetManager::kSubsystemMemoryTag>( &Frame::reloadDependentAssets ),
            Step::of<AssetManager::kSubsystemMemoryTag>( &Frame::collectUnusedAssets ),
            Step::of<AssetStreamingQueueSubsystem::kSubsystemMemoryTag>( &Frame::updateAssetStreaming ),
            Step::of<SceneSubsystem::kSubsystemMemoryTag>( &Frame::updateSceneTransitions ),
            Step::of<EventDispatcherSubsystem::kSubsystemMemoryTag>( &Frame::processEvents ),
            Step::of<MemoryTag::Audio>( &Frame::updateAudio ),
            Step::of<SceneSubsystem::kSubsystemMemoryTag>( &Frame::updateScenes ),
            Step::of<MemoryTag::EngineMisc>( &Frame::notifyAfterSceneTick ),
            Step::of<MemoryTag::UI>( &Frame::updateRuntimeUI ),
            Step::of<MemoryTag::RenderCPU>( &Frame::submitRenderFrame ),
            Step::of<MemoryTag::UI>( &Frame::completeRuntimeUI ),
            Step::of<MemoryTag::Audio>( &Frame::completeAudio ),
        };
        (void)Step::run( *this, kArrStep );
    }

    void Engine::Frame::runEnd()
    {
        static constexpr Step kArrStep[] = {
            Step::of<FrameProfilerSubsystem::kSubsystemMemoryTag>( &Frame::endProfiler ),
            Step::of<MemoryBudgetSubsystem::kSubsystemMemoryTag>( &Frame::updateMemoryBudget ),
            Step::of<MemoryTag::EngineMisc>( &Frame::notifyFrameEnd ),
            Step::of<InputSubsystem::kSubsystemMemoryTag>( &Frame::endInput ),
            Step::of<MemoryTag::RenderCPU>( &Frame::endDebugDraw ),
        };
        (void)Step::run( *this, kArrStep );
    }

    // NOLINTBEGIN(readability-make-member-function-const): 단계 함수는 빌린 서비스 · 장치의 상태를 바꾸고, 단계 표(`FrameStep::Function`)는 const 가 아닌 멤버 포인터를 받는다
    void Engine::Frame::notifyFrameBegin()
    {
        SW_PROFILE_SCOPE( "GT.Observers.frameBegin" );
        // 관찰자의 프레임 앞 단계(시나리오의 시작 조건 · 가상 입력 붙이기 · 행동 층 단계)는 이 프레임의 입력 재생 전이다.
        if ( _engine._listFrameListener.isBound() )
            _engine._listFrameListener.notifyFrameBegin( _engine.makeFrameContext() );
    }

    void Engine::Frame::beginInput()
    {
        SW_PROFILE_SCOPE( "GT.Input.beginFrame" );
        if ( _borrowed._pInputSubsystem != nullptr )
            _borrowed._pInputSubsystem->beginFrame( _timing._unscaledDeltaTime ); // 장치는 게임 시간과 무관하다 — 배율을 곱하면 정지 동안 진동이 꺼지지 않고 가상 커서가 서며, 슬로 모션에서 길게 누르기 · 누른 순간이 늘어난다
    }

    void Engine::Frame::processUIInput()
    {
        SW_PROFILE_SCOPE( "GT.UI.input" );
        if ( _borrowed._pEngineUI != nullptr )
            _borrowed._pEngineUI->processFrameInput( engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime() ); // 정지 메뉴의 탐색 반복은 실제 시간
    }

    void Engine::Frame::finishDeterministicAssetJobs()
    {
        // 결정적 실행: 에셋 도착을 게임 걸음에 묶는다. 렌더 스레드가 받은 프레임을 다 끝낸 뒤(그 프레임의 업로드가 이 대기 중 도착한 로드를 집지 않게)
        // 걸린 에셋 일을 모두 끝낸다 — 그러면 지난 걸음에 요청한 에셋은 늘 이번 걸음의 씬과 렌더가 쓴다.
        if ( isGameStepDue() == false || DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() == false )
            return;
        SW_PROFILE_SCOPE( "GT.Asset.finishPending" );
        if ( _borrowed._pEngineRenderer != nullptr )
            _borrowed._pEngineRenderer->flushSubmittedPackets();
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().finishPendingAssetJobs();
    }

    void Engine::Frame::updateAssetStreaming()
    {
        if ( isGameStepDue() == false )
            return;
        // 결정적 실행이면 `FrameCountLimit` 이 상한을 풀어 끝난 스트리밍 완료를 이번 걸음에 모두 부른다.
        SW_PROFILE_SCOPE( "GT.Asset.streamingQueue" );
        engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>().update( FrameCountLimit::fromCount( AssetStreamingQueueSubsystem::kMaxCompletionsPerFrame ) );
    }

    void Engine::Frame::updateSceneTransitions()
    {
        if ( isGameStepDue() == false || _borrowed._pSceneManager == nullptr )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.transitions" );
        _borrowed._pSceneManager->updateTransitions();
    }

    void Engine::Frame::processEvents()
    {
        if ( isGameStepDue() == false || _borrowed._pEventDispatcher == nullptr )
            return;
        if ( _borrowed._pSceneManager != nullptr && _borrowed._pSceneManager->isStartingActiveScene() )
            return; // 큐는 남는다 — 씬의 컴포넌트가 모두 시작한 프레임에 나른다
        SW_PROFILE_SCOPE( "GT.Event.process" );
        const ScopedGameplayFrame gameplayFrame{ isGameplayRunning() };
        _borrowed._pEventDispatcher->processEvents();
    }

    void Engine::Frame::tickActiveScene()
    {
        if ( _borrowed._pSceneManager == nullptr )
            return;
        const ScopedGameplayFrame gameplayFrame{ isGameplayRunning() };
        _borrowed._pSceneManager->update( _deltaTime );
    }

    bool Engine::Frame::isGameplayRunning() const
    {
        return _borrowed._pSceneManager != nullptr && _borrowed._pSceneManager->isGameplayRunning();
    }

    void Engine::Frame::tickGameStepScene()
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick" );
        tickActiveScene();
    }

    GameStepFlow Engine::Frame::finishGameStep()
    {
        _timing._steppedDeltaTime += _deltaTime;
        GameTimeScaleSubsystem& timeScale = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>();
        _timing._steppedFrameEvents.consume( _borrowed._pInputSubsystem, timeScale );
        // 걸음 처리기가 프레임을 닫으면 이 걸음이 이 프레임의 마지막이다 — 다음 걸음으로 잇지 않는다(1 배속에서 프레임이 여기서 끝난 것과 같다).
        if ( timeScale.notifyStepEnded() == GameStepFlow::EndFrame )
            return GameStepFlow::EndFrame;
        Scene* const pScene = _borrowed._pSceneManager != nullptr ? _borrowed._pSceneManager->getActiveScene() : nullptr;
        if ( pScene != nullptr && pScene->getObjectManager() != nullptr )
        {
            if ( _borrowed._pEngineRenderer != nullptr )
                _borrowed._pEngineRenderer->onGameStepEnded( *pScene );
            pScene->getObjectManager()->continueFrame(); // 다음 걸음은 같은 호스트 프레임이다(카메라 컷)
        }
        return GameStepFlow::Continue;
    }

    void Engine::Frame::beginGlyphFrame()
    {
        // 글리프 캐시의 프레임 시계 — 래스터화 예산이 프레임마다 되살아나는 유일한 길이다(프로파일러 프레임 수는 꺼지면 늘 0 이다).
        if ( _borrowed._pFontSubsystem != nullptr && _borrowed._pFontSubsystem->isInitialized() )
            _borrowed._pFontSubsystem->getGlyphCache().beginFrame();
    }

    void Engine::Frame::reloadDependentAssets()
    {
        // 품질 · 언어 · 데이터 레이어 태그나 덮어쓰기 층이 바뀌었으면 그 값에 기댄 에셋을 쥔 캐시가 다시 읽는다(틱 밖 — 쥔 쪽은 다음 틱에 새 값을 본다).
        SW_PROFILE_SCOPE( "GT.Asset.reloadDependents" );
        AssetManager::CacheRegistry& cacheRegistry = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry();
        (void)cacheRegistry.reloadComposedDependents();    // 다시 읽은 수는 쓰지 않는다
        (void)cacheRegistry.collectRetiredAssetVersions(); // 다시 읽기 정리가 남긴 옛 판을 프레임 경계에서 놓는다
    }

    void Engine::Frame::collectUnusedAssets()
    {
        SW_PROFILE_SCOPE( "GT.Asset.collectUnused" );
        (void)engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().collectUnusedAssets( AssetCacheBase::kUnusedGraceFrames ); // 놓인 지 유예 프레임이 지난 에셋을 거둔다
    }

    void Engine::Frame::updateAudio()
    {
        if ( _borrowed._pEngineAudio == nullptr )
            return;
        SW_PROFILE_SCOPE( "GT.Audio.update" );
        const ScopedGameplayFrame gameplayFrame{ isGameplayRunning() };
        _borrowed._pEngineAudio->setGamePaused( _timing._bGamePaused );
        _borrowed._pEngineAudio->update( _timing._unscaledDeltaTime ); // 장치는 게임이 멈춰도 돈다 — 장치 없는 렌더도 같아야 정지 · 에디터에서 오디오 상태가 움직인다
    }

    void Engine::Frame::completeAudio()
    {
        // 장치 없는 렌더는 워커 하나에서 직렬로 돈다(블록이 앞 블록의 상태를 잇는다). 씬 틱 바로 뒤에서 합류하면 틱이 짧은 장면마다 게임 스레드가 노는 워커들과 함께 기다렸다.
        // 관찰자 · UI 는 게시된 재생 상태를 읽는다(잠금 안의 사본) — 장치가 있을 때와 같다. 결정적 실행은 `updateAudio` 안에서 렌더해 이 자리와 무관하다.
        if ( _borrowed._pEngineAudio == nullptr )
            return;
        SW_PROFILE_SCOPE( "GT.Audio.complete" );
        _borrowed._pEngineAudio->completeFrame();
    }

    void Engine::Frame::updateScenes()
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick" );
        SceneSubsystem* const pSceneManager = _borrowed._pSceneManager;
        // 게임 카메라가 그리는 뷰포트 크기를 틱 전에 적는다 — 픽셀 퍼펙트 카메라가 배율을 고른다(`CameraRegistry::getViewportWidth`).
        Scene* const pTickScene = pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
        if ( pTickScene != nullptr && pTickScene->getObjectManager() != nullptr )
        {
            GameObjectManager& objects = *pTickScene->getObjectManager();
            objects.getCameraRegistry().setViewportSize( _viewWidth, _viewHeight );
            // 그리는 프레임은 틱 뒤에 패킷 · UI 가 남아 마지막 물리 스텝을 그 사이 워커가 돈다. 그리지 않는 서버는 겹칠 일이 없다.
            objects.getSubsystem<ScenePhysicsSubsystem>().setAsyncStepEnabled( _borrowed._pEngineRenderer != nullptr );
        }
        // 입력의 게임 화면도 같은 값이다(포인터 비율 · 가상 커서 영역). 창 안 위치는 주 출력이 그린 이미지의 위치다(ViewportTarget::_windowX · _windowY, 백버퍼면 0).
        if ( _borrowed._pInputSubsystem != nullptr )
        {
            const ViewportTarget& mainOutput = _pViews->getMainOutput();
            _borrowed._pInputSubsystem->setGameViewRect( InputViewRect{
                int2{             mainOutput._windowX,               mainOutput._windowY},
                int2{static_cast<int32>( _viewWidth ), static_cast<int32>( _viewHeight )}
            } );
        }
        if ( _sceneTick == SceneTick::Run )
            tickActiveScene();
        if ( pSceneManager == nullptr )
            return;
        // 미리보기 씬은 활성 씬의 정지 · 재생과 무관하게 자기 정책으로 돈다(에디터가 멈춘 중에도 애니메이션 창은 돈다).
        // 틱 여부는 호스트가 이번 프레임에 요청했는지(유효한 타깃)다. 예산이 그리기를 미룬 씬(`RenderPacketBuilder::populateScenePreviews`)도 틱한다 — 시간이 그린 프레임에만 가면 창이 늘수록 느려진다.
        SceneKey     arrDrawnSceneKey[kMaxPreviewSceneView]{};
        uint32       drawnSceneCount = 0;
        const uint32 requestCount    = MathUtil::min( _pViews->_previewViewCount, kMaxPreviewSceneView );
        for ( uint32 requestIndex = 0; requestIndex < requestCount; ++requestIndex )
        {
            const PreviewSceneView& request = _pViews->_arrPreviewView[requestIndex];
            if ( request._target.isValid() )
                arrDrawnSceneKey[drawnSceneCount++] = request._sceneKey;
        }
        // 시간은 실제 경과다 — 게임 시간 배율 · 정지(멈춘 편집기에서는 게임의 로딩 화면이 정지를 쥐어 0)를 곱하면 미리보기가 멈췄다(VFX 미리보기의 입자 0).
        // 미리보기마다의 배속은 그 씬의 세계 시계(`SceneTimeClocks`)가 곱한다.
        pSceneManager->updatePreviewScenes( _timing._unscaledDeltaTime, vector_reference<const SceneKey>( arrDrawnSceneKey, drawnSceneCount ) );
    }

    void Engine::Frame::notifyAfterSceneTick()
    {
        // 게임 걸음이 끝났다 — 관찰자 · UI 는 이번 프레임의 눌림 · 뗌과 실제 경과를 본다.
        _timing._steppedFrameEvents.restore( _borrowed._pInputSubsystem, engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>(), _timing._unscaledDeltaTime );
        // 관찰자 훅 `onAfterSceneTick` — 이 프레임의 게임 상태가 정해진 뒤(씬 틱 뒤), 런타임 UI · 렌더 패킷 앞이라는 순서가 뜻이 있다(텔레메트리의 장면별 프레임 시간,
        // 디버그 HUD 범주의 그리기 — 이번 프레임에 넣은 선이 endFrame 에서 확정된다).
        if ( _engine._listFrameListener.isBound() )
            _engine._listFrameListener.notifyAfterSceneTick( _engine.makeFrameContext() );
    }

    void Engine::Frame::updateRuntimeUI()
    {
        if ( _borrowed._pEngineUI == nullptr )
            return; // UI 를 짓지 않는 구성(전용 서버)
        // UI 단위 크기 · 배율 · 안전 영역은 해상도 규칙과 사용자 배율(gv_uiScale)로 정한다.
        const ViewportTarget&      mainOutput  = _pViews->getMainOutput();
        const GenericWindow* const pMainWindow = MainWindowSubsystem::findMainWindow();
        EngineUIFrame              frame{};
        frame._width         = _viewWidth;
        frame._height        = _viewHeight;
        frame._pointerOrigin = int2{ mainOutput._windowX, mainOutput._windowY };
        frame._contentScale  = pMainWindow != nullptr ? pMainWindow->getContentScale() : 1.0f;
        // 플랫폼 안전 여백(노치 · 시스템 바)은 창 전체에 그릴 때만 맞다 — 에디터 게임 뷰(창 안의 이미지)는 창의 여백과 무관하다.
        const bool bWholeWindow  = pMainWindow != nullptr && pMainWindow->getWidth() == _viewWidth && pMainWindow->getHeight() == _viewHeight;
        frame._safeInsets        = bWholeWindow ? pMainWindow->getSafeAreaInsets() : float4{};
        frame._unscaledDeltaTime = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime();
        frame._bGamePaused       = _timing._bGamePaused;
        const ScopedGameplayFrame gameplayFrame{ isGameplayRunning() };
        _borrowed._pEngineUI->updateFrame( frame );
    }

    void Engine::Frame::submitRenderFrame()
    {
        if ( _borrowed._pEngineRenderer == nullptr )
            return;
        // 그리지 않고 진행하는 고정 걸음(`FrameSkipSubsystem` — 시나리오 `<AdvanceSimulation>`)이면 패킷은 짓되 그리지 않는다. 고정 프레임 시간이 없으면 서비스가 거절한다.
        FrameSkipSubsystem* const pSimulationOnly = engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>();
        const FrameDrawMode       drawMode        = pSimulationOnly != nullptr ? pSimulationOnly->beginFrame( DeterministicRunUtil::getRunPolicy().getFixedFrameDelta() ) : FrameDrawMode::Draw;
        const ScopedGameplayFrame gameplayFrame{ isGameplayRunning() };
        // 렌더 쪽 시계(추가 뷰 갱신 주기)는 실제 경과로 돈다. 게임 시간이면 정지 · 사진 앞 렌더 정착 동안 버린 추가 뷰를 다시 그리지 못한다.
        _borrowed._pEngineRenderer->submitFrame( engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime(), *_pViews, *_pSceneViewCameraProvider, drawMode );
    }

    void Engine::Frame::completeRuntimeUI()
    {
        // 패킷 빌더가 캔버스 앞에서 이미 합류한다. 렌더러가 없거나 패킷을 내지 않은 프레임도 UI 그리기를 프레임 밖으로 넘기지 않는다.
        if ( _borrowed._pEngineUI != nullptr )
            _borrowed._pEngineUI->completeFrame();
    }

    void Engine::Frame::endProfiler()
    {
        SW_PROFILE_SCOPE( "GT.Profiler.endFrame" ); // 계측 자신의 비용. 창을 접는 동안 재므로 다음 프레임의 값으로 든다
        FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
        // 결정적 실행은 계측 창을 렌더 프레임 경계에서 닫는다 — 이 프레임의 패킷을 렌더 스레드가 다 그린 뒤에 접는다. 그러지 않으면 창이 렌더 프레임 가운데를 잘라
        // 한 렌더 프레임의 두 값이 다른 창에 들고(`RT.Bindless.stormRegistered` 500 인 창의 `liveTextures` 0), 렌더 프레임이 없거나 둘인 창이 생긴다.
        // 창을 읽어 판정하는 실행(시나리오의 `Profile.*` 감시 값)의 결과가 두 스레드의 박자를 따르면 안 된다. 겹쳐 도는 실행(게임 · 부하 측정 창)은 정책이 꺼져 있어 그대로다.
        // 이 정책은 다음 프레임 앞에서 어차피 렌더를 기다리므로(`finishDeterministicAssetJobs`) 기다리는 자리만 앞당긴다. 언리얼은 통계 프레임 넘김을 렌더 명령으로 보내
        // 렌더 스레드가 제 프레임 경계에서 닫는다(기억에 의존한 비교).
        const bool bCloseOnRenderFrame = profiler.isEnabled() && _borrowed._pEngineRenderer != nullptr && DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
        if ( bCloseOnRenderFrame )
            _borrowed._pEngineRenderer->flushSubmittedPackets();
        // 작업 시스템 대기 계기 — 이 프레임의 합류 대기 · 잠들기 몫(측정 먼저: 묶음 제출 · 우선순위 레인을 정하기 전의 근거). 카운터 창을 닫기 전에 더한다.
        const TaskSubsystem::WaitStats taskWait = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().takeWaitStats();
        SW_PROFILE_COUNT( "Task.Join.waits", taskWait._joinWaitCount );
        SW_PROFILE_COUNT( "Task.Join.waitMicros", taskWait._joinWaitNanos / static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond ) );
        SW_PROFILE_COUNT( "Task.Join.parks", taskWait._joinParkCount );
        SW_PROFILE_COUNT( "Task.Idle.parks", taskWait._idleParkCount );
        profiler.addParallelForCounts( taskWait._listParallelForSite );
        profiler.endFrame();
        // 외부 프로파일러(Tracy)의 주 프레임 경계 — 게임 스레드 프레임이다.
        IProfilerBackend* pProfilerBackend = ProfilerBackend::getActiveBackend();
        if ( pProfilerBackend != nullptr )
            pProfilerBackend->markFrame( nullptr );
    }

    void Engine::Frame::updateMemoryBudget()
    {
        SW_PROFILE_SCOPE( "GT.MemoryBudget.endFrame" );
        if ( _borrowed._pMemoryBudget != nullptr )
            _borrowed._pMemoryBudget->onFrameEnd();
    }

    void Engine::Frame::notifyFrameEnd()
    {
        // 관찰자의 프레임 뒤 단계(시나리오의 단언 · 환경 단계)는 씬 틱 · 렌더 제출 뒤, 입력 프레임을 닫기 전이다(그 프레임의 눌림 엣지가 아직 보인다).
        // 모든 관찰자를 부른다(멈추지 않는다). 여럿이 코드를 내면 처음 것의 코드다(`QuitRequestSubsystem::request` 는 처음 요청만 받는다).
        if ( _engine._listFrameListener.isBound() == false )
            return;
        SW_PROFILE_SCOPE( "GT.Observers.frameEnd" );
        const EngineFrameExit observerExitCode = _engine._listFrameListener.notifyFrameEnd( _engine.makeFrameContext() );
        if ( observerExitCode.has_value() )
            _borrowed._pQuitRequest->request( *observerExitCode );
    }

    void Engine::Frame::endInput()
    {
        if ( _borrowed._pInputSubsystem != nullptr )
            _borrowed._pInputSubsystem->endFrame();
    }

    void Engine::Frame::endDebugDraw()
    {
        SW_PROFILE_SCOPE( "GT.DebugDraw.endFrame" );
        // 이번 프레임에 넣은 디버그 도형을 보이는 목록으로 확정하고, 씬이 흘린 시간만큼 지속 시간을 줄인다(일시정지면 그대로 남는다).
        // 큐 · 기록은 개발 도구가 건다 — 배포 구성은 칸이 비어 아무것도 하지 않는다.
        if ( IDebugDrawQueue* const pDebugDraw = engine::EngineScopeUtil::findSubsystem<IDebugDrawQueue>() )
            pDebugDraw->endFrame( _timing._sceneDeltaTime );
        if ( IVisualLogger* const pVisualLogger = engine::EngineScopeUtil::findSubsystem<IVisualLogger>() )
            pVisualLogger->endFrame();
    }
    // NOLINTEND(readability-make-member-function-const)
    RenderThread* Engine::getRenderThread() const
    {
        return _borrowed._pEngineRenderer != nullptr ? _borrowed._pEngineRenderer->findRenderThread() : nullptr;
    }

    // 개발 도구가 구현을 거는 엔진 창구 칸 — 정의는 엔진에 있어 개발 도구를 짓지 않는 구성(배포)에서도 읽는 쪽이 링크되고 칸은 빈다.
    SW_ENGINE_SUBSYSTEM_SLOT( IDebugDrawQueue );
    SW_ENGINE_SUBSYSTEM_SLOT( IVisualLogger );

    SteppedFrameEvents::SteppedFrameEvents()
        : _bConsumed{ SW_FALSE }
    {
    }

    void SteppedFrameEvents::consume( InputSubsystem* pInput, GameTimeScaleSubsystem& timeScale )
    {
        if ( _bConsumed != SW_FALSE )
            return;
        _bConsumed = SW_TRUE;
        timeScale.setUnscaledDeltaTime( RealSeconds{} );
        if ( pInput != nullptr )
            pInput->hideFrameEdges();
    }

    void SteppedFrameEvents::restore( InputSubsystem* pInput, GameTimeScaleSubsystem& timeScale, RealSeconds unscaledDelta )
    {
        if ( _bConsumed == SW_FALSE )
            return;
        _bConsumed = SW_FALSE;
        timeScale.setUnscaledDeltaTime( unscaledDelta );
        if ( pInput != nullptr )
            pInput->restoreFrameEdges();
    }
} // namespace sw
