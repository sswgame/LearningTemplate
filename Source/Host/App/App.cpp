/**
 * @file App.cpp
 * @brief 런타임 클라이언트 앱(얇은 런처)과 그 진입(`AppEntry::run`)입니다. 루프 클래스는 이 TU 안에만 있다 — 밖에 보이는 것은 `AppEntry` 하나다(언리얼 `LaunchEngineLoop` 의 `FEngineLoop` 자리).
 *
 * 소유권: App 은 최상위 창 콜백과 부팅 열(`HostLaunch` — Engine · 게임 호스트 루프 · 호스트 서비스)만 들고, 나머지 엔진 핵심 로직은 모두 Engine 에 맡깁니다.
 *
 * @details App 이 직접 아는 것은 네 가지로 제한합니다. 부팅 순서, 창, 프레임 순서, 그리고 호스트 ↔ 모듈 콜백 연결입니다.
 *          시간 정책은 FrameTimestep, 장치 교체 · 다시 만들기와 모듈 수명은 게임 호스트 루프(`GameHostLoop` — 교체 요청은 개발 도구의 RHIBackendSwitchSubsystem)가 맡습니다.
 *          개발 전용 몫(에디터 호스트 모듈 · 자동화 실행기 · 핫 리로드 · 개발 콘솔 · 셸 액션 · 에디터 모듈 헤드리스 작업 · 초상화 굽기 · 기동 측정)은 개발 계층(`IDevToolsModule` — Server 와 같이 쓴다)이
 *          DevTools 에 든다 — 배포 App 은 그 코드를 컴파일하지 않고, 개발 전용 인자를 받으면 오류로 멈춘다. 크래시 보고 프로세스는 배포도 쓰므로 이 TU 의 `App::runHeadlessCommandlets` 다.
 *          자동화가 찾아야 하는 호스트 객체(핫 리로드 컨트롤러)는 정적 포인터가 아니라 호스트 범위(`HostLaunch::getHostScope`)에 걸고 `engine::EngineScopeUtil::findSubsystem<T>()` 로 찾게 합니다.
 *          런타임 UI 에 끼우는 것(일시정지 메뉴의 "끝내기", 스크린 리더)은 엔진의 `UIPlatformBinding` 이 맡습니다.
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/UserDataPath.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/Time/FrameTimestep.h"

#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Base/Frame/EngineFrameListener.h"
#include "Engine/Base/Module/IDevToolsModule.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Base/Subsystem/QuitRequestSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Telemetry/CrashReportStore.h"
#include "Engine/Diagnostics/Telemetry/ICrashReportUploader.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/SplashSubsystem.h"
#include "Engine/Platform/Window/SplashWindow.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIInitResult.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/DevOnlyArguments.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/System/Module/ModuleCatalog.h"
#include "Engine/System/Module/ModuleLoaderSubsystem.h"
#include "Engine/UI/Input/UIClipboardSubsystem.h"
#include "Engine/UI/UIPlatformBinding.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Host/App/AppEntry.h"
#include "Host/GameHost/GameHostLoop.h"
#include "Host/GameHost/HostLaunch.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace
{
    constexpr float32 kSplashConfigProgress = 0.40f; ///< 스플래시 진행 막대의 단계 값
    constexpr float32 kSplashWindowProgress = 0.60f;
    constexpr float32 kSplashModuleProgress = 0.75f;
    constexpr float32 kSplashFinalProgress  = 0.95f;
} // namespace

#if defined( SW_PLATFORM_WEB )
    #include <emscripten/emscripten.h>

namespace
{
    /** @brief 웹 영속 폴더입니다 — IndexedDB 를 비추는 IDBFS 마운트(유니티 WebGL 의 /idbfs 와 같은 모양). */
    constexpr const char* kWebPersistentRoot = "/persistent";
} // namespace

// IDBFS 를 붙이고 지난 세션의 파일을 읽어 올 때까지 기다린다(JSPI) — 본문은 Host/App/Web/WebPersistentRoot.js(Emscripten JS 라이브러리)다.
extern "C" void swMountWebPersistentRoot( const char* pRoot );
// 영속 폴더를 IndexedDB 로 내리기 시작한다(기다리지 않는다 — 페이지가 남아 있어 끝난다). 앱이 끝날 때 부른다: 숨김 · 닫힘 없이 끝난 세션의 마지막 세이브를 잃지 않게.
extern "C" void swFlushWebPersistentRoot();
// 브라우저의 다음 프레임까지 멈춘다(JSPI) — 본문은 Engine/Platform/Window/Web/WebFrame.js 다.
extern "C" void swWebFrameWait();
#endif

namespace sw
{
    class FramePacer;
    enum class WindowLifecycleEvent : uint8;

    /** @brief 창의 OS 메시지를 엔진에 전달하고 메인 루프를 돌리는 얇은 래퍼입니다. */
    class App
    {
    private:
        /**
         * @brief 크래시 보고 프로세스(`-crash-reporter=<폴더>`)입니다. 엔진은 명령줄 처리까지만 시작한 상태이며(서비스와 게임 모듈이 없습니다) 번들만 보내고 끝냅니다. 청해지지 않았으면 false 입니다.
         * @note App 은 GameFramework 의 HTTP 클라이언트를 링크하지 않아(층) 이 프로세스의 업로더는 보내지 않는 기본값이고 묶음을 건드리지 않습니다(`Kept`).
         *       끝점이 있는 게임은 다음 기동의 게임 프로세스가 같은 폴더를 올립니다(`TelemetryUploadSubsystem`).
         */
        static bool runCrashReporter( const CommandLine& commandLine )
        {
            AbsolutePath reporterFolder;
            if ( commandLine.tryGetArgument( CommandLineArgument::CRASH_REPORTER, reporterFolder ) == false || reporterFolder.empty() )
                return false;
            NullCrashReportUploader uploader;
            const uint32            sentCount = CrashReportStore{ reporterFolder }.uploadQueuedReports( uploader );
            SW_LOG_INFO_ID( "App.ReportSent", "[CrashReporter] %# report(s) sent from '%#'", sentCount, reporterFolder.c_str() );
            return true;
        }

        /**
         * @brief 창과 RHI 없이 선 App 의 작업(헤드리스)을 실행합니다. 엔진의 `Headless` 단계가 하지 못하는 일만 둡니다.
         * @details 크래시 보고(`-crash-reporter`)면 그것만 하고, 아니면 개발 계층 @p pDevToolsModule 의 에디터 모듈 작업 표(로컬라이제이션 · 임포트 · 참조 검사,
         *          `Dev/Tools/Host/EditorModuleHeadlessSession`)를 돌립니다(배포는 nullptr). 실패한 작업이 하나라도 있으면 `App::initialize` 가 false 를 반환합니다.
         * @return 실패한 작업이 없으면 true 입니다(명령줄이 없으면 아무것도 실행하지 않고 true).
         */
        [[nodiscard]] static bool runHeadlessCommandlets( const CommandLine* pCommandLine, IDevToolsModule* pDevToolsModule )
        {
            if ( pCommandLine == nullptr )
                return true;
            if ( runCrashReporter( *pCommandLine ) )
                return true; // 이 작업만 하고 끝낸다
            // 에디터 모듈 작업은 개발 계층의 표가 든다 — 배포에는 개발 계층도 그 인자도 없다.
            return pDevToolsModule == nullptr || pDevToolsModule->runEditorModuleCommandlets( *pCommandLine );
        }

        /** @brief 이 기계 · 빌드가 그 백엔드를 못 돌린다는(환경) 결과면 true 입니다. 결함일 수 있는 `Failed` 는 false 입니다. */
        static constexpr bool isRHIUnusableHere( RHIInitResult result )
        {
            return result == RHIInitResult::BackendNotBuilt || result == RHIInitResult::DriverUnsupported || result == RHIInitResult::DeviceUnsupported;
        }

