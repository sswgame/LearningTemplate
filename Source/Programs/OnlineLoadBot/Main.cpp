/**
 * @file Main.cpp
 * @brief 온라인 부하 테스트 봇의 실행 파일 — 엔진(`DedicatedServer`)을 세우고, GameFramework · 키트 · 봇 모듈(`OnlineLoadBotCore`)을 이름으로 올려 봇 진입점을 부릅니다.
 * @details - 인자는 대시 수로 가른다: `-이름`(대시 하나 — `-log-file=<path>` · `-gv_…`)은 엔진 인자로 엔진이 읽고(모르면 기동 오류), `--이름`(대시 둘)은 봇 인자로
 *            봇 모듈이 읽는다(`LoadBotModuleEntry.cpp`). 종료 코드는 `ProcessExitCode` 이고(`PFN_RunOnlineLoadBot`), 엔진 · 모듈이 서지 못하면 InitializationFailed 다.
 *          - 이 코드(Windows 는 `Bin/Modules/OnlineLoadBotMain.dll`, `sw_add_host_executable`)는 Engine · GameHost · DevTools(개발 계층 — 단위 테스트 같은 헤드리스 작업의 등록자)만 링크한다.
 *            GameFramework · 키트 DLL 은 정적 초기화에서 이름 풀(`hashed_string`)을 쓰므로, 직접 링크해 엔진 기동 전에 올라오면 DLL 초기화가 실패하고(0xC0000142) 로그 한 줄 없이 죽는다.
 *          - 프로세스 바닥은 전용 서버(`ServerApp`)와 같은 부팅 열(`HostLaunch`)이다. 호스트 범위(개발 계층 · 모듈 라이브러리 창구) 위에 `Engine`(`DedicatedServer`)을 세우고,
 *            엔진 기동 단계 `ModuleTypes` 에서 `HostLaunch::loadModuleLibraries` 가 Server 대상 가운데 봇 모듈과 그 의존만 올린다. 내리기도 App · Server 와 같은 씬 뒤 훅이 한다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Module/HostEntry.h"

#include "Engine/Base/Module/IDevToolsModule.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/System/Module/ModuleCatalog.h"

#include "Host/GameHost/GameHostLoop.h"
#include "Host/GameHost/HostLaunch.h"

#include "Programs/OnlineLoadBot/LoadBotModuleEntry.h"

#include "sw/config/ProcessExitCodes.gen.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 프로세스 바닥 — 전용 서버(`ServerApp`)와 같은 부팅 열로 호스트 범위와 `Engine`(`DedicatedServer`)을 세우고 역순으로 내립니다.
         * @details 호스트 범위(모듈 라이브러리 창구)가 엔진 범위의 부모이고, 엔진이 부트스트랩(이름 풀 · 로거 · 크래시 핸들러) · 서비스 · 기동 단계를 세운다.
         *          엔진 기동 단계 `ModuleTypes` 가 창구의 로더(`loadModules`)를 불러 봇 모듈과 의존을 올리고 그 타입을 등록한다.
         *          main 의 맨 처음에 두어 hashed_string 을 든 객체가 모두 사라진 뒤에 이름 풀이 내려가게 한다(로거는 비동기라 내리지 않으면 마지막 줄을 잃는다).
         *          게임 모듈 · 서버 설정 · 서버 서비스는 세우지 않는다. 봇은 서버 조립(`LoadBotLocalServer`)을 스스로 연다.
         */
        class LoadBotApp
        {
        public:
            LoadBotApp()
                : _launch{}
            {
            }

            ~LoadBotApp()
            {
                _launch.stopHostSubsystems();
                (void)_launch.shutdownEngine(); // 봇은 자기 결과로 끝난다(`runBot`)
            }

            LoadBotApp( const LoadBotApp& )            = delete;
            LoadBotApp& operator=( const LoadBotApp& ) = delete;

            /** @brief 프로세스 본문입니다. 인자를 엔진 인자(대시 하나)와 봇 인자(대시 둘)로 갈라 엔진을 세우고 봇을 돌린 종료 코드를 돌려줍니다(진입 함수가 부른다). */
            [[nodiscard]] static int32 runProcess( int32 argc, utf8* argv[] )
            {
                LoadBotApp hostScope;
                // 둘 다 맨 앞에 프로그램 이름을 둔다.
                vector<utf8*> listEngineArgument{ argv[0] };
                vector<utf8*> listBotArgument{ argv[0] };
                for ( int32 argumentIndex = 1; argumentIndex < argc; ++argumentIndex )
                {
                    const string_view argument{ argv[argumentIndex] };
                    const bool        bBotArgument = argument.size() >= 2 && argument[0] == '-' && argument[1] == '-';
                    ( bBotArgument ? listBotArgument : listEngineArgument ).push_back( argv[argumentIndex] );
                }
                if ( hostScope.initialize( listEngineArgument ) == false )
                    return static_cast<int32>( ProcessExitCode::InitializationFailed );
                return hostScope.runBot( listBotArgument );
            }

            /**
             * @brief 호스트 범위와 엔진을 세웁니다. 엔진의 `ModuleTypes` 단계에서 봇이 쓰는 모듈을 모두 올립니다.
             * @details 엔진에는 프로그램 이름과 엔진 인자(@p listEngineArgument, 대시 하나)만 넘긴다 — 봇 인자(`--scenario=` …)가 엔진의 표준 인자
             *          (`-scenario` 자동화 시나리오 …)로 풀리지 않게 한다. 로거가 서기 전의 실패는 표준 오류로 알린다.
             * @return 서지 못하면 false 입니다(폴백 없음 — 호출자가 멈춘다).
             */
            [[nodiscard]] bool initialize( vector<utf8*>& listEngineArgument )
            {
                // 봇은 배포에 없는 개발 도구라 개발 계층을 늘 준다 — 헤드리스 작업(단위 테스트)의 등록자가 DevTools.dll 에 있다.
                if ( _launch.initializeHostScope( SW_DELEGATE_METHOD( ModuleTypeLoaderDelegate, &LoadBotApp::loadModules, this ), "OnlineLoadBot", createDevToolsModule() ) == false )
                {
                    SW_LOW_LEVEL_ERROR_ID( "OnlineLoadBot.HostScopeFailed", "OnlineLoadBot: the host scope did not start" );
                    return false;
                }
                const int32 engineArgumentCount = static_cast<int32>( listEngineArgument.size() );
                listEngineArgument.push_back( nullptr );
                // 진 헤드리스 작업도 Failed 다 — 그 결과는 `runBot` 이 종료 코드로 낸다. 엔진이 서지 못한 것만 여기서 멈춘다.
                // 헤드리스인지로 가르면 안 된다: 작업이 이긴 뒤 헤드리스에 기대지 않는 다른 기동 단계가 지면 헤드리스이면서 Failed 라, `runBot` 이 0 을 냈다(App 은 초기화 실패 코드다).
                const HostLaunch::EngineStart start = _launch.initializeEngine( engineArgumentCount, listEngineArgument.data(), EngineSubsystemHost::kServer );
                if ( start == HostLaunch::EngineStart::Failed && _launch.getEngine().hasCommandletFailed() == false )
                {
                    SW_LOW_LEVEL_ERROR_ID( "OnlineLoadBot.EngineNotStarted", "OnlineLoadBot: the engine did not start (dedicated server role)" );
                    return false;
                }
                return true;
            }

            /**
             * @brief 봇 모듈의 진입점을 봇 인자(@p listBotArgument, 맨 앞은 프로그램 이름)로 부릅니다(`initialize` 뒤에만).
             * @details 엔진이 헤드리스 작업(단위 테스트 `-test` 등)을 했으면 봇을 돌리지 않고 그 결과로 끝낸다 — 전용 서버(`ServerApp`)와 같다.
             *          온라인 키트를 싣는 호스트가 이 실행 파일뿐이라 그 키트들의 단위 테스트(`UnitTests.OnlineKits`)가 여기서 돈다.
             */
            [[nodiscard]] int32 runBot( vector<utf8*>& listBotArgument )
            {
                if ( _launch.getEngine().isHeadless() )
                    return static_cast<int32>( _launch.getEngine().hasCommandletFailed() ? ProcessExitCode::Failed : ProcessExitCode::Passed );
                const GameHostLoop* const  pHostLoop = _launch.getHostLoop();
                const DynamicLibraryView   botModule = pHostLoop != nullptr ? pHostLoop->getLoadedModuleHandle( LoadBotModuleEntry::kModuleName ) : DynamicLibraryView{};
                const PFN_RunOnlineLoadBot pfnRun    = reinterpret_cast<PFN_RunOnlineLoadBot>( botModule.findSymbol( LoadBotModuleEntry::kEntrySymbol ) );
                if ( pfnRun == nullptr )
                {
                    SW_LOG_ERROR_ID( "OnlineLoadBot.OnlineLoadBotModuleDoesNot", "OnlineLoadBot: module %# does not export %#", LoadBotModuleEntry::kModuleName, LoadBotModuleEntry::kEntrySymbol );
                    return static_cast<int32>( ProcessExitCode::InitializationFailed );
                }
                const int32 botArgumentCount = static_cast<int32>( listBotArgument.size() );
                listBotArgument.push_back( nullptr );
                return pfnRun( botArgumentCount, listBotArgument.data() );
            }

        private:
            /**
             * @brief 봇 모듈이 링크하는 모듈입니다(GameFramework · 런타임 키트 · 같은 기능의 서버 키트). 목록은 CMake 가 준다(`SW_LOADBOT_DEPENDENCIES`).
             * @details 서버 키트는 `--local-server` 가 아니어도 올린다. 인자는 봇 모듈이 엔진 기동 뒤에 읽고, 올려 두기만 한 서버 키트는 하는 일이 없다.
             */
            static constexpr const utf8* kArrDependency[] = { SW_LOADBOT_DEPENDENCIES };

            /** @brief 엔진의 `ModuleTypes` 단계가 부르는 로더입니다. 전용 서버와 같은 길로 Server 대상 가운데 봇 모듈과 그 의존만 올린다. */
            [[nodiscard]] bool loadModules()
            {
                const ProgramModule program{ LoadBotModuleEntry::kModuleName, kArrDependency };
                return _launch.loadModuleLibraries( static_cast<uint8>( ModuleTarget::Server ), HostType::Runtime, &program );
            }

        private:
            HostLaunch _launch;
        };
    } // namespace
} // namespace sw

#if defined( SW_PLATFORM_WINDOWS )
// Windows 는 이 코드가 `Bin/Modules/OnlineLoadBotMain.dll` 에 들고, 실행 파일(부트스트랩, cmake/Templates/WindowsHostBootstrap.cpp.in)이 이 함수를 찾아 부른다(`sw_add_host_executable`).
extern "C" SW_DLL_EXPORT int32 swHostMain( int32 argc, utf8* argv[] )
{
    return sw::LoadBotApp::runProcess( argc, argv );
}
static_assert( std::is_same_v<decltype( swHostMain ), sw::HostEntry::Function>, "부트스트랩이 부르는 형식과 같아야 한다" );
#elif defined( SW_PLATFORM_POSIX )
int32 main( int32 argc, utf8* argv[] )
{
    return sw::LoadBotApp::runProcess( argc, argv );
}
#else
    #error "Unsupported platform"
#endif
