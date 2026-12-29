/**
 * @file ServerApp.cpp
 * @brief 전용 서버 실행 파일의 본체와 그 진입(`ServerEntry::run`)입니다. 루프 클래스는 이 TU 안에만 있다 — 밖에 보이는 것은 `ServerEntry` 하나다. 창과 GPU 없이 엔진을 서버 역할로 시작하고, 게임 모듈을 고정 틱으로 돌리고, 종료 요청이 오면 정상 종료합니다.
 * @details App(플레이어 실행 파일)과 따로 둡니다(언리얼의 `<Game>Server` 와 유니티 Dedicated Server 빌드와 같은 구조입니다). 같이 쓰는 것은 `Source/Host/GameHost` 의 것 —
 *          모듈 호스트와 매니페스트 해석, 부팅 열(`HostLaunch`: 호스트 범위 · 엔진 · 게임 호스트 루프 · 호스트 서비스의 순서), 개발 계층(`IDevToolsModule`: 핫 리로드 · 개발 명령 `module.reload` 와
 *          감시 값 `Module.*` 도 따라온다), 표준 입력 명령 채널(`StandardInputCommands` — 종료 낱말 `quit` · `stop`)입니다.
 *
 *          기동 순서는 다음과 같다. 호스트 범위(모듈 라이브러리 창구 · 종료 신호 처리기), 엔진(`EngineSubsystemHost::kServer`, 기동 테이블의 Client 단계를 건너뛴다), 서버 설정,
 *          호스트 서비스(각 서비스 형식의 의존 선언 순서 — 관측, 크래시 묶음, 서버 문맥, 게임 인스턴스(창과 디바이스는 nullptr), 개발 콘솔, 디버그 채널, 표준 입력), 서버 서비스,
 *          "Dedicated server ready" 로그, 고정 틱 루프, 종료 요청, 서버 서비스 멈춤, 호스트 서비스 역순 종료, "Dedicated server shutdown complete" 로그, 엔진 종료, 호스트 범위 종료다.
 *          한 틱은 게임 고정 스텝 하나이며, 델타는 항상 `1 / _tickRateHz` 다. 그래서 서버 시뮬레이션이 실제 시계의 흔들림을 받지 않는다.
 *          다음 틱 마감까지 잠을 자고, 밀리면 `_maxCatchUpTicks` 까지 잠 없이 몰아서 돌고 그 이상은 버린다(경고를 남긴다).
 *
 *          운영 관측을 위해 지표 레지스트리(`server_tick_seconds`, `server_dropped_ticks_total`)와 상태 확인(틱마다 박동하고, 종료 요청이 오면 비우는 중으로 바꾼다)을 항상 가진다.
 *          설정의 `_opsPort` 가 0 이 아니면 운영 HTTP 엔드포인트(`/metrics`, `/healthz`, `/readyz`, 기본 바인드는 `127.0.0.1`)를 연다.
 *          프로세스 지표(`process_resident_memory_bytes`, `server_service_connections`)는 초에 한 번 갱신한다. 관측 전부는 협력 객체 `ServerObservability` 가 든다.
 *          systemd 유닛(`Type=notify`)으로 뜨면 준비됨 · 생존 · 내려감을 `ServiceManagerChannel` 가 알린다.
 *          게임 인스턴스를 만든 뒤 모듈 서브시스템이 공개한 서버 서비스(`IServerService`, 온라인 서비스 호스트)를 범위에서 찾아 시작하고 서버 루프마다 돌린다. 서비스는 지표와 상태
 *          레지스트리를 `IServerService::Context` 로 받는다. 모듈 리로드 때는 서비스가 모듈 내림 알림으로 스스로 내렸다 다시 세우고, 종료 때는 서버가 게임보다 먼저 멈춘다.
 *          Dev 빌드에서는 `-gv_debugChannelPort` · `-gv_debugChannelToken` 으로 디버그 채널(루프백 · 토큰, 개발 명령 원격 실행)을 열고, `-gv_stateHashHistory` 로 틱별 상태 해시를 남긴다.
 *          Dev 빌드에서는 콘솔 명령 `pause`, `resume`, `step [N]` 으로 게임 틱을 멈추고 한 틱씩 돌릴 수 있다. 디버거 없이 중단점처럼 쓰는 기능이며, 네트워크 스레드는 계속 돌아 연결이 유지된다.
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/Log/Logger.h"
#include "Core/Log/Output/ConsoleLogOutput.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/fixed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/FrameClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Frame/EngineFrameHooks.h"
#include "Engine/Base/Module/IDevToolsModule.h"
#include "Engine/Base/Module/IServerDebugControl.h"
#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Diagnostics/Observability/ProcessMetrics.h"
#include "Engine/Diagnostics/Telemetry/CrashReportSubsystem.h"
#include "Engine/Network/Server/IServerService.h"
#include "Engine/Network/Server/OpsHTTPEndpoint.h"
#include "Engine/Network/Server/ServerAdminChannel.h"
#include "Engine/Network/Server/ServerDrain.h"
#include "Engine/Network/Server/ServerObservability.h"
#include "Engine/Network/Server/ServiceHealthRegistry.h"
#include "Engine/Network/Server/ShutdownSignal.h"
#include "Engine/Network/Session/NetConnectSecurity.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Rendering/Graphics/View/FrameViewports.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/GameSelection.h"
#include "Engine/System/Config/Network/ServerConfig.h"
#include "Engine/System/Console/StandardInputCommands.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/System/Module/ModuleCatalog.h"
#include "Engine/System/Module/ModuleLoaderSubsystem.h"
#include "Engine/System/Subsystem/LoggerSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Host/GameHost/GameHostLoop.h"
#include "Host/GameHost/HostLaunch.h"
#include "Host/Server/ServerEntry.h"
#include "Host/Server/ServiceManagerChannel.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/ProcessExitCodes.gen.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /**
     * @class ServerApp
     * @brief 전용 서버 프로세스 하나입니다. `ServerEntry::run` 이 initialize → run → shutdown 을 돌리고 종료 코드를 돌려줍니다.
     */
    class ServerApp
    {
    public:
        ServerApp();
        ~ServerApp();

        ServerApp( const ServerApp& )            = delete;
        ServerApp& operator=( const ServerApp& ) = delete;

        /** @brief 진입(`ServerEntry::run`)이 initialize → run → shutdown 을 돌리며 설정 검사 모드 · 준비 여부를 읽는다. */
        friend struct ServerEntry;

        /** @brief 엔진 · 설정 · 모듈 · 게임을 세웁니다. 헤드리스 작업(서버 팩의 씬 쿠킹)이면 그것으로 끝납니다(`run` 이 바로 돌아온다). */
        [[nodiscard]] bool initialize( int32 argc, utf8* pArgv[] );
        /** @brief 종료 요청까지 고정 틱으로 돕니다. */
        void run();
        /** @brief 만든 역순으로 종료합니다. 일부만 만들어졌어도 됩니다. @return 엔진 · 게임이 청한 종료 코드입니다(`HostLaunch::shutdownEngine`. 요청이 없었으면 `Passed`). */
        [[nodiscard]] ProcessExitCode shutdown();

    private:
        struct Loop; ///< 서버 루프의 단계 함수와 순서 표

        /** @brief 기동 단계 `ModuleLoadStage` 의 호스트 로더입니다. 서버 대상 모듈의 라이브러리를 로드하고 리로드 전 콜백을 겁니다(App::loadModuleLibraries 에 해당합니다). */
        [[nodiscard]] bool loadModuleLibraries();
        [[nodiscard]] bool loadServerConfig();
        /**
         * @brief 환경에 달린 서버 설정 규칙을 서비스를 세우지 않고 봅니다(`--check-config` · 기동이 같은 검사를 지난다). 어긴 규칙마다 오류를 남기고, 하나라도 있으면 false 입니다.
         * @details 운영 포트 바인드 · 토큰, 관리 채널 토큰, 크래시 보고 동의. 파일만으로 정해지는 칸 사이 규칙(주소 · 포트 · 샤드 · 프록시)은 `ServerConfig::validate` 가 읽기에서 먼저 본다.
         *          배포 전에 CI · 배포 묶음 만들기(`Scripts/packaging/server_image.py`)가 돌린다(언리얼 `-run=` 커맨드릿 · 서버 `-validate` 자리).
         */
        [[nodiscard]] static bool validateServerConfig( const ServerConfig& config );
        /** @brief 호스트 서비스(관측 · 크래시 묶음 · 서버 문맥 · 게임 · 표준 입력 · 개발 콘솔 · 디버그 채널)를 `HostLaunch::addDelegateHostSubsystem` 로 더합니다. 이름 · 의존 · 몸통이 한곳에 있다(`ServerApp.cpp`). */
        void addHostServices();
        /** @brief 서버 서비스 연결 수입니다(서비스가 없으면 0). 관측 · 드레인 · 상태가 읽는다. */
        [[nodiscard]] int32 getServiceConnectionCount() const;
        /** @brief 모듈 서브시스템이 공개한 서버 서비스(온라인 서비스 호스트)를 찾아 시작합니다. 없으면 할 일이 없고, 시작에 지면 false 입니다(기동 실패). */
        [[nodiscard]] bool startServerService();
        /**
         * @brief 지난 실행이 남긴 크래시 파일을 묶음 폴더(`Crashes`)로 묶고 지표 `server_crash_reports` 에 남은 묶음 수를 적습니다.
         * @details 클라이언트의 `Telemetry` 기동 단계(동의는 플레이어 설정)를 서버는 돌지 않으므로 여기서 묶습니다. 동의는 `Local`(기계 안에만)입니다.
         *          동의는 서버 설정 `_crashReportConsent`(`local` 기본 · `send` — 묶자마자 보낼 줄에 선다)이고 서버에 묻는 사람이 없어 `ask` 는 오류입니다.
         *          묶음 `crash.txt` 끝에는 크래시 시점의 최근 틱 이력이 들어 있습니다(`ServerFrameHistory::writeCrashTail`). 설정이 틀리면 false 입니다.
         */
        [[nodiscard]] bool collectPreviousCrashes();
        /** @brief 종료 요청이 처음 보였을 때 드레인을 시작합니다. `/readyz` 를 503 으로 바꾸고 접속이 빌 때까지의 기한을 정합니다. */
        void beginDrain( ShutdownCause cause, MonotonicNanoseconds now );
        /** @brief 드레인이 기다리는 것의 수입니다 — 서비스 연결 + 게임 UDP 접속 + 키트의 진행 중인 일(`IServerService::getOpenJobCount`). 0 이면 조용히 내려갈 수 있다. */
        [[nodiscard]] int32 countDrainBlockers() const;
        /** @brief 콘솔 명령 한 줄(종료 낱말은 `StandardInputCommands` 가 먼저 거른다)을 이 스레드(게임 스레드)에서 처리합니다. */
        void executeCommand( string_view command );
        void logStatus() const;

    private:
        /** @brief 밀림 경고를 몇 번에 한 번만 남길지 정합니다. 과부하 서버가 로그 때문에 더 느려지지 않게 하기 위해서입니다. */
        static constexpr uint32 kDroppedTickWarningInterval = 100;
        /** @brief 호스트 서비스 이름입니다. 다른 서비스의 의존 선언이 이 글로 찾는다. */
        static constexpr const utf8* kObservability  = "Observability";
        static constexpr const utf8* kCrashReports   = "CrashReports";
        static constexpr const utf8* kServiceContext = "ServiceContext";
        static constexpr const utf8* kStandardInput  = "StandardInput";
        static constexpr const utf8* kDevConsole     = "DevConsole";
        static constexpr const utf8* kDebugChannel   = "DebugChannel";
        static constexpr const utf8* kShutdownSignal = "ShutdownSignal";

        /**
         * @brief 서버 설정의 크래시 보내기 동의(`_crashReportConsent`)를 읽습니다. 설정 검사와 크래시 묶기가 이 판정 하나를 씁니다.
         * @details 서버에는 "보낼까요?" 를 물을 사람이 없어 `ask` 는 받지 않는다. 모르는 값은 오류를 남기고 false 다(보내지 않는 쪽으로 조용히 바꾸지 않는다).
         */
        [[nodiscard]] static bool readCrashReportConsent( const ServerConfig& config, CrashReportConsent& outConsent )
        {
            if ( CrashReportSubsystem::parseCrashReportConsent( config._crashReportConsent, outConsent ) && outConsent != CrashReportConsent::Ask )
                return true;
            SW_LOG_ERROR_ID( "Server.CheckCrashReportConsent", "Server config _crashReportConsent '%#' must be 'local' or 'send'", config._crashReportConsent.c_str() );
            return false;
        }

        /**
         * @brief 부팅 열입니다 — 호스트 범위 · 개발 계층 · 엔진 · 게임 호스트 루프 · 호스트 서비스의 수명과 순서를 듭니다(App 과 같은 것, `HostLaunch`).
         * @details `shutdown` 에서 호스트 서비스를 먼저 내립니다. `_launch` 는 첫 멤버라 암묵적 파괴에서도 마지막에 정리됩니다.
         *          호스트 범위에는 종료 신호 처리기도 든다 — 엔진 종료가 끝날 때까지 걸려 있어야 한다(Windows 창 닫기 처리기가 `notifyShutdownComplete` 를 기다린다).
         *          게임이 서 있는 동안은 서버 설정(`const ServerConfig`)도 빌려 건다(네트워크 세션이 게임 포트를 찾는다).
         *          서버 서비스는 GameFramework 의 모듈 서브시스템이 소유한다(엔진 범위 아래 그 모듈의 자식 범위). 서버는 찾은 창구(`_pServerService`)만 든다.
         */
        HostLaunch _launch;
        /** @brief 개발 조종(개발 콘솔 · 디버그 채널 · 일시정지/한 걸음)입니다. 호스트 서비스 `DevConsole` · `DebugChannel` 이 세우고 내린다. 배포 서버는 nullptr 이다(`build::kShipping`). */
        unique_ptr<IServerDebugControl> _pDebugControl;
        /** @brief 관리 채널(점검 모드 · 상태 · 정상 종료)입니다. 호스트 서비스 `DebugChannel` 이 세우고 내린다. 모든 구성(Shipping 포함)이다. */
        ServerAdminChannel    _adminChannel;
        StandardInputCommands _console; ///< 표준 입력 명령 채널(설정 `_bConsoleInput` 이 켤 때만 시작한다)
        /** @brief 운영 관측(지표 · 상태 · 운영 HTTP · 프레임 이력 · 틱 사용률)입니다. 호스트 서비스 `Observability` 가 세우고 내린다. */
        ServerObservability               _observability;
        IServerService*                   _pServerService;       ///< 모듈 서브시스템이 공개한 서버 서비스(온라인 서비스 호스트). 시작해서 멈출 때까지 들고, 없으면 nullptr
        string                            _serverConfigPath;     ///< 읽은 서버 설정 파일 경로(서비스가 옆 파일을 찾는다)
        optional<IServerService::Context> _serverServiceContext; ///< 서버 서비스가 `startService` 로 받는 서버 문맥(관측이 선 뒤 서버 문맥 서브시스템이 만든다. 게임 쪽에는 `_pServerConfig` 와 키트 창구만 호스트 범위에 건다)
        ServerKitDirectory                _kitFolder;            ///< 서버 키트 창구. 온라인 조립이 공개 · 거두고(`IServerService::Context::_pKitDirectory`), `IServerKitLocator` 로 호스트 범위에 걸려 게임 모듈 범위가 찾는다
        const ServerConfig*               _pServerConfig;        // ConfigSubsystem 가 소유한다
        ServerDrain                       _drain;                ///< 종료 요청 뒤 접속이 비기를 기다리는 판정(`beginDrain` 이 시작한다)
        ServiceManagerChannel             _serviceManager;       ///< systemd 에 보내는 준비됨 · 생존 · 내려감(`Type=notify` 유닛). 그 밖의 환경에서는 하는 일이 없다
        uint64                            _tickCount;
        MonotonicNanoseconds              _startTime;
        Duration                          _tickInterval;  ///< 한 틱 주기
        Duration                          _statusTickSum; ///< 틱 본문 시간 합
        Duration                          _statusTickMax; ///< 틱 본문 시간 최대
        uint32                            _statusTickSampleCount;
        uint32                            _droppedTickCount; ///< 밀려 버린 틱 수(누적)
        WriteMode                         _configMode;       ///< `--check-config` 면 `CheckOnly` — 설정을 읽고 검사한 뒤 서비스를 세우지 않고 끝낸다
        uint8                             _bReady   : 1;
        [[maybe_unused]] uint8            _reserved : 7;
    };

    /**
     * @struct ServerApp::Loop
     * @brief 서버 루프 한 바퀴가 도는 단계들과 바퀴를 넘겨 쥐는 값입니다. 순서와 할당의 용도는 `runPass` 의 단계 표가 말합니다(`FrameStep`).
     */
    struct ServerApp::Loop
    {
        using Step = FrameStep<Loop>;

        ServerApp&           _server;
        StepSeconds          _tickStep;                   ///< 틱 하나의 고정 델타
        Duration             _maxBehind;                  ///< 이보다 밀리면 밀린 틱을 버린다
        MonotonicNanoseconds _deadline;                   ///< 다음 틱의 마감
        bool                 _bFrameBarrier;              ///< 프레임 장벽(여러 프로세스 실행)이 틱을 연다
        bool                 _bQuit{ false };             ///< 드레인이 끝나 루프를 멈춘다
        bool                 _bSceneOpened{ false };      ///< 이번 틱이 씬을 열었다
        uint64               _sceneGenerationBefore{ 0 }; ///< 틱 앞의 씬 세대
        MonotonicNanoseconds _tickStart{};
        Duration             _tickTime{}; ///< 이번 틱의 본문 시간

        void runPass();

    private:
        void         pollCommands();
        GameStepFlow updateDrain();
        void         updateServerService();
        void         updateObservability();
        GameStepFlow holdTick();
        GameStepFlow waitFrameBarrier();
        void         beginTick();
        void         updateGame();
        void         updateModuleReload();
        void         updateEngine();
        void         finishTick();
        void         waitNextTick();
    };

    namespace
    {
        /** @brief 클라이언트 산출물에 없어야 할 표식(`BuildTargetImageTest`)입니다. 서버 실행 파일 자신도 서버 전용입니다. */
        constexpr utf8 kArrServerImageMarker[] = "sw-server-only-module:Server";

        /** @brief 링커가 표식 문자열을 버리지 못하게 정적 초기화에서 한 번 읽습니다(서버 전용 모듈의 생성 표식과 같은 방식입니다). */
        struct ServerImageMarker
        {
            ServerImageMarker()
            {
                const volatile utf8* pMarker = kArrServerImageMarker;
                (void)pMarker[0];
            }
        };
        const ServerImageMarker s_serverImageMarker{};

        /** @brief 서버 인자(`ServerArgumentList.xxx`)를 명령줄 표에 올립니다. 읽는 코드와 같은 이미지에 있어 링커가 버리지 않는다. */
        const CommandLineOptionAutoRegister s_arrArgumentAutoRegister[] = {
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) CommandLineOptionAutoRegister{ ServerArguments::k##name, valueSample },
#include "Host/Server/ServerArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
        };
    } // namespace

    /**
     * @brief 호스트 서비스를 더합니다. 세우는 순서는 서비스마다 적은 의존이 정하고, 내리는 것은 `shutdown` 의 역순 한 줄이다.
     * @details 게임 인스턴스(창과 디바이스는 없다)는 서버 문맥 뒤에 선다. 게임과 키트가 기동하며 서버 지표 · 상태 레지스트리에 자기 것을 올리고 게임 포트 소켓을 묶기 때문이다.
     *          접속은 아직 받지 않는다. `initialize` 가 서버 서비스를 세운 뒤 `NetSessionSubsystem::startListening` 을 부른다.
     */
    void ServerApp::addHostServices()
    {
        static constexpr const utf8* kArrAfterObservability[]  = { kObservability };
        static constexpr const utf8* kArrAfterServiceContext[] = { kServiceContext };
        static constexpr const utf8* kArrAfterGame[]           = { HostLaunch::kGameHostSubsystemName };
        static constexpr const utf8* kArrAfterDevConsole[]     = { kDevConsole };

        // 지표 · 상태 레지스트리 · 운영 HTTP · 프로세스 지표.
        _launch.addDelegateHostSubsystem(
            kObservability, {}, [this]
        { return _observability.initialize( *_pServerConfig, _startTime ); },
            // 운영 엔드포인트는 게임을 내리는 동안에도 비우는 중(/readyz 503)을 알리다가 마지막에 닫는다. 로그를 남기므로 엔진(로거)보다 먼저 닫는다.
            [this]
        { _observability.shutdown(); } );
        // 지난 실행의 크래시를 묶어 지표로 낸다(남은 묶음 수를 지표로 내므로 관측 뒤).
        _launch.addDelegateHostSubsystem(
            kCrashReports, kArrAfterObservability, [this]
        { return collectPreviousCrashes(); },
            []
        { engine::EngineScopeUtil::getSubsystem<CrashReportSubsystem>().shutdown(); } ); // 묶을 폴더가 없어 초기화하지 않았어도 된다
        // 서버 문맥을 호스트 범위에 빌려 건다. 문맥이 지표 · 상태 레지스트리를 빌려주므로 관측 뒤, 게임 · 키트가 기동하며 찾으므로 게임 앞.
        _launch.addDelegateHostSubsystem(
            kServiceContext, kArrAfterObservability, [this]
        {
            MetricRegistry&          metricRegistry = *_observability.getMetricRegistry(); // 관측 뒤에 선다(의존 선언)
            IServerService::Context& context        = _serverServiceContext.emplace( metricRegistry );
            context._serverConfigPath               = _serverConfigPath;
            context._pServerConfig                  = _pServerConfig;
            context._pHealthRegistry                = _observability.getHealthRegistry();
            context._pKitDirectory                  = &_kitFolder;
            // 게임 쪽(네트워크 세션)에는 공유 형식인 설정과 지표 레지스트리만 건다. 서버 서비스 문맥은 `Engine/Network/Server/` 형식이라 클라이언트와 함께 짓는 코드가 알면 안 된다.
            engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().linkMetricRegistry( metricRegistry ); // 게임이 포트를 열 때 샤드별 지표를 올린다
            // 키트 창구는 게임 모듈 범위에도 걸린다(`GameHostLoop::fillModuleSubsystemScope`). 게임 서버 코드가 백필 같은 키트 인터페이스를 찾는다.
            // 설정은 `engine::EngineScopeUtil::findSubsystem<const ServerConfig>()` 로 찾는다.
            return _launch.getHostScope().registerBorrowed( _pServerConfig ) && _launch.getHostScope().registerBorrowed<IServerKitLocator>( &_kitFolder );
        }, [this]
        {
            _launch.getHostScope().unregisterBorrowed<const ServerConfig>(); // 게임과 모듈이 내려간 뒤, 레지스트리를 지우기 전
            _launch.getHostScope().unregisterBorrowed<IServerKitLocator>();
            // 세션은 엔진 종료에 닫힌다(관측보다 늦다). 지운 레지스트리에 쓰지 않게 여기서 푼다.
            engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().unlinkMetricRegistry();
        } );
        _launch.addGameHostSubsystem( nullptr, kArrAfterServiceContext );
        // 표준 입력 명령 채널.
        _launch.addDelegateHostSubsystem(
            kStandardInput, {}, [this]
        {
            if ( _pServerConfig->_bConsoleInput )
                _console.start();
            return true;
        }, [this]
        { _console.stop(); } ); // 읽기 스레드를 멈추고, 줄 버퍼도 엔진 종료의 누수 보고 전에 해제한다
        // 개발 콘솔(명령 처리기). 명령이 게임이 올린 개발 명령 · 변수를 부르므로 게임 뒤에 서고 게임보다 먼저 내려간다.
        _launch.addDelegateHostSubsystem(
            kDevConsole, kArrAfterGame, [this]
        {
            if ( _pDebugControl != nullptr )
                _pDebugControl->startConsole();
            return true;
        }, [this]
        {
            if ( _pDebugControl != nullptr )
                _pDebugControl->stopConsole();
        } );
        // 원격 개발 명령 채널(개발 구성)과 관리 채널. 원격 줄을 개발 콘솔로 돌리므로 콘솔 뒤.
        _launch.addDelegateHostSubsystem(
            kDebugChannel, kArrAfterDevConsole, [this]
        {
            if ( _pDebugControl != nullptr && _pDebugControl->startChannel() == false )
                return false;
            // 관리 채널은 Shipping 도 여는 길이다(기본 꺼짐, 켜면 토큰 필수). 상태는 서버 루프가 답한다.
            return _adminChannel.start( *_pServerConfig, *_observability.getHealthRegistry(), SW_DELEGATE_LAMBDA( ServerAdminChannel::StatusDelegate, [this]()
            { return ServerAdminChannel::Status{ _tickCount, getServiceConnectionCount(), _drain.isActive() }; } ) );
        }, [this]
        {
            if ( _pDebugControl != nullptr )
                _pDebugControl->stopChannel();
            _adminChannel.stop();
        } );
    }

    ServerApp::ServerApp()
        : _launch{}
        , _pDebugControl{ nullptr }
        , _console{}
        , _observability{}
        , _pServerService{ nullptr }
        , _serverConfigPath{}
        , _serverServiceContext{}
        , _kitFolder{}
        , _pServerConfig{ nullptr }
        , _drain{}
        , _serviceManager{}
        , _tickCount{ 0 }
        , _startTime{}
        , _tickInterval{}
        , _statusTickSum{}
        , _statusTickMax{}
        , _statusTickSampleCount{ 0 }
        , _droppedTickCount{ 0 }
        , _configMode{ WriteMode::Apply }
        , _bReady{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ServerApp::~ServerApp() = default;

    bool ServerApp::initialize( int32 argc, utf8* pArgv[] )
    {
        _startTime = MonotonicClock::now();
        // 호스트 범위를 먼저 세운다 — 엔진 범위의 부모다. 엔진의 `ModuleLoadStage` 단계가 여기서 모듈 라이브러리 창구를 찾아 서버 대상 모듈을 올린다(`loadModuleLibraries`).
        // 종료 신호 처리기도 이 범위에 둔다 — 엔진 종료가 끝날 때까지 걸려 있어야 하고, 기동 중에 온 신호는 깃발로 남아 루프 첫 바퀴가 정상 종료한다.
        // 걸지 못해도 서버는 선다(표준 입력 `quit` 로 끝낸다). 로거가 서기 전이라 낮은 층 보고로 알린다. 형식 하나에 인스턴스가 여럿인 서비스라 형식으로 찾게 하지 않는다(`add`).
        {
            const ScopedMemoryTag memoryScope{ DelegateSubsystem::kSubsystemMemoryTag };
            (void)_launch.getHostScope().add( make_unique<DelegateSubsystem>(
                kShutdownSignal, DelegateSubsystem::kSubsystemMemoryTag, span<const utf8* const>{}, SW_DELEGATE_LAMBDA( DelegateSubsystem::StartDelegate, []()
            {
                if ( ShutdownSignal::install() == false )
                    SW_LOW_LEVEL_WARNING( "Shutdown signal handlers are not installed - stop the server with the 'quit' console command" );
                return true;
            } ),
                SW_DELEGATE_LAMBDA( DelegateSubsystem::StopDelegate, []()
            { ShutdownSignal::uninstall(); } ) ) );
        }
        // 개발 계층(핫 리로드 · 개발 도구 · 개발 조종)은 DevTools.dll 이 구현한다 — GameHost 는 DevTools 를 보지 않아 호스트가 만들어 넘긴다. 배포는 짓지 않는다.
        unique_ptr<IDevToolsModule> pDevToolsModule;
        if constexpr ( build::kShipping == false )
        {
            pDevToolsModule = createDevToolsModule();
            _pDebugControl  = pDevToolsModule->createServerDebugControl( SW_DELEGATE_LAMBDA( ServerTickCountDelegate, [this]()
            { return _tickCount; } ) );
        }
        if ( _launch.initializeHostScope( SW_DELEGATE_METHOD( ModuleTypeLoaderDelegate, &ServerApp::loadModuleLibraries, this ), "ServerApp", std::move( pDevToolsModule ) ) == false )
            return false;
        // 헤드리스 작업(서버 팩의 씬 쿠킹)은 엔진 기동 안에서 끝났다. 실패는 종료 코드로 알린다. 빌드(CookAssets 타깃) · `build_package.py` 가 이 코드를 본다.
        const HostLaunch::EngineStart engineStart = _launch.initializeEngine( argc, pArgv, EngineSubsystemHost::kServer );
        if ( engineStart != HostLaunch::EngineStart::Ready )
            return engineStart == HostLaunch::EngineStart::Headless;

        if ( loadServerConfig() == false )
            return false;
        const bool bConfigValid = validateServerConfig( *_pServerConfig );
        if ( bConfigValid == false || _configMode == WriteMode::CheckOnly )
            return bConfigValid; // 검사만이면 여기서 끝난다(서비스 · 포트를 열지 않는다)
        if ( _serviceManager.initialize() == false )
            return false;
        _tickInterval = Duration::fromSeconds( 1 ) / static_cast<int64>( _pServerConfig->_tickRateHz );
        // 호스트 서브시스템(관측 · 크래시 묶음 · 서버 문맥 · 게임 · 개발 콘솔 · 디버그 채널 · 표준 입력)을 의존 순서로 세운다. 순서는 각 서비스 형식의 의존 선언이 정하고,
        // 내리는 것은 `shutdown` 의 역순 한 줄이다.
        addHostServices();
        if ( _launch.startHostSubsystems() == false )
            return false;
        // 서버 서비스는 모듈 서브시스템이 들고 있다. 게임 뒤에 시작해 서비스가 게임이 정한 상태를 보게 하고, `shutdown` 이 호스트 서브시스템보다 먼저 멈춘다.
        if ( startServerService() == false )
            return false;
        // 게임 포트는 키트가 인증기와 점검 표를 세운 뒤에야 접속을 받는다. 언리얼도 GameMode(PreLogin 판정)를 세운 뒤 UWorld::Listen 으로 넷 드라이버를 연다.
        // 티켓 포트에 인증기가 묶이지 않았으면 `startListening` 이 거절하고 서버는 뜨지 않는다(모든 접속을 거절하는 서버가 된다).
        NetSessionSubsystem& netSession = engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>();
        if ( netSession.isListenPending() && netSession.startListening() == false )
            return false;

        // 접속을 받기 시작한 뒤에 알린다 — 이 유닛을 기다리는 유닛(`After=`)이 닫힌 포트를 보지 않는다.
        if ( _serviceManager.notifyReady() == false )
            return false;
        _bReady = SW_TRUE;
        _observability.beginLoadWindow( MonotonicClock::now() );
        // 여기부터 모든 줄에 `[tick=N]`이 붙는다. N 은 끝낸 틱 수이며, 지금 도는 틱의 0 기준 번호다. 멀티 프로세스 재생의 Output Log 가 서버 줄을 틱 기준으로 맞춰 본다.
        Logger::setClockNumber( LogClock::Tick, _tickCount );
        SW_LOG_INFO_ID( "Server.DedicatedServerReadyTarget", "Dedicated server ready - target %#, %# Hz, game port %#, service port %#, startup %# ms", build::kTargetName, _pServerConfig->_tickRateHz,
                        _pServerConfig->_gamePort, _pServerConfig->_servicePort, ( MonotonicClock::now() - _startTime ).toMilliseconds() );
        return true;
    }

    bool ServerApp::loadModuleLibraries()
    {
        // 전용 서버는 Server 대상 모듈만 로드한다. Game 빌드에서도 에디터와 RHI 모듈을 로드하지 않는다. 핫 리로드 컨트롤러(App 과 같은 것)가 매니페스트를 해석하고
        // 매니저를 만들어 자신을 호스트 범위에 걸며, 매니저 종료를 "씬은 사라졌고 서비스는 아직 있는" 구간의 훅에 건다(배포는 정적 링크라 아무것도 하지 않는다).
        return _launch.loadModuleLibraries( static_cast<uint8>( ModuleTarget::Server ), HostType::Runtime );
    }

    bool ServerApp::loadServerConfig()
    {
        ConfigSubsystem*   pConfigManager = _launch.getEngine().getConfigSubsystem();
        const CommandLine* pCommandLine   = _launch.getEngine().getCommandLine();
        string             path           = GameSelection::getServerConfigPath();
        if ( pCommandLine != nullptr )
        {
            string overridePath;
            if ( pCommandLine->readText( ServerArguments::kServerConfig, overridePath ) )
                path = overridePath;
            bool bCheckOnly = false;
            pCommandLine->overrideIfGiven( ServerArguments::kCheckConfig, bCheckOnly );
            _configMode = bCheckOnly ? WriteMode::CheckOnly : WriteMode::Apply;
        }
        if ( pConfigManager == nullptr )
            return false;
        // 모든 구성이 디스크에서 읽는다. 운영자가 고치는 파일이므로 베이크하지 않는다. 파일이 없으면 서버를 시작하지 않는다.
        // 기본 포트로 조용히 뜬 서버는 틀린 DB 와 캐시에 붙는 서버이기 때문이다(Dev 도 같다).
        _serverConfigPath = path;
        _pServerConfig    = pConfigManager->loadHostConfig<ServerConfig>( ConfigSource::makeFromDisk( path ) );
        if ( _pServerConfig == nullptr )
        {
            SW_LOG_ERROR_ID( "Server.ServerConfigCouldNot", "Server config '%#' could not be read - pass -server-config=<path>", path.c_str() );
            return false;
        }
        if ( _pServerConfig->_bJSONLogs )
        {
            // 로거는 엔진 기동에서 이미 섰다. 설정을 읽은 지금부터 줄이 JSON 한 줄로 나간다(콘솔 장치는 꺼진다). 켰는데 못 켜면 수집기가 못 읽는 줄을 내는 서버가 되므로 기동을 멈춘다.
            LoggerSubsystem* const pLogger = engine::EngineScopeUtil::findSubsystem<LoggerSubsystem>();
            if ( pLogger == nullptr || pLogger->enableJSONLinesOutput() == false )
            {
                SW_LOG_ERROR_ID( "Server.ServerConfigBJSONLogsBut", "Server config _bJSONLogs is on but the log backend could not add the JSON lines output" );
                return false;
            }
        }
        SW_LOG_INFO_ID( "Server.ServerConfig", "Server config: %#", path.c_str() );
        return true;
    }

    bool ServerApp::validateServerConfig( const ServerConfig& config )
    {
        bool                bValid = true;
        OpsHTTPEndpointDesc opsSettings;
        if ( config._opsPort > 0 && ServerObservability::readOpsSettings( config, opsSettings ) == false )
            bValid = false;
        SecretText adminToken;
        if ( ServerAdminChannel::readToken( config, adminToken ) == false )
            bValid = false;
        CrashReportConsent consent = CrashReportConsent::Local;
        if ( readCrashReportConsent( config, consent ) == false )
            bValid = false;
        SW_LOG_INFO_ID( "Server.CheckConfigResult", "Server config check: %#", bValid ? "ok" : "invalid" );
        return bValid;
    }

    bool ServerApp::startServerService()
    {
        // 서비스를 공개하는 모듈(GameFramework)은 리로드하지 않는 공용 모듈이라 찾은 창구는 엔진 종료까지 산다.
        IServerService* const pService = engine::EngineScopeUtil::findSubsystem<IServerService>();
        if ( pService == nullptr )
        {
            if ( _pServerConfig->_bOnlineServices == false )
                return true; // 온라인을 쓰지 않는 서버다
            SW_LOG_ERROR_ID( "Server.ServerServiceMissing", "Server config _bOnlineServices is on but this server has no server service (GameFramework's online server subsystem is not built in)" );
            return false;
        }
        const expected<void> started = pService->startService( *_serverServiceContext ); // 서버 문맥 서브시스템이 서비스 시작 전에 만든다
        if ( started.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Server.ServerServiceFailedStart", "Server service failed to start: %#", started.error() );
            return false;
        }
        _pServerService = pService;
        return true;
    }

    bool ServerApp::collectPreviousCrashes()
    {
        const AbsolutePath crashFolder = engine::EngineScopeUtil::getSubsystem<CrashHandler>().getReportFolder();
        if ( crashFolder.empty() || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return true;
        CrashReportSubsystem& crashReports  = engine::EngineScopeUtil::getSubsystem<CrashReportSubsystem>();
        const AbsolutePath    reportsFolder = crashFolder.getParent().join( constant::path::kCrashesFolder );
        crashReports.initialize( crashFolder, reportsFolder, Process::getSessionID() );
        // 서버의 보내기 동의는 플레이어 설정이 아니라 운영 설정(`ServerConfig::_crashReportConsent`)의 몫이다 — 기본은 기계 안에만(`local`).
        CrashReportConsent consent{ CrashReportConsent::Local };
        if ( readCrashReportConsent( *_pServerConfig, consent ) == false )
            return false;
        crashReports.setConsent( consent );
        const uint32                          newCount = crashReports.collectNewCrashes();
        vector<CrashReportSubsystem::Summary> listReport;
        crashReports.collectReports( listReport );
        // 지난 실행의 크래시를 묶는 것은 이번 실행의 이상이 아니라 정리다 — 클라이언트(CrashReportStartupSubsystem)와 같이 정보로 남긴다. 크래시 자체는 그 실행이 이미
        // 오류로 남겼다. 경고로 두면 같은 바이너리 폴더(Bin/Logs)를 쓰는 앞선 실행의 잔재가 이번 실행의 판정(시나리오의 처리 안 된 경고)을 바꾼다.
        if ( newCount > 0 )
            SW_LOG_INFO_ID( "Server.BundledCrashReportPrevious", "Bundled %# crash report(s) from previous runs into '%#' (%# kept)", newCount, reportsFolder.c_str(), static_cast<uint32>( listReport.size() ) );
        MetricGauge* pCrashGauge = _observability.getMetricRegistry()->registerGauge( "server_crash_reports", "Crash report bundles kept on this machine (previous runs that crashed)" );
        if ( pCrashGauge != nullptr )
            pCrashGauge->set( static_cast<float64>( listReport.size() ) );
        return true;
    }

    int32 ServerApp::getServiceConnectionCount() const
    {
        return _pServerService != nullptr ? _pServerService->getConnectionCount() : 0;
    }

    int32 ServerApp::countDrainBlockers() const
    {
        // 서비스 연결(로그인 · 채팅 …) + 게임 UDP 접속(복제 키트의 플레이어, 끊김 처리가 아직 돌지 않은 것까지) + 키트가 끝내야 하는 진행 중인 일(매치 · 거래). 셋이 모두 0 이어야 조용히 내려갈 수 있다.
        const int32                serviceConnections = getServiceConnectionCount();
        const int32                openJob            = _pServerService != nullptr ? _pServerService->getOpenJobCount() : 0;
        const NetSessionSubsystem* pNetSession        = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<NetSessionSubsystem>() : nullptr;
        const bool                 bListening         = pNetSession != nullptr && pNetSession->isListening();
        const int32                gameConnections    = bListening ? pNetSession->getUnfinishedConnectionCount() : 0;
        return serviceConnections + gameConnections + openJob;
    }

    void ServerApp::beginDrain( ShutdownCause cause, MonotonicNanoseconds now )
    {
        _observability.getHealthRegistry()->setDraining( true ); // /readyz 는 503 을 반환한다. 부하 분산기가 새 접속을 끊는다(종료하는 동안에도 /healthz 는 살아 있다).
        _serviceManager.notifyStopping();
        const Duration wait = _drain.begin( cause, _pServerConfig->_drainWait, now );
        // 키트에 종료를 알리고(진행 중인 일 마무리) 게임 접속자에게 끊김 사유를 보낸다. 기다리지 않는 종료(콘솔 · Ctrl+C)는 사유 패킷이 나가기 전에 내려갈 수 있어 최선만 다한다.
        ServerShutdownNotification notification;
        notification._cause        = cause;
        notification._graceSeconds = static_cast<uint32>( wait.toSeconds() ); // 와이어 칸은 정수 초
        if ( _pServerService != nullptr )
            _pServerService->beginShutdown( notification );
        NetSessionSubsystem* const pNetSession = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<NetSessionSubsystem>() : nullptr;
        if ( pNetSession != nullptr && pNetSession->isListening() )
            pNetSession->sendShutdownNotification( NetShutdownNotification{ ServerDrain::shouldWaitFor( cause ) ? NetShutdownReason::ServerRestart : NetShutdownReason::ServerStopped, notification._graceSeconds } );
        if ( wait > Duration::zero() )
        {
            SW_LOG_INFO_ID( "Server.DrainingWaitingUpConnections", "Draining: waiting up to %# s for %# connections / open jobs to finish (%#)", notification._graceSeconds, countDrainBlockers(),
                            EnumNameCache::getEnumName( cause ) );
        }
    }

    void ServerApp::run()
    {
        if ( _bReady == SW_FALSE )
            return;
        const StepSeconds tickStep{ 1.0f / static_cast<float32>( _pServerConfig->_tickRateHz ) };
        const Duration    maxBehind = _tickInterval * static_cast<int64>( _pServerConfig->_maxCatchUpTicks );
        // 프레임 장벽(여러 프로세스 실행, 개발 도구가 건다)이 있으면 틱 하나가 고정 시간 하나이고, 벽시계 마감 대신 장벽이 틱을 연다.
        const bool bFrameBarrier = DeterministicRunUtil::getRunPolicy().getFrameBarrier() != nullptr;
        if ( bFrameBarrier )
        {
            DeterministicRunSubsystem& deterministicRun = engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>();
            DeterministicRunPolicy     policy           = deterministicRun.getPolicy();
            policy.setFixedFrameDelta( _tickInterval );
            deterministicRun.setPolicy( policy );
        }
        Loop loop{ *this, tickStep, maxBehind, MonotonicClock::now(), bFrameBarrier };
        while ( loop._bQuit == false )
        {
            loop.runPass();
        }
    }

    void ServerApp::Loop::runPass()
    {
        // `updateGame` 앞뒤가 App 의 한 프레임에서 창, 에디터, 사용자 설정, 백엔드 교체를 뺀 것이다.
        static constexpr Step kArrStep[] = {
            Step::of<MemoryTag::EngineMisc>( &Loop::pollCommands ),
            Step::of<MemoryTag::EngineMisc>( &Loop::updateDrain ),
            Step::of<MemoryTag::Game>( &Loop::updateServerService ),
            Step::of<MemoryTag::EngineMisc>( &Loop::updateObservability ),
            Step::of<MemoryTag::EngineMisc>( &Loop::holdTick ),
            Step::of<MemoryTag::EngineMisc>( &Loop::waitFrameBarrier ),
            Step::of<MemoryTag::EngineMisc>( &Loop::beginTick ),
            Step::of<MemoryTag::Game>( &Loop::updateGame ),
            Step::of<MemoryTag::EngineMisc>( &Loop::updateModuleReload ),
            Step::of<MemoryTag::EngineMisc>( &Loop::updateEngine ),
            Step::of<MemoryTag::EngineMisc>( &Loop::finishTick ),
            Step::of<MemoryTag::EngineMisc>( &Loop::waitNextTick ),
        };
        (void)Step::run( *this, kArrStep );
    }

    void ServerApp::Loop::pollCommands()
    {
        if ( _server._console.poll( SW_DELEGATE_METHOD( StandardInputCommandDelegate, &ServerApp::executeCommand, &_server ) ) )
            ShutdownSignal::request( ShutdownCause::ConsoleCommand );
        if ( _server._pDebugControl != nullptr )
            _server._pDebugControl->poll(); // 일시정지 중에도 돈다 - 멈춘 상태의 값을 읽는 것이 쓰임이다
        _server._adminChannel.poll();
        _server._serviceManager.updateWatchdog( MonotonicClock::now() ); // 일시정지 · 드레인 · 장벽 대기 중에도 루프가 도는 동안은 살아 있다
    }

    GameStepFlow ServerApp::Loop::updateDrain()
    {
        const ShutdownCause cause = ShutdownSignal::getRequestedCause();
        if ( cause == ShutdownCause::None && _server._launch.getEngine().isQuitRequested() == false )
            return GameStepFlow::Continue;
        const MonotonicNanoseconds now = DeterministicRunUtil::getRunClock().now(); // 드레인 기한은 게임이 끝나기를 기다린다 — 틱과 같은 시계로 잰다
        if ( _server._drain.isActive() == false )
            _server.beginDrain( cause, now ); // 처음 본 순간 /readyz 를 503 으로 바꾸고 기한을 정한다
        // 접속이 남았고 기한 전이면 틱을 계속 돌려 진행 중인 매치 · 거래가 끝나게 한다(아래의 일반 틱 경로).
        if ( _server._drain.isFinished( now, _server.countDrainBlockers() ) == false )
            return GameStepFlow::Continue;
        SW_LOG_INFO_ID( "Server.DedicatedServerShutdownRequested", "Dedicated server shutdown requested (%#) after %# ticks", EnumNameCache::getEnumName( cause ), _server._tickCount );
        _bQuit = true;
        return GameStepFlow::EndFrame;
    }

    void ServerApp::Loop::updateServerService()
    {
        // 서버 서비스는 게임 틱과 따로 돈다. 일시정지(Dev `pause`) 중에도 로그인이나 채팅 요청은 처리한다. 모듈 리로드 뒤 다시 세우는 것도 이 갱신이 한다.
        if ( _server._pServerService != nullptr )
            _server._pServerService->update( DeterministicRunUtil::nowUnixMilliseconds() );
    }

    void ServerApp::Loop::updateObservability()
    {
        _server._observability.updateEverySecond( MonotonicClock::now(), _server.getServiceConnectionCount() );
    }

    GameStepFlow ServerApp::Loop::holdTick()
    {
        if ( _server._pDebugControl == nullptr || _server._pDebugControl->isHoldingTick() == false )
            return GameStepFlow::Continue;
        // 일시정지에서는 게임 틱만 멈춘다. 서버는 살아 있으므로 상태 확인 박동은 계속 보내(감시자가 재시작하지 않게 한다). 재개할 때 밀린 틱을 몰아서 돌지 않게 마감을 지금으로 바꾼다.
        _server._observability.markAlive( MonotonicClock::now() );
        MonotonicClock::sleep( _server._tickInterval );
        _deadline = MonotonicClock::now();
        return GameStepFlow::EndFrame;
    }

    GameStepFlow ServerApp::Loop::waitFrameBarrier()
    {
        if ( _bFrameBarrier == false )
            return GameStepFlow::Continue;
        engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().pollTransport();
        if ( engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().advanceFrameClock() )
            return GameStepFlow::Continue;
        _server._observability.markAlive( MonotonicClock::now() ); // 남을 기다리는 중이다 — 위의 콘솔 · 서비스 갱신은 계속 돈다
        return GameStepFlow::EndFrame;
    }

    void ServerApp::Loop::beginTick()
    {
        // 씬을 연 틱은 세대(`applyScene` 이 활성화마다 올린다)로 안다. 활성 씬 포인터 비교는 옛 씬이 풀린 자리에 새 씬이 앉으면 놓친다.
        _sceneGenerationBefore = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getSceneGeneration();
        _tickStart             = MonotonicClock::now();
        _server._launch.getEngine().beginFrame( GameSeconds{ _tickStep }, RealSeconds{ _tickStep.count() } ); // 서버에는 시간 배율이 없다 — 틱 하나가 실제 경과다.
        _server._launch.getHostLoop()->beginFrame();
    }

    void ServerApp::Loop::updateGame()
    {
        _server._launch.getHostLoop()->updateGameFrame( _tickStep, 1, GameSeconds{ _tickStep } ); // 한 틱은 고정 스텝 하나다
    }

    void ServerApp::Loop::updateModuleReload()
    {
        _server._launch.updateModuleReload();
    }

    void ServerApp::Loop::updateEngine()
    {
        const ModuleFrameState& frameState = _server._launch.getHostLoop()->getFrameState();
        _server._launch.getEngine().update( GameSeconds{ _tickStep }, FrameViewports{}, ViewCameraProviderDelegate{}, frameState._bTickScene == SW_TRUE ? SceneTick::Run : SceneTick::Pause );
        _server._launch.getEngine().endFrame();
    }

    void ServerApp::Loop::finishTick()
    {
        _tickTime     = MonotonicClock::now() - _tickStart;
        _bSceneOpened = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getSceneGeneration() != _sceneGenerationBefore;
        _server._statusTickSum += _tickTime;
        _server._statusTickMax = _tickTime > _server._statusTickMax ? _tickTime : _server._statusTickMax;
        ++_server._statusTickSampleCount;
        ++_server._tickCount;
        // 끝낸 틱 번호는 세션 하나로 들어간다. 로그의 틱 시계 · 상태 해시 이력(`-gv_stateHashHistory=N`, 배포에는 없다) · 클라이언트에 보내는 번호가 그 한 값을 읽는다.
        engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().finishServerTick( _server._tickCount );
        // 틱 지표 · 상태 박동 · 프레임 이력 · 느린 틱 덤프 · 사용률 창은 관측이 든다.
        _server._observability.recordTick( _tickTime, _server._tickCount, _server.getServiceConnectionCount(), _server._droppedTickCount, MonotonicClock::now() );
        if ( _server._pDebugControl != nullptr )
            _server._pDebugControl->onTickFinished(); // 틱 상한 종료(`-gv_serverExitAfterTicks`)도 개발 조종이 건다
    }

    void ServerApp::Loop::waitNextTick()
    {
        if ( _bFrameBarrier )
            return; // 따라잡기 · 잠들기가 없다 — 다음 틱은 장벽이 연다

        _deadline += _server._tickInterval;
        const MonotonicNanoseconds now = MonotonicClock::now();
        if ( _bSceneOpened )
        {
            // 씬을 연 틱은 월드를 세운 시간(오브젝트 시작 · 내비메시)을 안는다 — 게임이 밀린 것이 아니라 그 월드의 시계가 지금 시작한 것이다(언리얼은 `LoadMap` 뒤 첫 델타를 버린다). 첫 씬과 씬 이동이 같은 길이다.
            SW_LOG_INFO_ID( "Server.SceneOpened", "Scene opened in %# us - ticks count from here", _tickTime.toMicroseconds() );
            _deadline = now;
        }
        else if ( now - _deadline > _maxBehind )
        {
            // 따라잡을 수 없을 만큼 밀렸다. 밀린 시간을 버리고 지금부터 다시 센다(몰아서 돌다가 다음 틱을 또 밀지 않게 한다).
            // NOLINTNEXTLINE(clang-analyzer-core.DivideZero): 틱 주기는 `initialize` 가 `_tickRateHz`(PROPERTY Min = 1, Max = 240)로 정해 0 이 아니다
            const uint32 dropped      = static_cast<uint32>( ( now - _deadline ).toNanoseconds() / _server._tickInterval.toNanoseconds() );
            const uint32 droppedTotal = _server._droppedTickCount + dropped;
            if ( _server._droppedTickCount == 0 || _server._droppedTickCount / kDroppedTickWarningInterval != droppedTotal / kDroppedTickWarningInterval )
                SW_LOG_WARNING_ID( "Server.ServerBehindDroppedTicks", "Server is behind: dropped %# ticks (total %#), last tick %# us", dropped, droppedTotal, _tickTime.toMicroseconds() );
            _server._droppedTickCount = droppedTotal;
            _server._observability.addDroppedTicks( dropped );
            _deadline = now;
        }
        else if ( _deadline > now )
        {
            MonotonicClock::sleepUntil( _deadline );
        }
    }

    void ServerApp::executeCommand( string_view command )
    {
        if ( command == "status" )
        {
            logStatus();
            return;
        }
        if ( command == "help" )
        {
            SW_LOG_INFO_ID( "Server.ServerCommandsQuitStop", "Server commands: quit | stop | status | help%#", _pDebugControl != nullptr ? _pDebugControl->getHelpSuffix() : "" );
            return;
        }
        // Dev 는 일시정지 명령과 개발 콘솔의 명령(개발 명령과 gv_* 전역 변수)도 받는다. Shipping 서버는 위의 네 가지만 받는다.
        if ( _pDebugControl != nullptr && _pDebugControl->executeCommand( command ) )
            return;
        SW_LOG_WARNING_ID( "Server.UnknownServerCommandType", "Unknown server command '%#' - type help", string( command ).c_str() );
    }

    void ServerApp::logStatus() const
    {
        const int64 uptimeSeconds   = ( MonotonicClock::now() - _startTime ).toMilliseconds() / constant::time::kMillisecondsPerSecond;
        const int64 averageMicro    = _statusTickSampleCount > 0 ? ( _statusTickSum / _statusTickSampleCount ).toMicroseconds() : 0;
        const int32 serviceCount    = _pServerService != nullptr && _pServerService->isServiceRunning() ? 1 : 0;
        const int32 connectionCount = getServiceConnectionCount();
        uint64      residentBytes   = 0;
        uint64      peakBytes       = 0;
        (void)ProcessMetrics::tryGetResidentBytes( residentBytes, peakBytes ); // 답하지 못하면 0 을 적는다
        SW_LOG_INFO_ID( "Server.DedicatedServerStatusUptime", "Dedicated server status - uptime %# s, tick %#%#, tick time avg %# us / max %# us (budget %# us), dropped ticks %#, services %# (connections %#), "
                                                              "resident %# MiB",
                        uptimeSeconds, _tickCount, ( _pDebugControl != nullptr && _pDebugControl->isPaused() ) ? " (paused)" : "", averageMicro, _statusTickMax.toMicroseconds(), _tickInterval.toMicroseconds(),
                        _droppedTickCount, serviceCount, connectionCount, residentBytes / static_cast<uint64>( constant::memory::kBytesPerMegabyte ) );
    }

    ProcessExitCode ServerApp::shutdown()
    {
        // 서버 서비스는 호스트 서브시스템이 빌려준 문맥(관측 · 키트 창구)을 쓴다. 호스트 서브시스템(게임 · 모듈)이 내려가기 전에 멈춘다.
        if ( _pServerService != nullptr )
            _pServerService->stopService();
        _pServerService = nullptr;
        // 호스트 서브시스템을 선 순서의 역순으로 내린다 — 표준 입력 · 디버그 채널 · 개발 콘솔, 게임(엔진보다 먼저), 서버 문맥, 크래시 묶음, 마지막에 관측.
        // 순서는 각 서비스 형식의 의존 선언이 정한다.
        _launch.stopHostSubsystems();
        // 호스트 서브시스템이 모두 내려갔다 — 기동 뒤에 잡은 호스트 값(설정 경로 · 서버 문맥)을 엔진 종료(누수 보고)보다 먼저 놓는다.
        _serverServiceContext.reset();
        _serverConfigPath.clear();
        _serverConfigPath.shrink_to_fit();
        // 로거는 엔진 종료와 함께 종료된다. 마지막 줄은 그 앞에 남긴다(테스트와 운영 도구가 이 줄로 정상 종료를 확인한다).
        SW_LOG_INFO_ID( "Server.DedicatedServerShutdownComplete", "Dedicated server shutdown complete" );
        // 호스트 범위가 비며 모듈 라이브러리 창구가 사라지고 종료 신호 처리기가 떨어진다.
        const ProcessExitCode exitCode = _launch.shutdownEngine();
        Logger::clearClockNumber();
        // Windows 창 닫기와 시스템 종료 처리기가 이것을 기다린다.
        ShutdownSignal::notifyShutdownComplete();
        return exitCode;
    }

    int32 ServerEntry::run( int32 argc, utf8* pArgv[], ReadyFunction pfnOnReady )
    {
        // 줄마다 내보낸다. 테스트, journald, docker logs 가 "ready" 줄을 바로 볼 수 있다. 엔진(로거)을 시작하기 전에 켠다.
        ConsoleLogOutput::setFlushEveryLine( true );
        ServerApp  server{};
        const bool bStarted   = server.initialize( argc, pArgv );
        const bool bCheckOnly = server._configMode == WriteMode::CheckOnly;
        // 설정 검사만: 잘못된 설정은 로드 오류 코드(종료 코드 표 `LoadError`) — 스크립트가 크래시 · 기동 실패와 가른다
        const ProcessExitCode startFailure = bCheckOnly ? ProcessExitCode::LoadError : ProcessExitCode::InitializationFailed;
        const bool            bRuns        = bStarted && bCheckOnly == false;
        if ( bRuns )
        {
            // 헤드리스 작업(쿠킹)은 설정 없이 끝나 루프를 돌지 않는다. 선 서버가 아니라서 RUNNING 을 알리지 않는다.
            if ( pfnOnReady != nullptr && server._bReady == SW_TRUE )
                pfnOnReady( static_cast<uint32>( server._pServerConfig->getStopTimeout().toMilliseconds() ) );
            server.run();
        }
        // 엔진 · 게임이 청한 코드(리플레이가 갈라짐 · 기록을 쓰지 못함 10, 못 읽음 11)를 App 과 같이 낸다. 요청이 없었으면 0 이다.
        const ProcessExitCode requested = server.shutdown();
        if ( bRuns )
            return static_cast<int32>( requested );
        return static_cast<int32>( bStarted ? ProcessExitCode::Passed : startFailure );
    }
} // namespace sw