        /** @brief 엔진 설정에서 프레임 시간 정책 값을 꺼냅니다(값의 출처는 `Config/Engine/EngineConfig.json` 하나다). */
        static FrameTimestep::Params makeFrameTimestepParams( const EngineConfig& config )
        {
            FrameTimestep::Params params;
            params._maxFrameDeltaTime    = config._maxFrameDeltaTime;
            params._fixedDeltaTime       = config._fixedDeltaTime;
            params._maxFixedStepPerFrame = config._maxFixedStepPerFrame;
            params._maxGameStepPerFrame  = config._maxGameStepPerFrame;
            return params;
        }

        /**
         * @brief 표면이 없거나 앱이 멈춘 동안 창 메시지를 기다리는 최대 시간입니다. 메시지(수명 이벤트)가 오면 곧 깬다(`GenericWindow::waitForMessages`).
         * @details 멈춘 동안 시간으로 할 일은 멈춤 흉내의 틱 세기(`GenericWindow::advanceLifecycleTick`)뿐이라 길게 잔다 — 배경에서 자주 깨면 전력을 쓴다.
         */
        static constexpr uint32 kPausedWaitMilliseconds = 100;

    public:
        App();
        ~App();

        /** @brief 창을 만들고 모듈과 엔진을 초기화합니다. */
        [[nodiscard]] bool initialize( int32 argc, utf8* pArgv[], const IContentFileSource* pFileSource );
        /** @brief 모든 자원을 해제합니다. @return 엔진 · 게임이 청한 종료 코드입니다(`HostLaunch::shutdownEngine`. 요청이 없었으면 `Passed`). */
        [[nodiscard]] ProcessExitCode shutdown();
        /**
         * @brief 메인 루프에 들어갈 준비를 합니다. 루프는 플랫폼 진입점이 돌린다(데스크톱은 `main` 의 `while`, 웹 · 모바일은 프레임 콜백).
         * @return 돌 루프가 있으면 true 입니다. 헤드리스 부팅 · 한 번 하고 끝나는 작업은 false 이고 그때는 `updateMainLoop` · `endMainLoop` 를 부르지 않습니다.
         */
        [[nodiscard]] bool beginMainLoop();
        /** @brief 창 메시지를 처리하고 한 프레임을 돕니다. 막지 않습니다. @return 루프를 끝낼 때면 false 입니다. */
        [[nodiscard]] bool updateMainLoop();
        /** @brief 루프가 끝났습니다. */
        void endMainLoop();
        /** @brief 루프를 끝낸 앱을 내리고 `shutdown` 의 종료 코드를 돌려줍니다(시나리오 결과 — `QuitRequestSubsystem`). 시나리오 실행의 종료 감시가 그 코드를 바꿀 수 있다. */
        [[nodiscard]] int32 finishMainLoop();
        /** @brief `initialize` 가 false 를 돌려준 뒤의 프로세스 종료 코드입니다. 헤드리스 작업 · 기동 단계가 고른 코드가 있으면 그것, 이 기계 · 빌드가 그 RHI 백엔드를 못 돌리면 `kRHIUnusableHereExitCode`, 그 밖은 `ProcessExitCode::InitializationFailed` 입니다. */
        int32 getInitFailureExitCode() const;

    private:
        struct Frame; ///< 메인 루프 한 바퀴의 단계 함수와 순서 표

        /** @brief 부팅 열이 소유한 게임 호스트 루프입니다(형식은 구성이 정한다 — `HostLaunch::loadModuleLibraries`). 호스트 로더가 돌기 전과 `shutdown` 뒤에는 nullptr 입니다. */
        GameHostLoop* getHostLoop() const;
        /** @brief 개발 계층에 기동 단계 하나를 적습니다(배포는 개발 계층이 없어 아무것도 하지 않는다). */
        void markStartupPhase( const utf8* pPhaseName ) const;

        // 부팅 단계. initialize() 가 차례로 부른다.
        /** @brief 플랫폼 창을 확보합니다. Engine 가 이미 만들어 두었으면 그 소유권을 넘겨받습니다. */
        bool ensureMainWindow( const EngineConfig& engineConfig, const CommandLine& commandLine );
        /**
         * @brief 기동 단계 `ModuleLoadStage` 의 호스트 로더입니다. 타입 공급자 모듈(GameFramework, 키트, SWGame)의 이미지를 로드해 그 타입을 등록합니다.
         * @details 헤드리스 작업(씬 쿠킹)도 이 단계를 지나므로 쿠킹이 게임과 키트 컴포넌트를 제 타입으로 쿠킹합니다. 인스턴스는 게임 호스트 서비스가 만듭니다.
         *          명령줄을 처음 보는 호스트 자리라 여기서 `-EnableEditor` 를 읽는다(에디터 관리자는 개발 계층이 만든다).
         */
        [[nodiscard]] bool loadModuleLibraries();
        /** @brief 창 콜백 · 개발 도구의 프레임 시작 훅을 연결합니다(호스트 서비스가 선 뒤). */
        void registerHostCallbacks();

        /** @brief 첫 그림이 나왔으면 스플래시를 닫고 주 창을 띄웁니다(개발 계층이 첫 프레임들의 시각을 남긴다). */
        void onStartupFrameEnded();
        /** @brief 이번 프레임의 페이싱 입력을 모읍니다. 에디터가 이번 프레임의 다시 그릴 까닭을 정한 뒤에 부릅니다. */
        [[nodiscard]] FramePacer::PacingInputs makeFramePacingInputs() const;
        /**
         * @brief 배속이 1 을 넘는 프레임의 남은 게임 걸음을 돌립니다. 마지막 걸음의 씬 틱 · 렌더는 부른 쪽의 `Engine::update` 가 합니다.
         * @param step `FrameTimestep::advance` 가 준 첫 걸음입니다(게임 업데이트를 이미 받았다).
         * @return 마지막 걸음입니다. 걸음 처리기가 앞 걸음 뒤에서 프레임을 닫았으면 비어 있습니다(돈 걸음의 씬 틱이 이미 끝났다).
         */
        [[nodiscard]] optional<FrameTimestep::Time> runExtraGameSteps( FrameTimestep::Time step );
        /**
         * @brief 지난 걸음의 패킷을 소켓에 실은 뒤 결정적 실행의 시계를 한 걸음 밉니다(`DeterministicRunSubsystem::advanceFrameClock`).
         * @return 프레임 장벽(여러 프로세스 실행)에서 다른 프로세스가 같은 시각을 아직 끝내지 않았으면 false 입니다. 걸음을 돌지 않고 다시 부릅니다.
         */
        [[nodiscard]] static bool tryAdvanceRunClock();

        /** @brief 설정 파일을 다시 읽었습니다. EngineConfig 면 프레임 시간 정책(최대 델타 · 고정 스텝)을 다시 정합니다. */
        void onConfigReloaded( const hashed_string& configTypeName );
        /** @brief 네이티브 창 이벤트를 전달합니다. */
        bool onWindowMessage( const NativeWindowEvent& event );
        /** @brief 주 창 수명 이벤트를 입력 · 오디오에 넘깁니다. 앱이 멈추면 입력을 놓고 진동 · 소리를 멈춥니다. 표면은 렌더러가 따로 받습니다. */
        void onAppLifecycle( WindowLifecycleEvent event );
        /** @brief 창의 모달 루프(Win32 끌기 · 크기 조절) 동안 메인 루프 대신 프레임 하나를 돌립니다. 메인 루프 밖이거나 표면이 멈췄으면 아무것도 하지 않는다. */
        void onWindowModalLoopUpdate();

