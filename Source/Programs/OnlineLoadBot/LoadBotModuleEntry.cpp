/**
 * @file LoadBotModuleEntry.cpp
 * @brief 온라인 부하 테스트 봇의 진입점(모듈 `OnlineLoadBotCore` 가 내보낸다) — `OnlineLoadBot --scenario=<json> (--server=<ip:port> [--tls=<신뢰 PEM>] | --local-server=<port> --online-config=<json>
 *        [--store-config=<서버 설정 json>]) [--game=<ip:port> --game-server-id=<이름> --game-wire-version=<16 진 8 자>] [--clients=N] [--report=<json> | --automation-report] [--max-error-percent=N]`.
 * @details - 실행 파일(`Main.cpp`)이 엔진을 세우고 이 모듈을 올린 뒤 부른다(`LoadBotModuleEntry.h`). 로그는 엔진 로거(콘솔 · 파일)로 간다.
 *          - 인자는 `CommandLine` 이 읽는다(경로는 기동 폴더 기준으로 한 번 절대화, 틀린 인자는 모두 모아 `ProcessExitCode::UsageError`).
 *          - 부하 값(봇 수 · 늘리는 시간 · 길이)과 단계 나무는 시나리오 JSON 한 파일에서 온다(`_load` · `_listStep`).
 *          - `--clients=N` 은 시나리오의 봇 수를 N 으로 바꾼다(도착률 실행기는 도착률도 같은 비율로 — `LoadBotScenario::scaleToBotCount`). 부하 ctest(`OnlineLoadBot.load.<시나리오>.x<N>`)가 규모마다 준다.
 *          - `--local-server` 는 같은 프로세스에 서버 조립(`LoadBotLocalServer` — 전용 서버와 같은 `OnlineServerRuntime`)을 띄우고 루프백 TCP(플랫폼 전송, 평문)로 붙는다.
 *            키트 목록 · 옵션은 `--online-config`(`LoadBot.online.json`)를 전용 서버와 같은 로더로 읽는다. 포트 0 이면 OS 가 고른다. 서버 시각은 UTC 벽시계, 봇 지연은 주입한 `SystemMonotonicClock`.
 *            시나리오에 `game_connect` 가 있으면 같은 서버가 루프백 게임 UDP 포트도 연다(평문, `--game` 계열 인자는 받지 않는다).
 *          - `--server` 는 전용 서버(`Server` 의 온라인 서비스)에 붙는다. 그 서비스 포트는 TLS 1.3 이므로 `--tls=<신뢰 PEM>` 을 함께 준다(값이 없으면 오류 - 개발용 인증서로 대신하지 않는다).
 *          - `--game` 은 그 전용 서버의 게임 UDP 포트다. 봇마다 로그인 뒤 접속 티켓을 받아 암호화로 붙는다. `--game-server-id` 는 티켓이 가리킬 서버(온라인 설정 `gameConnect._serverName`),
 *            `--game-wire-version` 은 서버 로그 `NetSessionSubsystem.ListenWireVersion` 이 알린 값이다(봇에는 게임 콘텐츠가 없어 스스로 계산하지 못한다). 셋을 함께 주지 않으면 오류이고,
 *            `game_connect` 가 있는 시나리오에 `--game` 없이 `--server` 를 주어도 오류다.
 *          - `--store-config` 는 로컬 서버가 쓸 저장소 · 캐시를 전용 서버의 서버 설정(`Hub.external.json` — PostgreSQL · RESP, 비밀은 환경 변수)에서 고른다. 없으면 메모리.
 *          - 로컬 서버면 끝에 원장 감사(재화 총량 보존 — `LedgerAuditReport`)와 저장소 커밋 · 충돌 수를 읽어 보고서에 싣는다.
 *          - 끝에 동작별 지연 백분위 표를 로그로, `--report` 면 JSON 을 그 파일로, `--automation-report` 면 실행 산출물 아래 `Automation/online.<시나리오>/<프로세스 id>/loadbot.report.json` 으로 쓴다
 *            (부하 예산 비교기 `Scripts/verify/load_budget.py` 가 읽는 자리, 실행마다 새 폴더). 종료 코드의 뜻은 `PFN_RunOnlineLoadBot` 한 곳에 적는다.
 */
