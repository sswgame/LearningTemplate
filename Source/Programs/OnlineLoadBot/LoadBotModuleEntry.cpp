/**
 * @file LoadBotModuleEntry.cpp
 * @brief 온라인 부하 테스트 봇의 진입점(모듈 `OnlineLoadBotCore` 가 내보낸다) — `OnlineLoadBot --scenario=<json> --load=<.scenario.xml> (--server=<ip:port> [--tls=<신뢰 PEM>] | --local-server=<port> --online-config=<json>
 *        [--store-config=<서버 설정 json>]) [--game=<ip:port>] [--report=<json>] [--max-error-percent=N] [--light-hash]`.
 * @details - 실행 파일(`Main.cpp`)이 엔진을 세우고 이 모듈을 올린 뒤 부른다(`LoadBotModuleEntry.h`). 로그는 엔진 로거(콘솔 · 파일)로 간다.
 *          - 인자는 `CommandLine` 이 읽는다(경로는 기동 폴더 기준으로 한 번 절대화, 틀린 인자는 모두 모아 종료 코드 2).
 *          - 부하 값(봇 수 · 늘리는 시간 · 길이)은 `--load` 의 Automation `<Load>` 한 곳에서 온다 — 시나리오 JSON 은 단계만 든다.
 *          - `--local-server` 는 같은 프로세스에 서버 조립(`LoadBotLocalServer` — 전용 서버와 같은 `OnlineServerRuntime`)을 띄우고 루프백 TCP(플랫폼 전송, 평문)로 붙는다.
 *            키트 목록 · 옵션은 `--online-config`(`LoadBot.online.json`)를 전용 서버와 같은 로더로 읽는다. 포트 0 이면 OS 가 고른다. 서버 시각은 UTC 벽시계, 봇 지연은 `MonotonicClock`.
 *          - `--server` 는 전용 서버(`Server` 의 온라인 서비스)에 붙는다. 그 서비스 포트는 TLS 1.3 이므로 `--tls=<신뢰 PEM>` 을 함께 준다(값이 없으면 오류 - 개발용 인증서로 대신하지 않는다).
 *          - `--store-config` 는 로컬 서버가 쓸 저장소 · 캐시를 전용 서버의 서버 설정(`Hub.external.json` — PostgreSQL · RESP, 비밀은 환경 변수)에서 고른다. 없으면 메모리.
 *          - 로컬 서버면 끝에 원장 감사(재화 총량 보존 — `LedgerAuditReport`)와 저장소 커밋 · 충돌 수를 읽어 보고서에 싣는다. 감사가 균형이 아니면 종료 코드 5.
 *          - 끝에 동작별 지연 백분위 표를 로그로, `--report` 면 JSON 을 파일로 쓴다. 오류율이 상한(기본 1 %)을 넘으면 종료 코드 1, 인자 · 시나리오 오류는 2,
 *            보고서를 쓰지 못하면 4, 원장 감사가 깨지면 5(`LoadBotModuleEntry`).
 */
