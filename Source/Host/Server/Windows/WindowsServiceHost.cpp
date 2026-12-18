#include "pch.h"

#include "Host/Server/Windows/WindowsServiceHost.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"

#include "Host/Server/ServerEntry.h"

#include "Foundation/Process/ShutdownSignal.h"

namespace sw
{
    namespace
    {
        struct WindowsServiceHostInternal
        {
            /** @brief SCM 은 SERVICE_WIN32_OWN_PROCESS 에서 이 이름을 보지 않는다 — 등록 이름은 `sc create` 가 정한다. */
            static constexpr const utf16* kServiceName               = L"SwServer";
            static constexpr DWORD        kStartWaitHintMilliseconds = 30000;

            /** @brief SCM 에 알리는 상태와, 정지 요청 때 알릴 대기 힌트입니다. */
            struct ServiceState
            {
                SERVICE_STATUS _status;
                /**
                 * @brief 정지 요청 뒤 알리는 대기 힌트(밀리초)입니다. 서버 설정의 드레인 · 정리 시간(`ServerConfig::getStopTimeout`)이고, 기동을 마칠 때 정한다.
                 * @details 정지는 RUNNING 에서만 받으므로 정하기 전에는 쓰이지 않는다. 15 초로 고정했을 때는 드레인(최대 3600 초)이 길면 SCM 이 서비스가 멈춘 것으로 봤다.
                 */
                DWORD _stopWaitHintMilliseconds;
            };

            static inline SERVICE_STATUS_HANDLE s_hStatus{ nullptr };
            /** @brief 상태를 쓰는 스레드는 둘이다: 서비스 스레드(기동 · 끝)와 SCM 처리기 스레드(정지 요청). 체크포인트 증가와 보고 차례가 섞이지 않게 묶는다. */
            static inline mutex                 s_statusMutex;
            static inline ServiceState s_status SW_GUARDED_BY( s_statusMutex ){};
            static inline int32 s_exitCode      SW_GUARDED_BY( s_statusMutex ){ 0 };
            static inline int32                 s_argc{ 0 };
            static inline utf8**                s_ppArgv{ nullptr };

            static void reportStatus( DWORD state, DWORD waitHint ) SW_REQUIRES_LOCK( s_statusMutex )
            {
                SERVICE_STATUS& status           = s_status._status;
                status.dwServiceType             = SERVICE_WIN32_OWN_PROCESS;
                status.dwCurrentState            = state;
                status.dwControlsAccepted        = state == SERVICE_RUNNING ? ( SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN ) : 0;
                status.dwWin32ExitCode           = s_exitCode == 0 ? NO_ERROR : ERROR_SERVICE_SPECIFIC_ERROR;
                status.dwServiceSpecificExitCode = static_cast<DWORD>( s_exitCode );
                status.dwWaitHint                = waitHint;
                ++status.dwCheckPoint;
                (void)SetServiceStatus( s_hStatus, &status );
            }

            static DWORD WINAPI onControl( DWORD control, DWORD, LPVOID, LPVOID )
            {
                const bool bStopRequest = control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_PRESHUTDOWN || control == SERVICE_CONTROL_SHUTDOWN;
                if ( bStopRequest )
                {
                    {
                        const ScopedLock lock{ s_statusMutex };
                        reportStatus( SERVICE_STOP_PENDING, s_status._stopWaitHintMilliseconds );
                    }
                    ShutdownSignal::request( ShutdownCause::ServiceStop );
                    return NO_ERROR;
                }
                return control == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
            }

            static void WINAPI serviceMain( DWORD, LPWSTR* )
            {
                s_hStatus = RegisterServiceCtrlHandlerExW( kServiceName, &onControl, nullptr );
                if ( s_hStatus == nullptr )
                    return;
                ShutdownSignal::setServiceMode( true );
                {
                    const ScopedLock lock{ s_statusMutex };
                    reportStatus( SERVICE_START_PENDING, kStartWaitHintMilliseconds );
                }
                // 기동을 마친 뒤 RUNNING 을 알려 오케스트레이터가 기동 실패와 성공을 구분하게 한다.
                // 기동 실패는 START_PENDING 에서 곧장 STOPPED + 종료 코드다.
                const int32      exitCode = ServerEntry::run( s_argc, s_ppArgv, []( uint32 stopTimeoutMilliseconds )
                     {
                    const ScopedLock lock{ s_statusMutex };
                    s_status._stopWaitHintMilliseconds = stopTimeoutMilliseconds; // RUNNING 을 알리기 전에 정한다. 정지는 그 뒤에야 온다
                    reportStatus( SERVICE_RUNNING, 0 );
                } );
                const ScopedLock lock{ s_statusMutex };
                s_exitCode = exitCode;
                reportStatus( SERVICE_STOPPED, 0 );
            }

            static int32 getExitCode()
            {
                const ScopedLock lock{ s_statusMutex };
                return s_exitCode;
            }

            /** @brief 작업 폴더를 실행 파일 폴더로 옮깁니다. */
            static void enterExecutableFolder()
            {
                const string executablePath = FileUtil::getExecutablePath().str();
                if ( executablePath.empty() )
                    return;
                (void)FileUtil::setCurrentPath( FileUtil::toDiskPath( PathText::getFolderPart( executablePath ) ) ); // 실패는 setCurrentPath 가 로그로 남긴다
            }
        };
    } // namespace

    optional<int32> WindowsServiceHost::runIfRequested( int32 argc, utf8* pArgv[] )
    {
        if ( CommandLine::isFlagGivenBeforeParse( argc, pArgv, CommandLineArgument::SERVICE ) == false )
            return nullopt;
        WindowsServiceHostInternal::enterExecutableFolder();
        WindowsServiceHostInternal::s_argc   = argc;
        WindowsServiceHostInternal::s_ppArgv = pArgv;
        SERVICE_TABLE_ENTRYW arrEntry[]      = {
            {const_cast<LPWSTR>( WindowsServiceHostInternal::kServiceName ), &WindowsServiceHostInternal::serviceMain},
            {                                                       nullptr,                                  nullptr}
        };
        if ( StartServiceCtrlDispatcherW( arrEntry ) == FALSE )
            return 2; // SCM 이 띄운 것이 아니다(콘솔에서 --service) — ERROR_FAILED_SERVICE_CONTROLLER_CONNECT
        return WindowsServiceHostInternal::getExitCode();
    }
} // namespace sw