#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBotModuleEntry.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/WallClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Observability/ProcessMetrics.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Programs/OnlineLoadBot/LoadBotLocalServer.h"
#include "Programs/OnlineLoadBot/LoadBotRunner.h"
#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "sw/config/ConfigConstants.h"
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
            static constexpr int32 kNoLocalServer = -1; ///< 로컬 서버를 띄우지 않는다
            AbsolutePath           _scenarioPath{};     ///< `--scenario=<json>` — 부하 값(`_load`)과 단계 나무(필수)
            AbsolutePath           _onlineConfigPath{}; ///< `--online-config=<LoadBot.online.json>` — 로컬 서버의 키트 목록 · 옵션(`--local-server` 와 필수)
            AbsolutePath           _storeConfigPath{};  ///< `--store-config=<서버 설정 json>` — 로컬 서버의 저장소 · 캐시(없으면 메모리)
            AbsolutePath           _reportPath{};
            string                 _serverAddress{};
            string                 _gameAddress{};        ///< `--game=<ip:port>` — 전용 서버의 게임 UDP 포트. 시나리오의 `game_connect` 가 붙는다(서버 디버깅 S5)
            string                 _gameServerID{};       ///< `--game-server-id=<이름>` — 접속 티켓이 가리킬 서버(`--game` 과 필수)
            AbsolutePath           _tlsTrustFile{};       ///< `--tls=<PEM>` — 신뢰할 인증서(필수 값 - 비우면 개발용 인증서로 대신하지 않는다)
            uint32                 _gameWireVersion{ 0 }; ///< `--game-wire-version=<16 진 8 자>` — 그 서버의 최종 와이어 버전(`--game` 과 필수)
            int32                  _maxErrorPercent{ 1 };
            int32                  _localServerPort{ kNoLocalServer }; ///< `--local-server=<port>` — 0 이면 OS 가 고른다. 음수면 로컬 서버를 띄우지 않는다
            optional<int32>        _botCount{};                        ///< `--clients=N` — 시나리오의 봇 수를 바꾼다. 범위는 `LoadBotScenario::scaleToBotCount` 가 본다
            bool                   _bAutomationReport{ false };        ///< `--automation-report` — 보고서를 자동화 산출물 폴더에 쓴다
        };

        struct LoadBotModuleEntryInternal
        {
            static constexpr Duration kIdleSleep    = Duration::fromMicroseconds( 200 ); ///< 틱 사이 — 전송을 I/O 스레드 없이 돌리므로 짧게
            static constexpr int32    kPercentScale = 100;

            // 인자 철자 — 등록(`addArgument`)과 읽기(`overrideIfGiven`)가 같은 이름을 쓴다(틀린 철자는 조용히 "안 줌" 이 된다)
            static constexpr string_view kArgumentScenario         = "scenario";
            static constexpr string_view kArgumentOnlineConfig     = "online-config";
            static constexpr string_view kArgumentStoreConfig      = "store-config";
            static constexpr string_view kArgumentReport           = "report";
            static constexpr string_view kArgumentTLS              = "tls";
            static constexpr string_view kArgumentServer           = "server";
            static constexpr string_view kArgumentGame             = "game";
            static constexpr string_view kArgumentGameServerID     = "game-server-id";
            static constexpr string_view kArgumentGameWireVersion  = "game-wire-version";
            static constexpr string_view kArgumentLocalServer      = "local-server";
            static constexpr string_view kArgumentMaxErrorPercent  = "max-error-percent";
            static constexpr string_view kArgumentClients          = "clients";
            static constexpr string_view kArgumentAutomationReport = "automation-report";

            // 부하 예산 비교기(`Scripts/verify/load_budget.py` 의 `ONLINE_PREFIX` · `ONLINE_REPORT_NAME`)가 이 이름으로 찾는다
            static constexpr string_view kReportFolderPrefix = "online.";
            static constexpr string_view kReportFileName     = "loadbot.report.json";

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
                commandLine.addArgument( { kArgumentOnlineConfig }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentStoreConfig }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentReport }, CommandLineDiskPath::makeOutput( "Reports" ) );
                commandLine.addArgument( { kArgumentTLS }, CommandLineDiskPath{} );
                commandLine.addArgument( { kArgumentServer }, string{} );
                commandLine.addArgument( { kArgumentGame }, string{} );
                commandLine.addArgument( { kArgumentGameServerID }, string{} );
                commandLine.addArgument( { kArgumentGameWireVersion }, string{} );
                commandLine.addArgument( { kArgumentLocalServer }, int32{ 0 } );
                commandLine.addArgument( { kArgumentMaxErrorPercent }, int32{ 1 } );
                commandLine.addArgument( { kArgumentClients }, int32{ 0 } );
                commandLine.addArgument( { kArgumentAutomationReport }, bool{ false } );
                commandLine.parse( argc, argv, *baseFolder, ProcessRoots::get()._output );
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
                commandLine.overrideIfGiven( kArgumentScenario, params._scenarioPath );
                commandLine.overrideIfGiven( kArgumentOnlineConfig, params._onlineConfigPath );
                commandLine.overrideIfGiven( kArgumentStoreConfig, params._storeConfigPath );
                commandLine.overrideIfGiven( kArgumentReport, params._reportPath );
                commandLine.overrideIfGiven( kArgumentTLS, params._tlsTrustFile );
                commandLine.overrideIfGiven( kArgumentServer, params._serverAddress );
                commandLine.overrideIfGiven( kArgumentGame, params._gameAddress );
                commandLine.overrideIfGiven( kArgumentGameServerID, params._gameServerID );
                string gameWireVersion;
                commandLine.overrideIfGiven( kArgumentGameWireVersion, gameWireVersion );
                commandLine.overrideIfGiven( kArgumentMaxErrorPercent, params._maxErrorPercent );
                params._bAutomationReport = commandLine.isFlagGiven( kArgumentAutomationReport );
                if ( commandLine.isArgumentProvided( kArgumentClients ) )
                    commandLine.overrideIfGiven( kArgumentClients, params._botCount.emplace( 0 ) ); // 준 값이 0 이어도 준 것이다 — 규모 적용이 거절한다
                // 준 값이 음수여도 로컬 서버를 청한 것이다. "안 줌" 으로 읽으면 `--server` 와 함께 준 틀린 포트가 조용히 버려진다(아래 범위 검사가 거절한다).
                const bool bLocalServer = commandLine.isArgumentProvided( kArgumentLocalServer );
                if ( bLocalServer )
                    commandLine.overrideIfGiven( kArgumentLocalServer, params._localServerPort );

                const bool bNoTarget      = params._serverAddress.empty() && bLocalServer == false;
                const bool bTwoTarget     = params._serverAddress.empty() == false && bLocalServer;
                const bool bInvalidTarget = params._scenarioPath.empty() || bNoTarget || bTwoTarget;
                if ( bInvalidTarget )
                    return unexpected( string( "need --scenario=<json> and exactly one of --server=<ip:port> or --local-server=<port>" ) );
                const bool bPortInRange = 0 <= params._localServerPort && params._localServerPort <= constant::network::kMaxPort;
                const bool bBadPort     = bLocalServer && bPortInRange == false;
                if ( bBadPort || params._maxErrorPercent < 0 )
                    return unexpected( string( "--local-server port must be 0..65535 (0 = any free port) and --max-error-percent not negative" ) );
                if ( params._bAutomationReport && params._reportPath.empty() == false )
                    return unexpected( string( "--automation-report 와 --report 는 함께 줄 수 없다(보고서는 한 곳에 쓴다)" ) );
                if ( bLocalServer && params._onlineConfigPath.empty() )
                    return unexpected( string( "--local-server needs --online-config=<LoadBot.online.json> (the kits and options the local server runs)" ) );
                if ( bLocalServer && params._tlsTrustFile.empty() == false )
                    return unexpected( string( "--tls goes with --server (the local server listens in plaintext)" ) );
                const bool bAnyGame = commandLine.isArgumentProvided( kArgumentGame ) || commandLine.isArgumentProvided( kArgumentGameServerID ) || commandLine.isArgumentProvided( kArgumentGameWireVersion );
                if ( bLocalServer && bAnyGame )
                    return unexpected( string( "--game 계열 인자는 --server 와 쓴다(로컬 서버는 제 게임 포트를 연다)" ) );
                const bool bGameTarget = params._gameAddress.empty() == false && params._gameServerID.empty() == false && ServiceKeyUtil::parseHex32( gameWireVersion, params._gameWireVersion );
                if ( bAnyGame && bGameTarget == false )
                    return unexpected( string( "--game=<ip:port> 는 --game-server-id=<이름> · --game-wire-version=<소문자 16 진 8 자> 와 함께 준다(값은 서버 로그 NetSessionSubsystem.ListenWireVersion)" ) );
                if ( bLocalServer == false && params._storeConfigPath.empty() == false )
                    return unexpected( string( "--store-config goes with --local-server (a remote server has its own store)" ) );
                return params;
            }

            /** @brief 설정 파일 읽기 결과가 `Read` 가 아니면 어느 파일이 왜(없음 · 틀림) 안 읽혔는지 남기고 false 입니다. */
            [[nodiscard]] static bool validateConfigRead( ReadResult read, string_view what, const AbsolutePath& path )
            {
                if ( read == ReadResult::Read )
                    return true;
                SW_LOG_ERROR_ID( "OnlineLoadBot.ConfigUnread", "OnlineLoadBot: %# '%#' is %#", what, path.str(), read == ReadResult::Missing ? "missing" : "invalid" );
                return false;
            }

            /** @brief 이 실행의 보고서 폴더를 잡아 그 안의 보고서 경로를 돌려줍니다. 폴더를 못 잡으면 빈 경로입니다(이유는 `reserveUniquePath` 가 남긴다). 폴더 꼴은 앱의 시나리오 실행(`AutomationRunner`)과 같다. */
            [[nodiscard]] static AbsolutePath reserveAutomationReportPath( const string& scenarioName )
            {
                const AbsolutePath parent = ProcessRoots::get()._output.join( config::kDirAutomation ).join( string( kReportFolderPrefix ).append( scenarioName ) );
                const AbsolutePath folder = FileUtil::reserveUniquePath( parent.join( to_string( Process::getCurrentProcessID() ) ), {}, FileEntryType::Folder );
                return folder.empty() ? AbsolutePath{} : folder.join( kReportFileName );
            }

            /** @brief 이 프로세스의 상주 메모리(바이트)입니다. 운영체제가 답하지 못하면 0 입니다. */
            [[nodiscard]] static int64 readResidentBytes()
            {
                uint64 residentBytes = 0;
                uint64 peakBytes     = 0;
                return ProcessMetrics::tryGetResidentBytes( residentBytes, peakBytes ) ? static_cast<int64>( residentBytes ) : 0;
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
                if ( loadedScenario.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBot", "OnlineLoadBot: %#", loadedScenario.error() );
                    return ProcessExitCode::UsageError;
                }
                if ( params._botCount.has_value() )
                {
                    const expected<void> scaled = loadedScenario->scaleToBotCount( *params._botCount );
                    if ( scaled.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "OnlineLoadBot.ClientsRefused", "OnlineLoadBot: --clients 를 쓸 수 없다: %#", scaled.error() );
                        return ProcessExitCode::UsageError;
                    }
                }
                const LoadBotScenario& scenario      = *loadedScenario;
                const bool             bNoGameTarget = bLocalServer == false && params._gameAddress.empty(); // 로컬 서버는 제 게임 포트를 연다
                if ( bNoGameTarget && scenario.hasAction( LoadBotAction::GameConnect ) )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.GameAddressMissing", "OnlineLoadBot: 시나리오에 game_connect 가 있다 - --server 와 쓰려면 --game 계열 인자를 준다" );
                    return ProcessExitCode::UsageError;
                }

                SystemMonotonicClock clock; // 실행기가 빌린다. 먼저 선언한다
                LoadBotRunnerDesc    runnerSettings;
                runnerSettings._pClock = &clock;
                ServerConfig       storeConfig; // 로컬 서버가 빌린다(`--store-config`). 서버보다 먼저 선언한다
                LoadBotLocalServer localServer;
                int64              residentStartBytes = 0;
                if ( bLocalServer )
                {
                    LoadBotLocalServerDesc serverSettings;
                    // 전용 서버의 `<이름>.online.json` 과 같은 로더로 읽는다(모르는 키 · 범위 밖 값은 오류).
                    if ( validateConfigRead( OnlineServerConfig::readFile( serverSettings._config, params._onlineConfigPath ), "online config", params._onlineConfigPath ) == false )
                        return ProcessExitCode::UsageError;
                    if ( params._storeConfigPath.empty() == false )
                    {
                        // 전용 서버의 `<이름>.json` 과 같은 로더로 읽는다 — 저장소 · 캐시 항목과 비밀 환경 변수 이름만 쓴다
                        if ( validateConfigRead( ConfigSubsystem::readConfigFile( storeConfig, params._storeConfigPath ), "store config", params._storeConfigPath ) == false )
                            return ProcessExitCode::UsageError;
                        serverSettings._pStoreConfig = &storeConfig;
                    }
                    serverSettings._port           = static_cast<uint16>( params._localServerPort );
                    serverSettings._region         = scenario._region;
                    serverSettings._maxConnections = scenario._botCount + LoadBotRunner::kSpareConnectionCount;
                    serverSettings._bGamePort      = scenario.hasAction( LoadBotAction::GameConnect ); // 쓰지 않는 시나리오의 측정에 네트워크 스레드를 섞지 않는다
                    const expected<void> started   = localServer.initialize( serverSettings );
                    if ( started.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotLocalServerDid", "OnlineLoadBot: local server did not start: %#", started.error() );
                        return ProcessExitCode::UsageError;
                    }
                    // 포트 0 이면 OS 가 고른 포트다 — 받은 포트로 붙는다.
                    runnerSettings._serverAddress = NetAddress::makeLoopback( localServer.getListenPort() );
                    if ( serverSettings._bGamePort )
                        runnerSettings._gameAddress = NetAddress::makeLoopback( localServer.getGamePort() );
                    residentStartBytes = readResidentBytes();
                }
                else if ( NetAddress::parse( params._serverAddress, OnlineProtocolConstant::kDefaultPort, runnerSettings._serverAddress ) == false )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotCannotReadServer", "OnlineLoadBot: cannot read server address '%#'", params._serverAddress );
                    return ProcessExitCode::UsageError;
                }

                if ( params._gameAddress.empty() == false )
                {
                    if ( NetAddress::parse( params._gameAddress, 0, runnerSettings._gameAddress ) == false )
                    {
                        SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotCannotReadGame", "OnlineLoadBot: cannot read game address '%#' (--game=<ip:port>)", params._gameAddress );
                        return ProcessExitCode::UsageError;
                    }
                    runnerSettings._gameServerID    = params._gameServerID;
                    runnerSettings._gameWireVersion = params._gameWireVersion;
                    // 게임 인스턴스가 없어 넣는 쪽이 없다 — 티켓 연결의 암호 제공자를 봇이 넣는다
                    engine::getSubsystem<NetSessionSubsystem>().getConnectSecurity().setProvider( &game::getSubsystem<INetSecurityProvider>() );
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

                // 돌기 전에 잡는다 — 쓸 자리가 없으면 몇십 초를 돌고 나서가 아니라 여기서 멈춘다
                const AbsolutePath reportPath = params._bAutomationReport ? reserveAutomationReportPath( scenario._name ) : params._reportPath;
                if ( params._bAutomationReport && reportPath.empty() )
                    return ProcessExitCode::ReportWriteFailed;

                bool bRunning = true;
                while ( bRunning )
                {
                    localServer.update( WallClock::nowUnixMilliseconds() );
                    bRunning = runner.update();
                    SystemMonotonicClock::sleep( kIdleSleep );
                }

                const Duration elapsed = runner.getElapsed();
                runner.shutdown();                                                     // 봇이 멈춘 뒤 감사한다 — 날아가던 요청은 서버 쪽에서 끝난다
                const int64 residentEndBytes = bLocalServer ? readResidentBytes() : 0; // 감사가 잡는 메모리가 섞이기 전에 읽는다
                bool        bLedgerFailed    = false;
                if ( bLocalServer )
                {
                    const expected<LedgerAuditReport> audit  = localServer.readLedgerAudit();
                    const ServiceStoreCommitStats*    pStats = localServer.findCommitStats();
                    if ( audit.has_value() && pStats != nullptr )
                    {
                        LoadBotServerStats serverStats  = LoadBotLocalServer::makeServerStats( *pStats, *audit );
                        serverStats._residentStartBytes = residentStartBytes;
                        serverStats._residentEndBytes   = residentEndBytes;
                        runner.getMutableMetrics().setServerStats( serverStats );
                    }
                    else if ( audit.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "OnlineLoadBot.LedgerAuditUnread", "OnlineLoadBot: the ledger audit could not run: %#", audit.error() );
                    }
                    bLedgerFailed = audit.has_value() == false || pStats == nullptr || audit->isBalanced() == false;
                }
                const LoadBotMetrics& metrics = runner.getMetrics();
                logLines( LogLevel::Info, metrics.formatTable( elapsed ) );
                bool bReportFailed = false;
                if ( reportPath.empty() == false )
                {
                    const expected<string> report = metrics.formatJSON( runner.getScenario(), elapsed );
                    if ( report.has_value() == false )
                        SW_LOG_ERROR_ID( "OnlineLoadBot.ReportNotWritable", "OnlineLoadBot: report could not be written as JSON: %#", report.error() );
                    bReportFailed = report.has_value() == false || FileUtil::writeFile( reportPath, *report ).has_value() == false;
                }
                if ( bReportFailed )
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotCannotWriteReport", "OnlineLoadBot: cannot write report '%#'", reportPath.str() );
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