    private:
        /**
         * @brief 부팅 열입니다 — 호스트 범위 · 개발 계층 · 엔진 · 게임 호스트 루프 · 호스트 서비스의 수명과 순서를 듭니다(Server 와 같은 것, `HostLaunch`).
         * @details `shutdown` 에서 호스트 서비스를 먼저 내립니다. `_launch` 는 첫 멤버라 암묵적 파괴에서도 마지막에 정리됩니다.
         */
        HostLaunch _launch;
        /** @brief 주 창입니다(관찰 포인터). 소유자는 엔진 범위의 `MainWindowSubsystem` 이라 엔진 종료 때 창이 파괴된다. `ensureMainWindow` 가 채운다. */
        GenericWindow* _pWindow;

        FrameTimestep _frameTimestep;
        /** @brief 런타임 UI 의 호스트 훅(스크린 리더 · 끝내기)입니다. 호스트 서비스 `RuntimeUIBinding`(`initialize` 가 더한다)가 세우고 내린다. */
        UIPlatformBinding _uiPlatformBinding;

        // 프레임마다 다시 만들 이유가 없는 델리게이트다. registerHostCallbacks 에서 한 번 묶는다.
        /** @brief 에디터 모드에서만 연결됩니다(게임 호스트 루프의 `getSceneViewCamera`). 비어 있으면 Engine 가 씬 카메라를 씁니다. */
        ViewCameraProviderDelegate _sceneViewCameraProvider;
        /** @brief 설정 다시 읽기 알림(`ConfigSubsystem::onConfigReloaded`)의 구독입니다. 엔진이 설정 표를 내리면 무효가 된다. */
        Subscription _configReloadedSubscription;
        Subscription _appLifecycleSubscription; ///< 주 창 수명 구독자(`onAppLifecycle`)
        /// @brief 메인 루프가 쓰는 페이서입니다(`beginMainLoop` 이 주 창 서비스에서 받는다). 루프 밖이면 nullptr 입니다.
        FramePacer*            _pFramePacer;
        HostType               _hostType;                 ///< `-EnableEditor` 면 Editor(`loadModuleLibraries` — 개발 계층의 에디터 관리자를 쓴다)
        uint8                  _bQuitAfterInitialize : 1; ///< 한 번 하고 끝나는 작업(`--render-portraits`)을 마쳤다. 루프에 들어가지 않는다.
        uint8                  _bRenderPaused        : 1; ///< 지난 틱에 표면이 없거나 앱이 멈춰 프레임을 돌지 않았다. 다시 돌 때 시계를 새로 잡는다
        uint8                  _bShowWindowPending   : 1; ///< 첫 그림이 나오면 스플래시를 닫고 주 창을 띄운다(`onStartupFrameEnded`)
        uint8                  _bActiveSceneSeen     : 1; ///< 지난 프레임 끝에 활성 씬이 있었다 — 다음 프레임 끝에 그 씬의 첫 그림이 나와 있다
        uint8                  _bStepCapLogged       : 1; ///< 배속 걸음이 상한에 잘렸다고 이미 남겼다
        [[maybe_unused]] uint8 _reserved             : 3;
    };

    /**
     * @struct App::Frame
     * @brief 메인 루프 한 바퀴가 도는 단계들입니다. 순서와 할당의 용도는 `runLoopPass` · `runFrame` 의 단계 표가 말합니다(`FrameStep`).
     * @details 창의 모달 루프가 `processMessages` 안에서 프레임을 하나 더 돌리므로(`onWindowModalLoopUpdate`) 값은 `App` 이 아니라 바퀴마다의 스택 객체에 둔다.
     */
    struct App::Frame
    {
        using Step = FrameStep<Frame>;

        App&                _app;
        FrameTimestep::Time _frameTime{};          ///< 이번 프레임의 시간(`advanceClock` 이 정한다)
        bool                _bKeepRunning{ true }; ///< 루프를 끝낼 때면 false

        /** @brief 창 메시지를 처리하고, 표면이 살아 있으면 프레임 하나를 돕니다. */
        void runLoopPass();
        /** @brief 프레임 하나입니다. 넷 세션의 일(리슨 호스트의 `[frame=N]` · 클라이언트 상태 해시)은 여기 없다 — 세션이 엔진 프레임 훅으로 한다(`NetSessionSubsystem::makeClientHostFrameListener`). */
        void runFrame();

    private:
        GameStepFlow processMessages();
        GameStepFlow waitWhileRenderPaused();
        GameStepFlow stopIfQuitRequested();
        GameStepFlow advanceClock();
        void         applyDisplayChanges();
        void         beginEngineFrame();
        void         pollShellActions();
        void         updateGame();
        void         updateEditorUI();
        void         beginFramePacing();
        void         updateModuleReload();
        void         updateEngine();
        void         applyDeviceChange();
        void         endEngineFrame();
        void         endStartupFrame();
        void         endFramePacing();
    };