#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBotModuleEntry.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Dev/Engine/Automation/AutomationScenario.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/ServerConfig.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Programs/OnlineLoadBot/LoadBotLocalServer.h"
#include "Programs/OnlineLoadBot/LoadBotRunner.h"
#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "sw/config/ProcessExitCodes.gen.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 명령줄 인자입니다(`LoadBotModuleEntryInternal::readParams` 가 `CommandLine` 으로 읽는다). 경로는 모두 기동 때 절대화된 것이다. */
        struct LoadBotParams
        {
            AbsolutePath _scenarioPath{};     ///< `--scenario=<json>` — 단계 나무(필수)
            AbsolutePath _loadPath{};         ///< `--load=<.scenario.xml>` — 봇 수 · 늘리는 시간 · 길이의 정본 `<Load>`(필수)
            AbsolutePath _onlineConfigPath{}; ///< `--online-config=<LoadBot.online.json>` — 로컬 서버의 키트 목록 · 옵션(`--local-server` 와 필수)
            AbsolutePath _storeConfigPath{};  ///< `--store-config=<서버 설정 json>` — 로컬 서버의 저장소 · 캐시(없으면 메모리)
            AbsolutePath _reportPath{};
            string       _serverAddress{};
            string       _gameAddress{};  ///< `--game=<ip:port>` — 전용 서버의 게임 UDP 포트. 시나리오의 `game_connect` 가 붙는다(서버 디버깅 S5)
            AbsolutePath _tlsTrustFile{}; ///< `--tls=<PEM>` — 신뢰할 인증서(필수 값 - 비우면 개발용 인증서로 대신하지 않는다)
            int32        _maxErrorPercent{ 1 };
            int32        _localServerPort{ -1 }; ///< `--local-server=<port>` — 0 이면 OS 가 고른다. 음수면 로컬 서버를 띄우지 않는다
            uint8        _bLightHash{ SW_FALSE };
        };

        struct LoadBotModuleEntryInternal
        {
            static constexpr Duration kIdleSleep    = Duration::fromMicroseconds( 200 ); ///< 틱 사이 — 전송을 I/O 스레드 없이 돌리므로 짧게
            static constexpr int32    kPercentScale = 100;

            // 인자 철자 — 등록(`addArgument`)과 읽기(`getArgument`)가 같은 이름을 쓴다(틀린 철자는 조용히 "안 줌" 이 된다)
            static constexpr string_view kArgumentScenario        = "scenario";
            static constexpr string_view kArgumentLoad            = "load";
            static constexpr string_view kArgumentOnlineConfig    = "online-config";
            static constexpr string_view kArgumentStoreConfig     = "store-config";
            static constexpr string_view kArgumentReport          = "report";
            static constexpr string_view kArgumentTLS             = "tls";
            static constexpr string_view kArgumentServer          = "server";
            static constexpr string_view kArgumentGame            = "game";
            static constexpr string_view kArgumentLocalServer     = "local-server";
            static constexpr string_view kArgumentMaxErrorPercent = "max-error-percent";
            static constexpr string_view kArgumentLightHash       = "light-hash";

            /**
             * @brief 봇 인자를 `CommandLine` 으로 읽습니다(엔진 표준 인자는 등록하지 않는다 — 봇 인자만 받는다).
             * @details 경로 인자는 `CommandLineDiskPath` 라 받을 때 기동 폴더 기준으로 한 번 절대화되고 비면 거절된다. 값 없는 `--tls` 도 그래서 거절된다
             *          (받아 주면 값 없는 `--tls` 가 개발용 인증서를 신뢰한다). 틀린 인자는 모두 모아 여러 줄 글(쓰는 법 포함)로 돌려준다. 길이가 정해지지 않아 오류 형식이 글이다.
             */
            [[nodiscard]] static expected<LoadBotParams, string> readParams( int32 argc, utf8* argv[] )
            {
                const optional<AbsolutePath> baseFolder = AbsolutePath::tryMake( FileUtil::getCurrentPath().str() );
                if ( baseFolder.has_value() == false )
                    return unexpected( string( "cannot read the startup directory - path arguments cannot be resolved" ) );
                CommandLine commandLine;
                commandLine.addArgument( { kArgumentScenario }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentLoad }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentOnlineConfig }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentStoreConfig }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentReport }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentTLS }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentServer }, string{} );
                commandLine.addArgument( { kArgumentGame }, string{} );
                commandLine.addArgument( { kArgumentLocalServer }, int32{ 0 } );
                commandLine.addArgument( { kArgumentMaxErrorPercent }, int32{ 1 } );
                commandLine.addArgument( { kArgumentLightHash }, false );
                commandLine.parse( argc, argv, *baseFolder );
                if ( commandLine.getParseErrors().empty() == false )
                {
                    StringBuilder<constant::buffer::kMax1024> usage;
                    for ( const string& error : commandLine.getParseErrors() )
                    {
                        usage.appendFormat( "%#\n", error );
                    }
                    usage.appendFormat( "usage:\n%#", commandLine.makeUsageText() );
                    return unexpected( usage.toString() );
                }

                LoadBotParams params;
                (void)commandLine.getArgument( kArgumentScenario, params._scenarioPath );
                (void)commandLine.getArgument( kArgumentLoad, params._loadPath );
                (void)commandLine.getArgument( kArgumentOnlineConfig, params._onlineConfigPath );
                (void)commandLine.getArgument( kArgumentStoreConfig, params._storeConfigPath );
                (void)commandLine.getArgument( kArgumentReport, params._reportPath );
                (void)commandLine.getArgument( kArgumentTLS, params._tlsTrustFile );
                (void)commandLine.getArgument( kArgumentServer, params._serverAddress );
                (void)commandLine.getArgument( kArgumentGame, params._gameAddress );
                (void)commandLine.getArgument( kArgumentMaxErrorPercent, params._maxErrorPercent );
                params._bLightHash = commandLine.isFlagGiven( kArgumentLightHash ) ? SW_TRUE : SW_FALSE;
                // 준 값이 음수여도 로컬 서버를 청한 것이다. "안 줌" 으로 읽으면 `--server` 와 함께 준 틀린 포트가 조용히 버려진다(아래 범위 검사가 거절한다).
                const bool bLocalServer = commandLine.isArgumentProvided( kArgumentLocalServer );
                if ( bLocalServer )
                    (void)commandLine.getArgument( kArgumentLocalServer, params._localServerPort );

                const bool bNoTarget      = params._serverAddress.empty() && bLocalServer == false;
                const bool bTwoTarget     = params._serverAddress.empty() == false && bLocalServer;
                const bool bInvalidTarget = params._scenarioPath.empty() || params._loadPath.empty() || bNoTarget || bTwoTarget;
                if ( bInvalidTarget )
                    return unexpected( string( "need --scenario=<json>, --load=<.scenario.xml> and exactly one of --server=<ip:port> or --local-server=<port>" ) );
                const bool bPortInRange = 0 <= params._localServerPort && params._localServerPort <= constant::network::kMaxPort;
                const bool bBadPort     = bLocalServer && bPortInRange == false;
                if ( bBadPort || params._maxErrorPercent < 0 )
                    return unexpected( string( "--local-server port must be 0..65535 (0 = any free port) and --max-error-percent not negative" ) );
                if ( bLocalServer && params._onlineConfigPath.empty() )
                    return unexpected( string( "--local-server needs --online-config=<LoadBot.online.json> (the kits and options the local server runs)" ) );
                if ( bLocalServer && params._tlsTrustFile.empty() == false )
                    return unexpected( string( "--tls goes with --server (the local server listens in plaintext)" ) );
                if ( bLocalServer == false && params._storeConfigPath.empty() == false )
                    return unexpected( string( "--store-config goes with --local-server (a remote server has its own store)" ) );
                return params;
            }

            /**
             * @brief 부하 선언(Automation `<Load clients rampUp duration>`)을 읽어 시나리오에 넣습니다 — 부하 값의 정본은 이것 하나다.
             * @return 파일을 못 읽거나 `<Load>` 가 없거나 봇 수가 0 이면 그 이유입니다(대상은 경로 · 시나리오 읽기 글).
             */
            [[nodiscard]] static expected<void> readLoad( const AbsolutePath& loadPath, LoadBotScenario& inoutScenario )
            {
                string text;
                if ( FileUtil::readTextFile( loadPath, text ).has_value() == false )
                    return unexpected( Error{ ErrorKind::NotFound, "cannot read the load declaration", loadPath.str() } );
                AutomationScenario   declaration;
                const expected<void> parsed = declaration.parse( text, loadPath.str() );
                if ( parsed.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the load declaration does not parse", parsed.error() } );
                const AutomationLoad& load = declaration.getTestParams()._load;
                if ( load._bDeclared == false || load._clientCount == 0 )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "needs <Load clients=\"N\" rampUp=\"S\" duration=\"S\"/> with clients > 0", loadPath.str() } );
                inoutScenario._botCount = static_cast<int32>( load._clientCount );
                inoutScenario._rampUp   = load._rampUp;
                inoutScenario._duration = load._duration;
                return {};
            }

            static void logLines( LogLevel level, const string& text )
            {
                StringUtil::forEachLine( text, [level]( const string_view line )
                {
                    if ( level == LogLevel::Error )
                        SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBot", "OnlineLoadBot: %#", line );
                    else
                        SW_LOG_INFO_ID( "OnlineLoadBot.Output", "%#", line );
                } );
            }

            /** @brief 인자를 읽고 시나리오 · 서버 · 봇을 세워 끝까지 돌립니다. 종료 코드의 뜻은 `PFN_RunOnlineLoadBot` 에 적었다. */
            [[nodiscard]] static ProcessExitCode run( int32 argc, utf8* argv[] )
            {
                const expected<LoadBotParams, string> readParamsResult = readParams( argc, argv );
                if ( readParamsResult.has_value() == false )
                {
                    logLines( LogLevel::Error, readParamsResult.error() );
                    return ProcessExitCode::UsageError;
                }
                const LoadBotParams& params       = *readParamsResult;
                const bool           bLocalServer = params._localServerPort >= 0;

                expected<LoadBotScenario> loadedScenario = LoadBotScenario::loadFromFile( params._scenarioPath );
                const expected<void>      loaded         = loadedScenario.has_value() ? readLoad( params._loadPath, *loadedScenario ) : expected<void>( unexpected( loadedScenario.error() ) );
                if ( loaded.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBot", "OnlineLoadBot: %#", loaded.error() );
                    return ProcessExitCode::UsageError;
                }
                const LoadBotScenario& scenario = *loadedScenario;

                SystemMonotonicClock  clock; // 로컬 서버(메모리 캐시 만료)와 실행기가 빌린다. 둘보다 먼저 선언한다
                LoadBotRunnerSettings runnerSettings;
                runnerSettings._pClock = &clock;
                ServerConfig       storeConfig; // 로컬 서버가 빌린다(`--store-config`). 서버보다 먼저 선언한다
                LoadBotLocalServer localServer;
                if ( bLocalServer )
                {
                    LoadBotLocalServerSettings serverSettings;
                    // 전용 서버의 `<이름>.online.json` 과 같은 로더로 읽는다(모르는 키 · 범위 밖 값은 오류).
                    const ReadResult configRead = OnlineServerConfig::readFile( serverSettings._config, params._onlineConfigPath );
                    if ( configRead != ReadResult::Read )
                    {
                        SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotOnlineConfig", "OnlineLoadBot: online config '%#' is %#", params._onlineConfigPath.str(), configRead == ReadResult::Missing ? "missing" : "invalid" );
                        return ProcessExitCode::UsageError;
                    }
                    if ( params._storeConfigPath.empty() == false )
                    {
                        // 전용 서버의 `<이름>.json` 과 같은 로더로 읽는다 — 저장소 · 캐시 항목과 비밀 환경 변수 이름만 쓴다
                        const ReadResult storeRead = ConfigSubsystem::readConfigFile( storeConfig, params._storeConfigPath );
                        if ( storeRead != ReadResult::Read )
                        {
                            SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotStoreConfig", "OnlineLoadBot: store config '%#' is %#", params._storeConfigPath.str(), storeRead == ReadResult::Missing ? "missing" : "invalid" );
                            return ProcessExitCode::UsageError;
                        }
                        serverSettings._pStoreConfig = &storeConfig;
                    }
                    serverSettings._port               = static_cast<uint16>( params._localServerPort );
                    serverSettings._region             = scenario._region;
                    serverSettings._maxConnections     = scenario._botCount + LoadBotRunner::kSpareConnectionCount;
                    serverSettings._bLightPasswordHash = params._bLightHash;
                    serverSettings._pClock             = &clock;
                    const expected<void> started       = localServer.initialize( serverSettings );
                    if ( started.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotLocalServerDid", "OnlineLoadBot: local server did not start: %#", started.error() );
                        return ProcessExitCode::UsageError;
                    }
                    // 포트 0 이면 OS 가 고른 포트다 — 받은 포트로 붙는다.
                    runnerSettings._serverAddress = NetAddress::makeLoopback( localServer.getListenPort() );
                }
                else if ( NetAddress::parse( params._serverAddress, OnlineProtocolConstant::kDefaultPort, runnerSettings._serverAddress ) == false )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotCannotReadServer", "OnlineLoadBot: cannot read server address '%#'", params._serverAddress );
                    return ProcessExitCode::UsageError;
                }

                if ( params._gameAddress.empty() == false && NetAddress::parse( params._gameAddress, 0, runnerSettings._gameAddress ) == false )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotCannotReadGame", "OnlineLoadBot: cannot read game address '%#' (--game=<ip:port>)", params._gameAddress );
                    return ProcessExitCode::UsageError;
                }

                unique_ptr<ITLSContext> tlsContext;
                if ( params._tlsTrustFile.empty() == false )
                {
                    expected<unique_ptr<ITLSContext>> created = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), params._tlsTrustFile.str(), "" );
                    if ( created.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotTLSClientContext", "OnlineLoadBot: TLS client context failed: %#", created.error() );
                        return ProcessExitCode::UsageError;
                    }
                    tlsContext                  = std::move( *created );
                    runnerSettings._pTLSContext = tlsContext.get();
                }

                unique_ptr<IStreamTransport> botTransport = StreamTransportFactory::createPlatformTransport();
                LoadBotRunner                runner;
                const expected<void>         runnerStarted = runner.initialize( botTransport.get(), scenario, runnerSettings ); // 전송이 없으면 실행기가 오류로 돌려준다
                if ( runnerStarted.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBot", "OnlineLoadBot: %#", runnerStarted.error() );
                    return ProcessExitCode::UsageError;
                }
                SW_LOG_INFO_ID( "OnlineLoadBot.OnlineLoadBotScenarioBotsAgainst", "OnlineLoadBot: scenario '%#' with %# bots against %#", scenario._name, scenario._botCount, runnerSettings._serverAddress.toString() );

                bool bRunning = true;
                while ( bRunning )
                {
                    localServer.update( WallClock::nowUnixMilliseconds() );
                    bRunning = runner.update();
                    SystemMonotonicClock::sleep( kIdleSleep );
                }

                const Duration elapsed = runner.getElapsed();
                runner.shutdown(); // 봇이 멈춘 뒤 감사한다 — 날아가던 요청은 서버 쪽에서 끝난다
                bool bLedgerFailed = false;
                if ( bLocalServer )
                {
                    const expected<LedgerAuditReport> audit  = localServer.readLedgerAudit();
                    const ServiceStoreCommitStats*    pStats = localServer.findCommitStats();
                    if ( audit.has_value() && pStats != nullptr )
                        runner.getMutableMetrics().setServerStats( LoadBotLocalServer::makeServerStats( *pStats, *audit ) );
                    else if ( audit.has_value() == false )
                        SW_LOG_ERROR_ID( "OnlineLoadBot.LedgerAuditUnread", "OnlineLoadBot: the ledger audit could not run: %#", audit.error() );
                    bLedgerFailed = audit.has_value() == false || pStats == nullptr || audit->isBalanced() == false;
                }
                const LoadBotMetrics& metrics = runner.getMetrics();
                logLines( LogLevel::Info, metrics.formatTable( elapsed ) );
                bool bReportFailed = false;
                if ( params._reportPath.empty() == false )
                {
                    const expected<string> report = metrics.formatJSON( runner.getScenario(), elapsed );
                    if ( report.has_value() == false )
                        SW_LOG_ERROR_ID( "OnlineLoadBot.ReportNotWritable", "OnlineLoadBot: report could not be written as JSON: %#", report.error() );
                    bReportFailed = report.has_value() == false || FileUtil::writeFile( params._reportPath, *report ).has_value() == false;
                }
                if ( bReportFailed )
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotCannotWriteReport", "OnlineLoadBot: cannot write report '%#'", params._reportPath.str() );
                localServer.shutdown();

                if ( bReportFailed )
                    return ProcessExitCode::ReportWriteFailed;
                if ( bLedgerFailed )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.LedgerNotBalanced", "OnlineLoadBot: the ledger is not balanced after the run (held != issued - burned for %# assets) - currency was created or lost",
                                     metrics.getServerStats()._mismatchedAssetCount );
                    return ProcessExitCode::LedgerUnbalanced;
                }
                const int64 completedCount = metrics.getTotalCompletedCount();
                const int64 errorCount     = metrics.getTotalErrorCount();
                const bool  bTooManyErrors = completedCount == 0 || errorCount * kPercentScale > completedCount * params._maxErrorPercent;
                if ( bTooManyErrors )
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotErrorsCompletedActions", "OnlineLoadBot: %# errors in %# completed actions - over the limit of %# percent", errorCount, completedCount, params._maxErrorPercent );
                return bTooManyErrors ? ProcessExitCode::Failed : ProcessExitCode::Passed;
            }
        };
    } // namespace
} // namespace sw

extern "C" SW_MODULE_API int32 swRunOnlineLoadBot( int32 argc, utf8** argv )
{
    static_assert( std::is_same_v<decltype( &swRunOnlineLoadBot ), sw::PFN_RunOnlineLoadBot> );
    return static_cast<int32>( sw::LoadBotModuleEntryInternal::run( argc, argv ) );
}