    App::App()
        : _launch{}
        , _pWindow{ nullptr }
        , _frameTimestep{}
        , _uiPlatformBinding{}
        , _sceneViewCameraProvider{}
        , _configReloadedSubscription{}
        , _appLifecycleSubscription{}
        , _pFramePacer{ nullptr }
        , _hostType{ HostType::Runtime }
        , _bQuitAfterInitialize{ SW_FALSE }
        , _bRenderPaused{ SW_FALSE }
        , _bShowWindowPending{ SW_FALSE }
        , _bActiveSceneSeen{ SW_FALSE }
        , _bStepCapLogged{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    App::~App()
    {
        // `shutdown` 을 거쳤으면 창은 이미 없다. 거치지 않았으면 창이 아직 살아 있을 때(`_launch` 소멸 전) 뗀다.
        if ( _pWindow != nullptr )
        {
            _pWindow->unregisterCustomMessageHandler();
            _pWindow->unregisterModalLoopUpdateCallback();
        }
    }

    GameHostLoop* App::getHostLoop() const
    {
        return _launch.getHostLoop();
    }

    void App::markStartupPhase( const utf8* pPhaseName ) const
    {
        if ( IDevToolsModule* const pDevToolsModule = _launch.findDevToolsModule() )
            pDevToolsModule->markStartupPhase( pPhaseName );
    }

    // 길이를 나누지 않는다: 호스트 범위 → 엔진 → 헤드리스 작업 → 자동화 → 설정 감시 순의 시동 열이라 순서가 곧 뜻이다.
    // `Engine::initialize` 와 같은 이유다. 기동 단계표는 개발 계층이 든다(만든 때부터 잰다 — 배포는 재지 않는다).
    bool App::initialize( int32 argc, utf8* pArgv[], const IContentFileSource* pFileSource )
    {
        // 콘텐츠 루트 탐색은 Engine 가 로거를 시작한 뒤에 한다. 여기서 먼저 부르면 실패했을 때 로거가 없어 진단 메시지가
        // 사라지고, 반환값도 여기서는 쓸 곳이 없다.

        // 0. 호스트 범위를 먼저 세운다 — 엔진 범위의 부모다. 엔진의 `ModuleLoadStage` 기동 단계가 여기서 모듈 라이브러리 창구를 찾아 타입 공급자 모듈을 올리고
        //    (이 App 의 `loadModuleLibraries`), `ModuleUnloadStage` 종료 단계가 같은 창구로 모듈 DLL 을 내린다.
        //    개발 계층(핫 리로드 · 개발 도구)은 DevTools.dll 이 구현한다 — GameHost 는 DevTools 를 보지 않아 호스트가 만들어 넘긴다. 배포는 짓지 않는다.
        unique_ptr<IDevToolsModule> pDevToolsModule;
        if constexpr ( build::kShipping == false )
            pDevToolsModule = createDevToolsModule();
        if ( pFileSource != nullptr )
            (void)_launch.getHostScope().registerBorrowed( pFileSource ); // 엔진의 콘텐츠 루트가 찾아 건다(`Engine::initialize`). 새 범위라 겹치지 않는다
        if ( _launch.initializeHostScope( SW_DELEGATE_METHOD( ModuleTypeLoaderDelegate, &App::loadModuleLibraries, this ), "App", std::move( pDevToolsModule ) ) == false )
            return false;
        markStartupPhase( "hostScope" );

        // 1. 코어 매니저는 모두 Engine 가 초기화한다(헤드리스 작업 처리 포함).
        const HostLaunch::EngineStart engineStart = _launch.initializeEngine( argc, pArgv, EngineSubsystemHost::kClient );
        if ( engineStart == HostLaunch::EngineStart::Failed )
            return false;
        markStartupPhase( "engine" );
        // 헤드리스 모드(예: --cook-shaders, --cook-scenes)면 스플래시와 창 UI 를 건너뛴다.
        // App 이 맡는 헤드리스 작업은 크래시 보고와, 개발 계층의 에디터 모듈 작업 표(로컬라이제이션 도구, 원본 임포트)를 부르는 일이다(`runHeadlessCommandlets`).
        if ( engineStart == HostLaunch::EngineStart::Headless )
            return runHeadlessCommandlets( _launch.getEngine().getCommandLine(), _launch.findDevToolsModule() );

        // 무인 실행(-unattended)은 보는 사람이 없다 — 스플래시도 메인 창도 띄우지 않고 그리기 · 캡처만 한다(언리얼 -RenderOffScreen). 화면 표시를 보는 시나리오
        // (present="true")는 그 단계에서 자동화 세션이 메인 창을 띄운다(`AutomationSessionSubsystem::applyPresentPolicy`).
        // 스플래시는 엔진 기동이 에셋 직후 띄웠다(`SplashSubsystem`) — 여기서는 남은 단계의 진행을 적고 닫는다.
        SplashWindow           noSplash;
        SplashSubsystem* const pSplashHost = engine::EngineScopeUtil::findSubsystem<SplashSubsystem>();
        SplashWindow&          splash      = pSplashHost != nullptr ? pSplashHost->getSplash() : noSplash; // 렌더러 없는 구성은 스플래시 단계가 없다

        // 기동이 중간에 멈추면 스플래시를 닫는다. 창을 띄울 차례가 된 성공 경로만 `release` 한다(창이 뜰 때 `onStartupFrameEnded` 가 닫는다).
        ScopeExit dismissUnlessShown{ [&splash]()
        { splash.dismiss(); } };
        splash.updateStatus( "Loading Configuration & Display...", kSplashConfigProgress );

        ConfigSubsystem*   pConfigManager = _launch.getEngine().getConfigSubsystem();
        const CommandLine* pCommandLine   = _launch.getEngine().getCommandLine();
        if ( pConfigManager == nullptr || pCommandLine == nullptr )
            return false;

        const EngineConfig* pEngineConfig = pConfigManager->getConfig<EngineConfig>();
        if ( pEngineConfig == nullptr )
            return false;

        // 자동화 시나리오는 엔진 기동이 끝난 지금, 모듈을 올리기 전에 시작한다(첫 단계의 시작 조건이 모듈 · 씬이 설 때까지 기다린다). 배포는 실행기가 없다.
        IDevToolsModule* const pRunningDevToolsModule = _launch.findDevToolsModule();
        if ( pRunningDevToolsModule != nullptr && pRunningDevToolsModule->startAutomation( *pCommandLine ) == false )
            return false;

        _frameTimestep.configure( makeFrameTimestepParams( *pEngineConfig ) );
        // 에디터가 Config/ 를 감시해 다시 읽으면(ConfigSubsystem::reloadConfigFile) 프레임 시간 정책도 따라간다.
        _configReloadedSubscription = pConfigManager->onConfigReloaded().add( SW_DELEGATE_METHOD( Delegate<void( const hashed_string& )>, &App::onConfigReloaded, this ) );

        // 2. 창 소유권을 가져온다(초기화 중에는 숨긴 상태로 시작한다).
        splash.updateStatus( "Initializing Platform Window & Graphics...", kSplashWindowProgress );
        if ( ensureMainWindow( *pEngineConfig, *pCommandLine ) == false )
            return false;
        markStartupPhase( "window" );

        // 3. 호스트 서브시스템(게임 · 에디터 인스턴스, 교체기, 런타임 UI 훅, 개발 콘솔)을 의존 순서로 세운다. 내리는 것은 `shutdown` 의 역순 한 줄이다.
        splash.updateStatus( "Loading Modules & Compiling Shaders...", kSplashModuleProgress );
        _launch.addGameHostSubsystem( _pWindow, {} );
        SubsystemCollection& hostSubsystems = _launch.getHostSubsystems();
        // 런타임 UI 의 클립보드 · 접근성 · 끝내기 명령.
        (void)hostSubsystems.addStep(
            "RuntimeUIBinding", HostLaunch::kMemoryTag, {}, [this, pCommandLine]()
        {
            // 무인 실행은 엔진 안 클립보드를 쓴다 — 함께 도는 시나리오들이 한 클립보드를 서로 덮고, 사람이 복사해 둔 글도 지운다.
            engine::EngineScopeUtil::getSubsystem<UIClipboardSubsystem>().setSystemClipboardEnabled( pCommandLine->isAutomatedRun() == false );
            if ( _hostType == HostType::Runtime ) // 에디터는 창을 ImGui 가 쓴다 — 게임 UI 만 스크린 리더에 내보이지 않는다
                _uiPlatformBinding.installGameWindow( _pWindow );
            return true;
        }, [this]()
        {
            engine::EngineScopeUtil::getSubsystem<UIClipboardSubsystem>().setSystemClipboardEnabled( false );
            _uiPlatformBinding.remove();
        } );
        _launch.addDevConsoleHostSubsystem();
        if ( _launch.startHostSubsystems() == false )
            return false;
        markStartupPhase( "modules" );

        // 모듈이 선 뒤 한 번 하고 끝나는 작업(초상화 굽기)은 개발 계층이 맡는다. 실행했으면 창을 띄우지 않고 끝낸다.
        const HostTaskResult afterServices = pRunningDevToolsModule != nullptr ? pRunningDevToolsModule->runAfterHostSubsystems( *pCommandLine ) : HostTaskResult::NotRequested;
        if ( afterServices != HostTaskResult::NotRequested )
        {
            _bQuitAfterInitialize = SW_TRUE;
            return afterServices != HostTaskResult::Failed;
        }

        // 4. 창 콜백과 이벤트 전달을 설정한다.
        splash.updateStatus( "Finalizing Setup...", kSplashFinalProgress );
        registerHostCallbacks();

        // 보는 사람이 있으면(무인이 아니거나, 무인이어도 지켜보는 표시가 있으면) 창을 띄운다 — `MainWindowSubsystem::shouldRenderOffScreen`.
        // 띄우는 것은 첫 그림이 나온 뒤다(`onStartupFrameEnded`): 첫 프레임은 시작 씬을 받느라 길어(Debug 수 초) 그동안 빈 흰 창이 보였다. 그 사이는 스플래시가 진행을 보인다
        // (언리얼도 첫 맵이 설 때까지 스플래시를 둔다).
        if ( MainWindowSubsystem::shouldRenderOffScreen( *_launch.getEngine().getCommandLine() ) == false )
        {
            splash.updateStatus( "Loading First Scene...", 1.0f );
            _bShowWindowPending = SW_TRUE;
            dismissUnlessShown.release();
        }

        if ( pRunningDevToolsModule != nullptr )
            pRunningDevToolsModule->logStartupPhases();

        return true;
    }

    bool App::ensureMainWindow( const EngineConfig& engineConfig, const CommandLine& commandLine )
    {
        uint32 width  = engineConfig._window._width;
        uint32 height = engineConfig._window._height;
        commandLine.overrideIfGiven( CommandLineArgument::WIDTH, width );
        commandLine.overrideIfGiven( CommandLineArgument::HEIGHT, height );

        // 주 창은 엔진 범위의 서브시스템(MainWindow)이 소유한다. 엔진 기동(RHI)이 기본 창을 만들어 넘겨 두었으면 그것을 쓰고, 없으면(헤드리스 작업 등) 여기서 만들어 넘긴다.
        // App 은 관찰 포인터만 든다 — 창은 엔진 종료 때 그 서브시스템이 파괴한다.
        MainWindowSubsystem* const pWindowHost = engine::EngineScopeUtil::findSubsystem<MainWindowSubsystem>();
        if ( pWindowHost == nullptr )
        {
            SW_LOG_ERROR_ID( "App.EngineScopeNoMainWindow", "The engine scope has no MainWindow subsystem!" );
            return false;
        }
        if ( pWindowHost->findWindow() == nullptr )
        {
            unique_ptr<GenericWindow> window = GenericWindow::createMainWindow( engine::EngineScopeUtil::getSubsystem<PackEngineSettings>()._windowTitle.c_str(), width, height, commandLine );
            if ( window == nullptr )
            {
                SW_LOG_ERROR_ID( "App.FailedCreatePlatformWindow", "Failed to create platform window!" );
                return false;
            }
            window->showWindow( false );
            if ( pWindowHost->attach( window ) == false )
            {
                SW_LOG_ERROR_ID( "App.MainWindowOwnerRefused", "The main window owner refused the platform window!" );
                return false;
            }
        }
        _pWindow = pWindowHost->findWindow();
        return true;
    }

    bool App::loadModuleLibraries()
    {
        const CommandLine* const pCommandLine = _launch.getEngine().getCommandLine();
        if ( pCommandLine == nullptr )
            return false;
        // 개발 인자(-EnableEditor · -scenario …)는 배포 구성에 등록되지 않아 파싱에서 모르는 인자로 거절된다 — 여기서 따로 막지 않는다.
        _hostType = pCommandLine->isFlagGiven( DevOnlyArguments::kEnableEditor ) ? HostType::Editor : HostType::Runtime; // 명령줄 경계에서 한 번 바꾼다

        // App 은 빌드가 담은 모든 대상을 로드한다(Game 은 클라이언트와 리슨 서버용 서버 모듈, Client 는 클라이언트). 전용 서버는 Server 실행 파일이 Server 대상으로 같은 해석을 한다.
        // 에디터를 켰으면 개발 계층이 에디터 관리자를 만든다 — 백엔드가 에디터를 지원하는지는 에디터가 안다(못 하면 에디터 초기화가 실패한다).
        return _launch.loadModuleLibraries( ModuleCatalog::getBuildTargetMask(), _hostType );
    }

    void App::onAppLifecycle( const WindowLifecycleEvent event )
    {
        if ( event == WindowLifecycleEvent::MemoryLow || event == WindowLifecycleEvent::MemoryCritical )
        {
            // 이미 낸 패킷이 유예 없이 거둘 에셋을 읽고 있을 수 있다(씬 전환의 `ISceneRenderBinding::flushRenderThread` 와 같다).
            if ( IEngineRenderer* const pRenderer = _launch.getEngine().getEngineRenderer() )
                pRenderer->flushSubmittedPackets();
            engine::EngineScopeUtil::notifyMemoryPressure( event == WindowLifecycleEvent::MemoryCritical ? MemoryPressureLevel::Critical : MemoryPressureLevel::Low );
            return;
        }
        // 표면을 잃고 찾는 것(SurfaceLost · SurfaceRestored)은 렌더러 몫이다 — 앱이 멈추고 돌아오는 것만 본다.
        if ( event != WindowLifecycleEvent::AppSuspended && event != WindowLifecycleEvent::AppResumed )
            return;
        const bool bSuspended = event == WindowLifecycleEvent::AppSuspended;
        if ( bSuspended )
        {
            if ( InputSubsystem* const pInput = engine::EngineScopeUtil::findSubsystem<InputSubsystem>() ) // 선택: 헤드리스 구성은 입력이 없다
                pInput->onAppSuspended();
        }
        if ( AudioSubsystem* const pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>() ) // 선택: 오디오 없는 구성
        {
            if ( bSuspended )
                pAudio->getOutput().suspend();
            else
                pAudio->getOutput().resume();
        }
    }

    void App::registerHostCallbacks()
    {
        // 주 창의 처리기 칸은 주인이 하나다(소멸자가 뗀다). 크기 칸은 엔진이 쥔다(스왑체인).
        _pWindow->registerCustomMessageHandler( SW_DELEGATE_METHOD( WindowMessageHandlerDelegate, &App::onWindowMessage, this ) );
        _appLifecycleSubscription = _pWindow->registerLifecycleListener( SW_DELEGATE_METHOD( WindowLifecycleDelegate, &App::onAppLifecycle, this ) );
        _pWindow->registerModalLoopUpdateCallback( SW_DELEGATE_METHOD( WindowModalLoopUpdateDelegate, &App::onWindowModalLoopUpdate, this ) );

        // 연결 대상이 프레임마다 바뀌지 않으므로 루프 안이 아니라 여기서 한 번만 연결한다.
        // 에디터 뷰 카메라는 에디터 모드에서만 연결한다. 비어 있다는 사실이 곧 "씬 카메라를 쓴다"는 뜻이므로 루프에서 모드를
        // 나눌 필요가 없다.
        if ( _hostType == HostType::Editor )
        {
            // 모듈 매니저는 루프가 도는 동안 산다(호스트 서비스 `Game` 이 세우고 루프 뒤 `shutdown` 이 내린다) — App 이 중계하지 않고 바로 묶는다.
            _sceneViewCameraProvider = SW_DELEGATE_METHOD( ViewCameraProviderDelegate, &GameHostLoop::getSceneViewCamera, static_cast<const GameHostLoop*>( getHostLoop() ) );
            // 창 최소 크기 · 에디터 렌더 훅은 에디터 관리자가, 단언 대화상자(`AssertDialog`)는 개발 도구가 스스로 건다 — 배포는 DevTools 를 링크하지 않는다.
        }
    }

    ProcessExitCode App::shutdown()
    {
        // 호스트 서브시스템을 선 순서의 역순으로 내린다(순서는 각 서비스 형식의 의존 선언 — 게임에 기대는 콘솔이 게임보다 먼저, 게임이 엔진보다 먼저).
        _launch.stopHostSubsystems();

        // 창은 엔진(RHI) 뒤에 파괴한다 — 소유자(MainWindow 서브시스템)가 RHI 에 기대는 순서로 내린다(제목은 창 안의 고정 버퍼라 누수 보고에 남지 않는다).
        const ProcessExitCode exitCode = _launch.shutdownEngine();

        // 주 창은 엔진 범위의 MainWindow 서브시스템이 소유한다 — 엔진 종료(RHI 가 내려간 뒤)가 파괴했다. 관찰 포인터만 비운다.
        _pWindow = nullptr;
        return exitCode;
    }

    void App::onStartupFrameEnded()
    {
        IDevToolsModule* const pDevToolsModule = _launch.findDevToolsModule();
        if ( pDevToolsModule != nullptr )
            pDevToolsModule->onFrameEnded();
        if ( _bShowWindowPending == SW_FALSE )
            return;
        // 활성 씬이 선 프레임 다음 프레임이 끝나면 그 씬의 첫 그림이 나와 있다(렌더 스레드가 한 프레임 늦게 낸다). 그때 스플래시를 닫고 주 창을 띄운다.
        const bool bSceneActive = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getActiveScene() != nullptr;
        if ( bSceneActive && _bActiveSceneSeen == SW_TRUE )
        {
            _bShowWindowPending = SW_FALSE;
            if ( SplashSubsystem* const pSplashHost = engine::EngineScopeUtil::findSubsystem<SplashSubsystem>() ) // 선택: 렌더러 없는 구성은 스플래시가 없다
                pSplashHost->getSplash().dismiss();
            _pWindow->showWindow( true );
            if ( pDevToolsModule != nullptr )
                pDevToolsModule->onMainWindowShown();
        }
        _bActiveSceneSeen = bSceneActive ? SW_TRUE : SW_FALSE;
    }

    FramePacer::PacingInputs App::makeFramePacingInputs() const
    {
        FramePacer::PacingInputs     inputs;
        const IDevToolsModule* const pDevToolsModule = _launch.findDevToolsModule();
        inputs._bAutomationRun                       = pDevToolsModule != nullptr && pDevToolsModule->isAutomationBusy();
        const NetSessionSubsystem* const pNetSession = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<NetSessionSubsystem>() : nullptr;
        inputs._bListenHost                          = pNetSession != nullptr && pNetSession->isListening();
        inputs._bMinimized                           = _pWindow->isMinimized();
        inputs._bFocused                             = _pWindow->hasFocus();
        inputs._bEditorQuiet                         = getHostLoop()->getFrameState()._bEditorQuiet == SW_TRUE;
        return inputs;
    }

    void App::Frame::runLoopPass()
    {
        static constexpr Step kArrStep[] = {
            Step::of<MemoryTag::EngineMisc>( &Frame::processMessages ),
            Step::of<MemoryTag::EngineMisc>( &Frame::waitWhileRenderPaused ),
        };
        if ( Step::run( *this, kArrStep ) == GameStepFlow::Continue )
            runFrame();
    }

    void App::Frame::runFrame()
    {
        static constexpr Step kArrStep[] = {
            Step::of<MemoryTag::EngineMisc>( &Frame::stopIfQuitRequested ),
            Step::of<MemoryTag::EngineMisc>( &Frame::advanceClock ),
            Step::of<MemoryTag::EngineMisc>( &Frame::applyDisplayChanges ),
            Step::of<MemoryTag::EngineMisc>( &Frame::beginEngineFrame ),
            Step::of<MemoryTag::EngineMisc>( &Frame::pollShellActions ),
            Step::of<MemoryTag::Game>( &Frame::updateGame ),
            Step::of<MemoryTag::Editor>( &Frame::updateEditorUI ),
            Step::of<MemoryTag::EngineMisc>( &Frame::beginFramePacing ),
            Step::of<MemoryTag::EngineMisc>( &Frame::updateModuleReload ),
            Step::of<MemoryTag::EngineMisc>( &Frame::updateEngine ),
            Step::of<MemoryTag::RenderCPU>( &Frame::applyDeviceChange ),
            Step::of<MemoryTag::EngineMisc>( &Frame::endEngineFrame ),
            Step::of<MemoryTag::EngineMisc>( &Frame::endStartupFrame ),
            Step::of<MemoryTag::EngineMisc>( &Frame::endFramePacing ),
        };
        (void)Step::run( *this, kArrStep );
    }

    GameStepFlow App::Frame::processMessages()
    {
        SW_PROFILE_SCOPE( "GT.Host.messages" );
        _bKeepRunning = _app._pWindow->processMessages();
        return _bKeepRunning ? GameStepFlow::Continue : GameStepFlow::EndFrame;
    }

    GameStepFlow App::Frame::waitWhileRenderPaused()
    {
        _app._pWindow->advanceLifecycleTick();
        // 표면이 없거나 앱이 멈췄으면 프레임을 돌지 않는다 — 프로세스는 살아 있고 게임 시간은 멈춘다(Android onPause · 언리얼 `FAppEventManager` 가 넣는 자리). 메시지만 처리하며 기다린다.
        if ( _app._pWindow->isRenderPaused() )
        {
            _app._bRenderPaused = SW_TRUE;
            // 플랫폼 이벤트 루프가 메시지를 기다리므로 여기서 잠들지 않는다. 웹은 숨은 탭의 프레임 콜백이 멈추고, Android 는 ALooper 에서 명령을 기다린다.
            _app._pWindow->waitForMessages( kPausedWaitMilliseconds );
            return GameStepFlow::EndFrame;
        }
        // 멈춘 동안 흐른 실제 시간을 한 프레임의 델타로 받지 않는다.
        if ( _app._bRenderPaused == SW_TRUE )
        {
            _app._bRenderPaused = SW_FALSE;
            _app._frameTimestep.start();
        }
        return GameStepFlow::Continue;
    }

    GameStepFlow App::Frame::stopIfQuitRequested()
    {
        _app._pFramePacer->markFrameStart();
        // 프로파일 실행(-gv_profileFrames=N, 개발 도구의 프레임 관찰자)과 자동화 시나리오(-scenario)는 스스로 끝난다(종료 코드는 `finishMainLoop`). 부모 프로세스는 표준 입력의 quit 으로 끝낸다(개발 도구 관찰자).
        if ( _app._launch.getEngine().isQuitRequested() == false )
            return GameStepFlow::Continue;
        _app._pWindow->forceClose();
        _bKeepRunning = false;
        return GameStepFlow::EndFrame;
    }

    GameStepFlow App::Frame::advanceClock()
    {
        SW_PROFILE_SCOPE( "GT.Host.clock" ); // 네트워크 받기 포함
        // 결정적 실행의 프레임 고정 시간(0 이면 벽시계) — 채우는 쪽(자동화 · 개발 스위치)이 없는 배포본은 늘 0 이다. 엔진 시계(게임 시한)도 같은 고정 시간만큼 민다.
        if ( tryAdvanceRunClock() == false )
            return GameStepFlow::EndFrame; // 다른 프로세스를 기다리는 동안 창 메시지를 처리하고 다시 온다
        const float32 timeScale = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().get();
        _frameTime              = _app._frameTimestep.advance( timeScale, RealSeconds{ DeterministicRunUtil::getRunPolicy().getFixedFrameDelta().toSecondsFloat32() } );
        if ( _app._frameTimestep.isStepCapped() && _app._bStepCapLogged == SW_FALSE )
        {
            _app._bStepCapLogged = SW_TRUE;
            SW_LOG_WARNING_ID( "App.GameStepCapped", "게임 배속 %#배가 한 프레임 걸음 상한(EngineConfig _maxGameStepPerFrame)에 잘려 상한 배수까지만 빨라집니다", timeScale );
        }
        return GameStepFlow::Continue;
    }

    void App::Frame::applyDisplayChanges()
    {
        SW_PROFILE_SCOPE( "GT.Host.displayChanges" );
        // 사용자 설정의 화면 변경(창 방식, 해상도, VSync)은 OS 리사이즈와 같은 시점인 프레임 시작 전에 처리한다.
        UserSettingsSubsystem& userSettings = engine::EngineScopeUtil::getSubsystem<UserSettingsSubsystem>();
        userSettings.update( _frameTime._unscaledDeltaTime ); // 확인 카운트다운은 정지 · 배율과 무관하게 흐른다. 시간이 다 돼 되돌린 화면 값도 바로 아래에서 적용한다
        userSettings.applyDisplayRequest( _app._launch.getEngine().getEngineRenderer(), *_app._pWindow );
        // 메시지 처리와 화면 설정이 모은 크기 변경은 마지막 크기로 한 번 적용한다. 멈춘 틱은 여기에 오지 않아 표면이 없는 동안에는 미룬다.
        _app._pWindow->applyPendingResize();
    }

    void App::Frame::beginEngineFrame()
    {
        _app._launch.getEngine().beginFrame( _frameTime._deltaTime, _frameTime._unscaledDeltaTime ); // 정지 메뉴와 페이드는 게임이 멈춰도 돈다.
        // 에디터 Play/Pause 상태를 여기서 한 번 고정한다. 아래 고정 스텝이 여러 번 돌아도 DLL 경계를 넘어 다시 묻지 않고,
        // 모든 단계가 같은 답을 본다.
        _app.getHostLoop()->beginFrame();
    }

    void App::Frame::pollShellActions()
    {
        SW_PROFILE_SCOPE( "GT.Host.shellActions" );
        // 셸 액션(리로드 단축키 · 개발 콘솔 키)을 이번 프레임 것으로 갱신한 뒤 읽는다(콘솔은 씬 틱 뒤 개발 도구 관찰자). Shipping 에는 둘 다 없어 셸 InputMap 도 로드하지 않는다.
        if ( IDevToolsModule* const pDevToolsModule = _app._launch.findDevToolsModule() )
            pDevToolsModule->pollShellActions( _frameTime._unscaledDeltaTime ); // 셸 단축키도 게임 입력 맵처럼 실제 시간으로 돈다
    }

    void App::Frame::updateGame() // NOLINT(readability-make-member-function-const): 프레임 단계 표(`FrameStep`)의 함수이고 게임을 한 프레임 진행한다 — const 프레임으로 부를 수 있으면 안 된다
    {
        _app.getHostLoop()->updateGameFrame( _frameTime._fixedDeltaTime, _frameTime._fixedStepCount, _frameTime._deltaTime );
    }

    void App::Frame::updateEditorUI() // NOLINT(readability-make-member-function-const): 프레임 단계 표의 함수이고 에디터 상태를 바꾼다(`updateGame` 과 같다)
    {
        // 에디터가 없으면 바로 돌아온다. 이 호출이 게임 뷰와 씬 뷰 RT, 씬 틱 여부를 확정한다.
        SW_PROFILE_SCOPE( "GT.Editor.updateUI" );
        _app.getHostLoop()->updateHostModuleUI();
    }

    void App::Frame::beginFramePacing()
    {
        // 이번 프레임의 페이싱 상태를 정한다 — 에디터가 이번 프레임의 다시 그릴 까닭을 정한 뒤다. 실행 인자(`-gv_framePacing` · 시나리오 · 프로파일 · 리슨 포트)가
        // 고른 상태가 창 · 에디터 상태(최소화 · 유휴 · 포커스)보다 앞선다.
        _app._pFramePacer->beginFrame( _app.makeFramePacingInputs() );
    }

    void App::Frame::updateModuleReload()
    {
        SW_PROFILE_SCOPE( "GT.Host.moduleReload" );
        // 모듈 교체는 틱 직전(게임 업데이트 뒤, 씬 틱 앞)에 한다. 여기서 DLL 이 바뀌고 인스턴스가 새로 만들어지기 때문이다.
        _app._launch.updateModuleReload();
    }

    void App::Frame::updateEngine()
    {
        // 카메라 포인터를 미리 잡아 두면 tick 안의 씬 전환이나 핫 리로드가 그 GameObject 를 파괴한 뒤 역참조하게 된다. 그래서
        // 조회 자체를 tick 안으로 넘긴다(`_sceneViewCameraProvider`).
        Engine&         gameEngine = _app._launch.getEngine();
        GameHostLoop&   hostLoop   = *_app.getHostLoop();
        const SceneTick sceneTick  = hostLoop.getFrameState()._bTickScene == SW_TRUE ? SceneTick::Run : SceneTick::Pause;
        // 씬 틱이 선(에디터 일시정지) 프레임은 걸음을 늘리지 않는다.
        const optional<FrameTimestep::Time> lastStep = sceneTick == SceneTick::Run ? _app.runExtraGameSteps( _frameTime ) : optional<FrameTimestep::Time>{ _frameTime };
        // 걸음 처리기가 닫은 프레임은 돈 걸음의 씬 틱이 끝났다 — 다시 틱하면 조건이 선 걸음보다 한 걸음 더 간다.
        if ( lastStep.has_value() )
            gameEngine.update( lastStep->_deltaTime, hostLoop.getViews(), _app._sceneViewCameraProvider, sceneTick );
        else
            gameEngine.update( GameSeconds{}, hostLoop.getViews(), _app._sceneViewCameraProvider, SceneTick::Done );
        SW_PROFILE_SCOPE( "GT.Editor.endFrame" );
        hostLoop.endHostModuleFrame();
    }

    void App::Frame::applyDeviceChange()
    {
        // 프레임 경계의 장치 교체 · 다시 만들기 — 개발 구성의 백엔드 교체(`gv_rhiBackend`)와 배포도 쓰는 장치 분실 재생성(`RHIDeviceLostPolicy::Recreate`)이 같은 길이다.
        // 창 모달 루프 안의 프레임은 건너뛴다 — 교체가 창을 다시 만들면 아직 그 창에서 도는 모달 루프의 HWND 가 사라진다. 예약은 남아 루프가 끝난 뒤 첫 프레임이 한다.
        // 실패는 반환값으로 따로 다루지 않는다 — 장치나 모듈 인스턴스가 없으면 게임 호스트 루프가 종료(DeviceLost)를 이미 요청했고, 되돌린 교체는 렌더러가 센다(`RHI.SwapFailedCount`).
        if ( _app._pWindow->isInModalLoopUpdate() == false )
            (void)_app.getHostLoop()->applyPendingDeviceChange( engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>() );
    }

    void App::Frame::endEngineFrame()
    {
        _app._launch.getEngine().endFrame();
    }

    void App::Frame::endStartupFrame()
    {
        _app.onStartupFrameEnded();
    }

    void App::Frame::endFramePacing()
    {
        SW_PROFILE_SCOPE( "GT.Host.pacing" ); // 쉬는 시간이다
        // 배경이면 상한 주기까지, 최소화면 창 메시지가 올 때까지 잔다. 다른 상태는 바로 다음 프레임이다.
        _app._pFramePacer->endFrame( *_app._pWindow );
    }

    bool App::tryAdvanceRunClock()
    {
        if ( NetSessionSubsystem* const pSession = engine::EngineScopeUtil::findSubsystem<NetSessionSubsystem>() )
            pSession->pollTransport();
        return engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().advanceFrameClock();
    }

    optional<FrameTimestep::Time> App::runExtraGameSteps( FrameTimestep::Time step )
    {
        /** @brief `FrameTimestep::runPendingSteps` 가 부르는 일을 엔진 · 게임 호스트 루프에 잇습니다. */
        struct GameStepHost
        {
            Engine&       _engine;
            GameHostLoop& _hostLoop;

            bool         isQuitRequested() const { return _engine.isQuitRequested(); }
            float32      getTimeScale() const { return engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().get(); }
            GameStepFlow advanceGameStep( GameSeconds deltaTime ) { return _engine.advanceGameStep( deltaTime ); }
            // 결정적 실행의 엔진 시계(게임 시한)도 걸음마다 민다 — 고정 델타 N 배속 한 프레임이 1 배속 N 프레임만큼 흐른다.
            // 프레임 장벽이 있으면 걸음마다 남을 기다린다 — 건너뛰면 프로세스마다 걸음 수가 갈린다. 조정자가 연결을 끊으면 장벽이 실행을 끝낸다.
            void advanceStepClock()
            {
                while ( tryAdvanceRunClock() == false )
                {
                }
            }
            void updateGameStep( const FrameTimestep::Time& time ) { _hostLoop.updateGameFrame( time._fixedDeltaTime, time._fixedStepCount, time._deltaTime ); }
        };
        GameStepHost host{ _launch.getEngine(), *getHostLoop() };
        return _frameTimestep.runPendingSteps( step, host );
    }

    bool App::beginMainLoop()
    {
        // 루프는 창이 있어야 돈다. 헤드리스 부팅(예: --cook-shaders)은 창을 만들지 않으므로 여기서 끝난다. 모드 플래그가 아니라
        // 실제 선행 조건으로 적는다.
        if ( _pWindow == nullptr || _bQuitAfterInitialize == SW_TRUE )
            return false;

        if ( IDevToolsModule* const pDevToolsModule = _launch.findDevToolsModule() )
            pDevToolsModule->onMainLoopEntered();
        _frameTimestep.start();

        // 페이서는 주 창 서비스가 든다 — 창(`_pWindow`)을 그 서비스에서 받았으므로 여기서 없으면 결함이다.
        MainWindowSubsystem* const pWindowHost = engine::EngineScopeUtil::findSubsystem<MainWindowSubsystem>();
        if ( pWindowHost == nullptr )
        {
            SW_LOG_ERROR_ID( "App.EngineScopeNoMainWindow2", "The engine scope has no MainWindow subsystem - the main loop cannot pace frames" );
            return false;
        }
        _pFramePacer = &pWindowHost->getFramePacer();
        return true;
    }

    bool App::updateMainLoop()
    {
        Frame frame{ *this };
        frame.runLoopPass();
        return frame._bKeepRunning;
    }

    void App::onWindowModalLoopUpdate()
    {
        // 메인 루프의 `processMessages` 안이다(창 프로시저 → 모달 루프 → WM_TIMER). 루프 밖(기동 · 종료)의 메시지 처리나 멈춘 표면이면 프레임을 돌지 않는다.
        if ( _pFramePacer == nullptr || _pWindow->isRenderPaused() )
            return;
        Frame frame{ *this };
        frame.runFrame(); // 끝내기 요청은 창 닫기를 청하고, 모달 루프가 끝난 뒤 메인 루프의 `processMessages` 가 본다
    }

    int32 App::finishMainLoop()
    {
        endMainLoop();
        // 시나리오 실행이면 종료도 감시한다 — 감시는 이 함수 끝(엔진이 다 내려간 뒤)에 놓인다.
        IDevToolsModule* const                     pDevToolsModule = _launch.findDevToolsModule();
        const unique_ptr<IAutomationShutdownWatch> shutdownWatch   = pDevToolsModule != nullptr ? pDevToolsModule->watchAutomationShutdown() : nullptr;
        const int32                                exitCode        = static_cast<int32>( shutdown() ); // 프로세스 경계 — 엔진 안에서는 표의 열거형이다
        return shutdownWatch != nullptr ? shutdownWatch->resolveExitCode( exitCode ) : exitCode;
    }

    void App::endMainLoop()
    {
        _pFramePacer = nullptr;
        // 창이 닫혀 끝났으면 자동화 시나리오가 그 결과를 종료 코드로 정한다(시나리오가 이미 끝냈으면 아무 일도 없다).
        _launch.getEngine().onWindowClosed();
    }

    int32 App::getInitFailureExitCode() const
    {
        // 헤드리스 작업이 정한 코드(시나리오 행렬의 시나리오 결과)가 먼저다.
        const bool            bHeadlessFailed  = _launch.getEngine().isHeadless() && _launch.getEngine().hasCommandletFailed();
        const optional<int32> headlessExitCode = _launch.getEngine().getHeadlessFailureExitCode();
        if ( bHeadlessFailed && headlessExitCode.has_value() )
            return *headlessExitCode;
        // 기동 단계가 실패하면서 종료 코드를 골랐으면 그 코드다(시나리오 실행의 사용자 데이터 뿌리 거절 — 로드 오류 11, `AutomationUserDataSubsystem`).
        if ( _launch.getEngine().isQuitRequested() && _launch.getEngine().getExitCode() != ProcessExitCode::Passed )
            return static_cast<int32>( _launch.getEngine().getExitCode() );
        // 환경 탓(백엔드가 이 빌드에 없거나 드라이버가 기능을 주지 않음)은 테스트와 스크립트가 건너뜀으로 읽는 코드로 끝낸다. 그 밖은 초기화 실패다 —
        // 표에 없는 -1 로 끝내면 자동화가 크래시로 셌다(언리얼도 초기화 실패 코드를 따로 낸다). 까닭은 초기화가 오류 로그로 남겼다.
        return isRHIUnusableHere( _launch.getEngine().getRHIInitResult() ) ? kRHIUnusableHereExitCode : static_cast<int32>( ProcessExitCode::InitializationFailed );
    }

    void App::onConfigReloaded( const hashed_string& configTypeName )
    {
        if ( configTypeName != EngineConfig::StaticType()->_fullyQualifiedName )
            return;
        const ConfigSubsystem* pConfigManager = _launch.getEngine().getConfigSubsystem();
        const EngineConfig*    pEngineConfig  = pConfigManager != nullptr ? pConfigManager->getConfig<EngineConfig>() : nullptr;
        if ( pEngineConfig != nullptr )
            _frameTimestep.configure( makeFrameTimestepParams( *pEngineConfig ) );
    }

    bool App::onWindowMessage( const NativeWindowEvent& event )
    {
        // 무인 자동화는 사람의 마우스와 키보드 입력을 여기서 버린다. 에디터(ImGui)와 게임 입력 둘 다에 닿지 않는다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() && engine::EngineScopeUtil::getSubsystem<InputSubsystem>().shouldDropNativeEvent( event ) )
            return false;

        // 이벤트를 호스트 모듈(에디터 ImGui)에 먼저 보낸다.
        GameHostLoop* const pHostLoop         = getHostLoop();
        const bool          bConsumedByEditor = ( pHostLoop != nullptr && pHostLoop->processHostModuleEvent( event ) );

        // 에디터가 가로채지 않았을 때만 게임 InputSubsystem 로 전달한다.
        if ( bConsumedByEditor == false && engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<InputSubsystem>().processNativeEvent( event );

        // Win32 OS 수준의 포커스와 활성화(DefWindowProc)가 정상적으로 동작하도록 false 를 반환한다.
        return false;
    }

    int32 AppEntry::run( int32 argc, utf8* pArgv[], const IContentFileSource* pFileSource )
    {
#if defined( SW_PLATFORM_WEB )
        // 세이브 · 설정 자리 — 브라우저에는 사용자 폴더가 없어 부팅이 영속 마운트를 정한다(UserDataPath).
        swMountWebPersistentRoot( kWebPersistentRoot );
        // 로거가 서기 전이라 실패는 치명 보고로 멈춘다. 이 값이 없으면 세이브 자리를 정할 수 없다.
        if ( Process::trySetEnvironment( kUserDataRootVariable, kWebPersistentRoot ) == false )
            FatalFormat::reportFatalError( "AppEntry: 사용자 데이터 루트 변수를 정하지 못했다 - 세이브 자리를 정할 수 없다" );
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        // 데스크톱 · Android 는 플랫폼 층이 사용자 폴더를 안다
#else
    #error "Unsupported platform"
#endif
        unique_ptr<App> app = make_unique<App>(); // 웹의 C 스택은 작다 — 모든 플랫폼이 힙에 둔다(프로세스에 하나라 비용이 없다)
        if ( app->initialize( argc, pArgv, pFileSource ) == false )
        {
            // 종료 코드는 내리기 전에 고른다. 일부만 초기화된 서브시스템도 정해진 순서로 내려야 렌더 스레드 비우기 · 누수 리포트를 건너뛰지 않는다.
            const int32 exitCode = app->getInitFailureExitCode();
            (void)app->shutdown(); // 기동 실패의 코드는 위에서 골랐다
            return exitCode;
        }
        // 루프는 여기서 돈다. Android 는 `android_main`(Host/App/Android)이 이 함수를 부르고, 메시지(ALooper)는 창의 `processMessages` 가 매 틱 비운다.
        // 웹은 프레임 사이를 JSPI 로 멈춰 브라우저가 그린다. `main` 은 promising 호출이라 프레임 안의 GPU 대기(`waitFrameFence`)도 멈출 수 있다.
        if ( app->beginMainLoop() )
        {
            while ( app->updateMainLoop() )
            {
#if defined( SW_PLATFORM_WEB )
                swWebFrameWait();
#endif
            }
        }
        const int32 exitCode = app->finishMainLoop();
#if defined( SW_PLATFORM_WEB )
        app.reset();
        swFlushWebPersistentRoot();        // 앱이 다 내린 뒤(세이브 · 설정 쓰기가 끝난 뒤) 한 번
        emscripten_force_exit( exitCode ); // 오디오 · 소켓이 런타임을 붙들고 있어도 끝난다
#endif
        return exitCode;
    }
} // namespace sw
