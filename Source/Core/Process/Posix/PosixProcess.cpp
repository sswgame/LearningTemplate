#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/Process/StandardInputReader.h"
#if defined( SW_PLATFORM_POSIX )
    #include "Core/Process/Posix/ScopedPipeSignalBlock.h"
#endif
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#if defined( SW_PLATFORM_POSIX )
    #include <cstdlib>
    #include <poll.h>
    #include <signal.h>
    #include <unistd.h>
    #if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        #include <cerrno>
        #include <csignal>
        #include <cstring>
        #include <ctime>
        #include <fcntl.h>
        #include <sched.h>
        #include <sys/prctl.h>
        #include <sys/syscall.h>
        #include <thread>
    #endif

namespace sw
{
    #if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
    namespace
    {
        struct PosixProcessInternal
        {
            static constexpr int32 kMaxDescriptorScan                 = 65536; ///< 닫을 기술자를 훑는 범위의 상한
            static constexpr int32 kExecFailedExitCode                = 127;   ///< exec 에 실패한 자식의 종료 코드(POSIX 셸 관례)
            static constexpr int32 kPosixSignalExitCodeBase           = 128;   ///< 시그널로 끝난 프로세스의 종료 코드는 128 + 시그널 번호다(POSIX 셸 관례)
            static constexpr int32 kPosixInputPollTimeoutMilliseconds = 100;   ///< 멈춤 요청을 다시 보는 간격

            /** @brief 파이프 서술자를 `Process` 의 `void*` 칸(`_pStdOutRead` · `_pStdInWrite`)에 담는 값입니다. 서술자 + 1 이라 0(nullptr)은 "없음" 이다. */
            static void* encodeDescriptor( int32 descriptor )
            {
                return reinterpret_cast<void*>( static_cast<intptr_t>( descriptor ) + 1 );
            }

            /** @brief `encodeDescriptor` 의 거꾸로입니다. */
            static int32 decodeDescriptor( void* pHandle )
            {
                return static_cast<int32>( reinterpret_cast<intptr_t>( pHandle ) - 1 );
            }

            /**
             * @brief 음수와 EINTR 을 돌려주는 시스템 호출 @p call 을 시그널에 끊기지 않을 때까지 다시 부릅니다. 마지막 결과를 돌려줍니다.
             * @details 할당 · 잠금이 없어 fork 뒤 자식 블록에서도 부른다(async-signal-safe 한 호출만 넘긴다).
             */
            template <typename Call>
            static auto retryOnInterrupt( Call call ) -> decltype( call() )
            {
                decltype( call() ) result = call();
                while ( result < 0 && errno == EINTR )
                {
                    result = call();
                }
                return result;
            }

            /** @brief 자식에서 닫을 서술자의 상한 — fork 전에 구한다(자식에서는 async-signal-safe 함수만 부른다). */
            static int32 getDescriptorLimit()
            {
                const int64 openMax = static_cast<int64>( sysconf( _SC_OPEN_MAX ) );
                return ( openMax <= 0 || openMax > kMaxDescriptorScan ) ? kMaxDescriptorScan : static_cast<int32>( openMax );
            }

            /**
             * @brief (자식에서) 표준 입출력 밖의 서술자를 전부 닫습니다. async-signal-safe 한 호출만 쓴다.
             * @details CLOEXEC 없이 열린 것(로그 파일 · 남의 파이프 · 소켓)이 exec 를 넘어 자식과 그 손자에게 그대로 간다 — 파이썬
             *          subprocess 의 기본값(close_fds)과 같은 이유다.
             */
            static void closeDescriptorsAboveStandardInChild( int32 descriptorMax, int32 keepDescriptor )
            {
                // 남길 하나(exec 오류 파이프 — CLOEXEC 라 exec 가 되면 저절로 닫힌다)를 빼고 닫는다.
                int32 closedFrom = 3;
        #if defined( SYS_close_range )
                const bool bRangeClosed = keepDescriptor < 3 ? syscall( SYS_close_range, 3U, ~0U, 0U ) == 0
                                                             : ( keepDescriptor == 3 || syscall( SYS_close_range, 3U, static_cast<uint32>( keepDescriptor - 1 ), 0U ) == 0 ) &&
                                                                   syscall( SYS_close_range, static_cast<uint32>( keepDescriptor + 1 ), ~0U, 0U ) == 0;
                if ( bRangeClosed )
                    closedFrom = descriptorMax;
        #endif
                for ( int32 descriptor = closedFrom; descriptor < descriptorMax; ++descriptor )
                {
                    if ( descriptor != keepDescriptor )
                        close( descriptor );
                }
            }

            /**
             * @brief exec 오류 파이프를 엽니다(CLOEXEC). 자식은 `chdir` · exec 가 지면 errno 를 써 넣고, exec 가 되면 쓰는 끝이 저절로 닫혀 부모는 EOF 를 읽는다.
             * @details 예전에는 자식이 `_exit( 127 )` 만 하고 부모는 true 를 돌려 없는 실행 파일도 "띄웠다" 였다(Process.h 계약 · Windows 와 갈렸다).
             *          언리얼 Unix `CreateProc`(posix_spawn) · Chromium 의 CLOEXEC 오류 파이프와 같은 자리다.
             */
            [[nodiscard]] static bool openExecErrorPipe( int32 ( &outArrFd )[2] )
            {
                if ( pipe2( outArrFd, O_CLOEXEC ) == 0 )
                    return true;
                outArrFd[0] = -1;
                outArrFd[1] = -1;
                return false;
            }

            /** @brief (자식에서) errno 를 오류 파이프에 쓰고 끝냅니다. async-signal-safe 함수만 쓴다. */
            [[noreturn]] static void exitWithExecError( int32 errorFd )
            {
                const int32 errorCode = errno;
                if ( errorFd >= 0 )
                {
                    (void)retryOnInterrupt( [&]()
                    { return write( errorFd, &errorCode, sizeof( errorCode ) ); } );
                }
                _exit( kExecFailedExitCode );
            }

            /**
             * @brief (부모에서) 오류 파이프의 읽는 끝을 다 읽고 닫습니다. 자식이 exec 했으면(EOF) 0, 실패했으면 그 errno 입니다.
             */
            [[nodiscard]] static int32 readExecError( int32 readFd )
            {
                int32         errorCode = 0;
                const ssize_t bytesRead = retryOnInterrupt( [&]()
                { return read( readFd, &errorCode, sizeof( errorCode ) ); } );
                close( readFd );
                return bytesRead == static_cast<ssize_t>( sizeof( errorCode ) ) ? errorCode : 0;
            }

            /** @brief `waitpid` 가 준 상태를 종료 코드로 바꿉니다. 시그널로 죽었으면 셸 규약대로 128 + 시그널 번호입니다. 끝나지 않은 상태(멈춤 · 재개)면 없음입니다. */
            static optional<int32> toExitCode( int32 status )
            {
                if ( WIFEXITED( status ) )
                    return static_cast<int32>( WEXITSTATUS( status ) );
                if ( WIFSIGNALED( status ) )
                    return kPosixSignalExitCodeBase + static_cast<int32>( WTERMSIG( status ) );
                return nullopt;
            }

            /**
             * @brief @p listPid 가운데 하나라도 끝나거나(좀비가 되면 끝난 것이다) @p timeout 이 지날 때까지 잠듭니다. 끝난 것이 있으면 true 입니다(거두지 않는다).
             * @details pidfd(Linux 5.3)는 그 프로세스가 끝나면 읽을 수 있게 된다. 제 자식이 아니어도(분리 실행한 손자) 열리므로 `kill( pid, 0 )` 을 간격마다 묻지 않는다.
             *          이미 사라진 pid(ESRCH)는 끝난 것이다. pidfd 를 열지 못한 pid(옛 커널 · seccomp)는 오류를 남기고 빼며, 남은 것이 없으면 시한까지 자고 false 다.
             */
            [[nodiscard]] static bool waitForAnyProcessExit( const vector<pid_t>& listPid, Duration timeout )
            {
                vector<pollfd> listPoll;
                listPoll.reserve( listPid.size() );
                bool bExited = false;
                for ( const pid_t pid : listPid )
                {
                    const int32 pidFd = static_cast<int32>( syscall( SYS_pidfd_open, pid, 0 ) );
                    if ( pidFd >= 0 )
                        listPoll.push_back( pollfd{ pidFd, POLLIN, 0 } );
                    else if ( errno == ESRCH )
                        bExited = true;
                    else
                        SW_LOG_ERROR_ID( "PosixProcess.PidfdOpenFailed", "pid %# 의 pidfd 를 열지 못했다(errno %#) - 그 프로세스의 끝을 기다릴 수 없다", static_cast<int32>( pid ), errno );
                }
                const MonotonicNanoseconds deadline = MonotonicClock::now() + timeout;
                while ( bExited == false )
                {
                    const int32 readyCount = poll( listPoll.data(), static_cast<nfds_t>( listPoll.size() ), ( deadline - MonotonicClock::now() ).toWaitMilliseconds() );
                    if ( readyCount > 0 )
                        bExited = true;
                    else if ( readyCount == 0 || errno != EINTR )
                        break; // 시한이 지났거나 poll 이 실패했다
                }
                for ( const pollfd& entry : listPoll )
                {
                    close( entry.fd );
                }
                return bExited;
            }

            /** @brief fork 전에 만들어 두는 exec 재료입니다 — 찾은 실행 파일 경로와 `execv` 에 줄 인자 포인터 배열(nullptr 로 끝난다). 자식에서는 할당하지 않는다. */
            struct ExecImage
            {
                string              _path;
                vector<const utf8*> _listArgumentPointer;            ///< `Process::Command` 의 글을 가리킨다 — 그 명령이 exec 까지 살아 있어야 한다
                vector<string>      _listEnvironmentText;            ///< 덮어쓴 환경의 `이름=값` 글(`_bOverridesEnvironment` 일 때만 쓴다)
                vector<const utf8*> _listEnvironmentPointer;         ///< `_listEnvironmentText` 를 가리키는 `execve` 의 envp(nullptr 로 끝난다)
                bool                _bOverridesEnvironment{ false }; ///< false 면 `execv` 로 이 프로세스의 환경을 그대로 물려준다
            };

            /**
             * @brief 이 프로세스의 환경에 @p listEntry 를 덮어쓴 envp 를 fork 전에 @p inoutImage 에 만듭니다. 이름은 `Process::validateLaunchRequest` 가 먼저 검사했다.
             * @details `environ` 을 읽는 곳은 여기뿐이다(`getenv` 계열은 `Process::tryReadEnvironment` 가 맡는다) — 환경 전체를 복사해야 하는 일이라 이름 하나를 묻는 그쪽 API 로는 못 한다.
             */
            static void prepareEnvironmentOverride( const vector<Process::EnvironmentEntry>& listEntry, ExecImage& inoutImage )
            {
                inoutImage._bOverridesEnvironment = false;
                if ( listEntry.empty() )
                    return;
                inoutImage._listEnvironmentText.clear();
                for ( const utf8* const* ppLine = environ; ppLine != nullptr && *ppLine != nullptr; ++ppLine )
                {
                    const string line( *ppLine );
                    bool         bOverridden = false;
                    for ( const Process::EnvironmentEntry& entry : listEntry )
                    {
                        const size_t nameLength   = entry._name.size();
                        const bool   bLongEnough  = line.size() > nameLength;
                        const bool   bNameMatches = bLongEnough && strncmp( line.c_str(), entry._name.c_str(), nameLength ) == 0;
                        if ( bNameMatches && line[nameLength] == '=' )
                            bOverridden = true;
                    }
                    if ( bOverridden == false )
                        inoutImage._listEnvironmentText.push_back( line );
                }
                for ( const Process::EnvironmentEntry& entry : listEntry )
                {
                    string text = entry._name; // 고정 버퍼로 지으면 긴 값(PATH · LD_LIBRARY_PATH)이 말없이 잘린 채 자식에게 간다
                    text += '=';
                    text += entry._value;
                    inoutImage._listEnvironmentText.push_back( std::move( text ) );
                }
                inoutImage._listEnvironmentPointer.clear();
                for ( const string& line : inoutImage._listEnvironmentText )
                {
                    inoutImage._listEnvironmentPointer.push_back( line.c_str() );
                }
                inoutImage._listEnvironmentPointer.push_back( nullptr );
                inoutImage._bOverridesEnvironment = true;
            }

            /**
             * @brief (자식에서) @p image 를 exec 합니다 — 환경을 덮어썼으면 `execve`, 아니면 `execv`. 성공하면 돌아오지 않고 실패하면 errno 를 남기고 돌아옵니다.
             * @details exec 앞에서 부모가 무시로 바꾼 SIGPIPE 를 기본으로 되돌린다(exec 는 처리기는 기본으로 돌리지만 무시(SIG_IGN)는 물려준다). 서버의 종료 신호 설치가
             *          소켓 때문에 SIGPIPE 를 프로세스 전체에서 무시하므로, 그대로 두면 띄운 자식이 닫힌 파이프에 써도 죽지 않고 EPIPE 만 받는다
             *          (언리얼 Unix `CreateProc` 의 `POSIX_SPAWN_SETSIGDEF` 와 같은 자리). `signal` 은 async-signal-safe 다.
             */
            static void execImage( const ExecImage& image )
            {
                (void)signal( SIGPIPE, SIG_DFL );
                utf8* const* ppArgument = const_cast<utf8* const*>( image._listArgumentPointer.data() );
                if ( image._bOverridesEnvironment )
                    execve( image._path.c_str(), ppArgument, const_cast<utf8* const*>( image._listEnvironmentPointer.data() ) );
                else
                    execv( image._path.c_str(), ppArgument );
            }

            /**
             * @brief @p command 를 exec 재료로 바꿉니다. PATH 에서 찾지 못하면 오류를 남기고 false 입니다(빈 실행 파일은 `Process::validateLaunchRequest` 가 먼저 거절했다).
             * @details 셸을 거치지 않으므로 PATH 검색도 여기서 한다(`execvp` 는 async-signal-safe 목록에 없어 fork 뒤에 부르지 않는다).
             *          경로 명령(`Process::Command::at`)은 그대로 쓰고, 이름 명령(`fromSearchPath`)만 PATH 에서 찾는다. PATH 가 없으면 찾지 않고 진다(기본 PATH 로 대신하지 않는다).
             */
            [[nodiscard]] static bool preparePosixExec( const Process::Command& command, ExecImage& outImage )
            {
                outImage._listArgumentPointer.clear();
                outImage._path.clear();
                if ( command._bSearchPath == false )
                {
                    outImage._path = command._executable;
                }
                else if ( command._executable.find( '/' ) != string::npos )
                {
                    SW_LOG_ERROR_ID( "PosixProcess.SearchPathCommandHolds", "Search-path command '%#' holds a path - use Process::Command::at", command._executable );
                    return false;
                }
                else
                {
                    string searchPath;
                    if ( Process::tryReadEnvironmentNonEmpty( "PATH", searchPath ) )
                    {
                        outImage._path = Process::Command::findInSearchPath( command._executable, searchPath, []( const string& path )
                        { return access( path.c_str(), X_OK ) == 0; } );
                    }
                    if ( outImage._path.empty() )
                    {
                        SW_LOG_ERROR_ID( "Process.LaunchFailed", "Executable '%#' was not found in PATH", command._executable );
                        return false;
                    }
                }
                outImage._listArgumentPointer.reserve( command._listArgument.size() + 2 );
                outImage._listArgumentPointer.push_back( command._executable.c_str() );
                for ( const string& argument : command._listArgument )
                {
                    outImage._listArgumentPointer.push_back( argument.c_str() );
                }
                outImage._listArgumentPointer.push_back( nullptr );
                return true;
            }

            /** @brief 파이프 서술자 한 쌍에서 열린 것을 닫습니다(열리지 않은 쌍은 -1 이다). */
            static void closeLaunchPipePair( int32 ( &inoutArrFd )[2] )
            {
                if ( inoutArrFd[0] >= 0 )
                    close( inoutArrFd[0] );
                if ( inoutArrFd[1] >= 0 )
                    close( inoutArrFd[1] );
                inoutArrFd[0] = -1;
                inoutArrFd[1] = -1;
            }

            /**
             * @brief 출력 파이프와 표준 입력 파이프(@p bPipeInput 일 때만)를 엽니다. 실패하면 연 것을 닫고 false 입니다.
             * @details 파이프는 exec 를 넘지 않게 연다. 다른 스레드가 거의 동시에 띄운 자식이 이 파이프를 물려받으면, 이쪽의 읽기는 자기 자식이
             *          끝나도 EOF 를 못 받고 남의 자식이 끝날 때까지 막힌다. 자식 쪽에서 쓸 끝은 `runLaunchedChild` 의 `dup2` 가 표준 출력으로 옮기며
             *          CLOEXEC 를 해제하므로 그대로 넘어간다. 표준 입력은 끄면 자식이 /dev/null 을 받는다 — 서버 같은 자식이 이 프로세스의 표준 입력을 가로채지 않게.
             */
            [[nodiscard]] static bool openLaunchPipes( bool bPipeInput, const utf8* pCommand, int32 ( &outArrOutputFd )[2], int32 ( &outArrInputFd )[2] )
            {
                outArrOutputFd[0]      = -1;
                outArrOutputFd[1]      = -1;
                outArrInputFd[0]       = -1;
                outArrInputFd[1]       = -1;
                const bool bPipeOpened = pipe2( outArrOutputFd, O_CLOEXEC ) == 0;
                if ( bPipeOpened == false )
                {
                    outArrOutputFd[0] = -1;
                    outArrOutputFd[1] = -1;
                    SW_LOG_ERROR_ID( "PosixProcess.PipeFailedCommand", "pipe() failed for command: %#", pCommand );
                    return false;
                }
                if ( bPipeInput && pipe2( outArrInputFd, O_CLOEXEC ) != 0 )
                {
                    closeLaunchPipePair( outArrOutputFd );
                    SW_LOG_ERROR_ID( "PosixProcess.PipeStdinFailedCommand", "pipe() (stdin) failed for command: %#", pCommand );
                    return false;
                }
                return true;
            }

            /**
             * @brief (자식에서) 파이프를 표준 입출력에 잇고 @p image 를 셸 없이 exec 합니다. 돌아오지 않습니다.
             * @details 여기서부터 exec 까지는 async-signal-safe 한 함수만 부른다. fork 는 부모의 스레드를 하나만 데려오지만
             *          뮤텍스는 통째로 복사되므로, 다른 스레드가 잡고 있던 락(로거의 락이 대표적이다)은 영원히 잠긴 채로 남는다.
             *          여기서 로그를 찍거나 할당을 하면 그대로 멈춘다.
             */
            [[noreturn]] static void runLaunchedChild( const int32 ( &arrPipeFd )[2], const int32 ( &arrInputFd )[2], int32 errorFd, int32 descriptorMax, const utf8* pWorkingFolder,
                                                       const ExecImage& image, pid_t endWithParentPid )
            {
                // 부모와 함께 끝낼 자식이다(감사 E-15) — 부모가 죽으면 커널이 SIGKILL 을 보낸다. fork 와 이 줄 사이에 부모가 이미 죽었으면 신호가 오지 않으니 스스로 끝낸다.
                if ( endWithParentPid > 0 )
                {
                    if ( prctl( PR_SET_PDEATHSIG, SIGKILL ) != 0 || getppid() != endWithParentPid )
                        _exit( 1 );
                }
                close( arrPipeFd[0] );
                // 표준 에러를 표준 출력에 합친다. `Process::OutputDelegate` 가 약속한 대로다(빌드 로그는 두 스트림이 원래 순서대로
                // 섞여야 읽을 수 있다).
                dup2( arrPipeFd[1], STDOUT_FILENO );
                dup2( arrPipeFd[1], STDERR_FILENO );
                close( arrPipeFd[1] );
                if ( arrInputFd[0] >= 0 )
                {
                    dup2( arrInputFd[0], STDIN_FILENO );
                    close( arrInputFd[0] );
                    close( arrInputFd[1] );
                }
                else
                {
                    const int32 nullFd = open( "/dev/null", O_RDONLY );
                    if ( nullFd >= 0 )
                        dup2( nullFd, STDIN_FILENO );
                }

                closeDescriptorsAboveStandardInChild( descriptorMax, errorFd );

                // 자기만의 프로세스 그룹을 갖게 한다. `terminate` 가 그룹째 죽여야 자식이 띄운 손자 프로세스(cmake 가 띄운 컴파일러)까지
                // 멈춘다. 자식만 죽이면 손자는 계속 돌면서 파이프를 붙들고 있다.
                setpgid( 0, 0 );

                if ( pWorkingFolder != nullptr && chdir( pWorkingFolder ) != 0 )
                    exitWithExecError( errorFd );

                execImage( image );
                exitWithExecError( errorFd ); // exec 가 실패했을 때만 여기에 온다
            }
        };
    } // namespace

    void Process::shutdown()
    {
        closeInput();
        if ( _pStdOutRead != nullptr )
        {
            close( PosixProcessInternal::decodeDescriptor( _pStdOutRead ) );
            _pStdOutRead = nullptr;
        }

        // 자식을 거둔 뒤 놓는다(언리얼 FProcState 와 같다). 예전에는 도는 자식을 분리해, 그 자식이 나중에 끝나면 이 프로세스가 끝날 때까지
        // 좀비로 남았다(에디터 · 서버는 오래 산다). 기다리지 않을 실행은 `launchDetached`(두 번 fork — init 이 거둔다)다. 파이프는 위에서 닫았다.
        const pid_t childPid = static_cast<pid_t>( _processID.load() );
        if ( childPid > 0 && _bEndWithParent )
        {
            // 부모와 함께 끝낼 자식은 놓을 때 그룹째 끝낸다 — Windows 의 KILL_ON_JOB_CLOSE 와 같은 뜻(감사 E-15)
            kill( -childPid, SIGKILL );
            int32 status = 0;
            (void)PosixProcessInternal::retryOnInterrupt( [&]()
            { return waitpid( childPid, &status, 0 ); } );
        }
        else if ( childPid > 0 )
        {
            int32 status = 0;
            if ( waitpid( childPid, &status, WNOHANG ) == 0 )
            {
                if ( _releaseMode == ReleaseMode::Terminate )
                {
                    (void)terminate();
                }
                else
                {
                    SW_LOG_WARNING_ID( "Process.WaitingOnRelease", "Releasing a running child (pid %#) - waiting for it to exit; call terminate() first or launch with Process::ReleaseMode::Terminate",
                                       static_cast<int32>( childPid ) );
                }
                (void)PosixProcessInternal::retryOnInterrupt( [&]()
                { return waitpid( childPid, &status, 0 ); } );
            }
        }
        _bEndWithParent = false;

        _bufferedOutput.clear();
        _pNativeHandle = nullptr;
        _processID.store( 0 );
    }

    bool Process::launch( const Command& command, const Params& params )
    {
        shutdown();
        _releaseMode = params._releaseMode;
        if ( validateLaunchRequest( command, params ) == false )
            return false;
        // PR_SET_PDEATHSIG 는 부모 프로세스가 아니라 fork 를 부른 스레드가 끝날 때 신호를 보낸다. 프로세스 내내 사는 주 스레드(tid == pid)에서만 띄운다 —
        // 짧게 사는 스레드에서 띄우면 그 스레드가 끝날 때 살아 있는 프로세스의 자식이 SIGKILL 을 받는다.
        if ( params._bEndWithParent && static_cast<pid_t>( syscall( SYS_gettid ) ) != getpid() )
        {
            SW_LOG_ERROR_ID( "PosixProcess.EndWithParentOffMainThread", "A child that ends with its parent must be launched from the main thread (the death signal follows the launching thread): %#",
                             command.toCommandLine() );
            return false;
        }

        // 자식에게 넘길 문자열은 fork 전에 만들어 둔다. 자식 블록(`runLaunchedChild`)에서는 할당을 하지 않는다.
        PosixProcessInternal::ExecImage image;
        if ( PosixProcessInternal::preparePosixExec( command, image ) == false )
            return false;
        PosixProcessInternal::prepareEnvironmentOverride( params._listEnvironment, image );
        const string commandLine    = command.toCommandLine(); // 로그용
        const utf8*  pCommand       = commandLine.c_str();
        const utf8*  pWorkingFolder = params._workingFolder.empty() ? nullptr : params._workingFolder.c_str();

        int32 arrPipeFd[2];
        int32 arrInputFd[2];
        if ( PosixProcessInternal::openLaunchPipes( params._bPipeStandardInput, pCommand, arrPipeFd, arrInputFd ) == false )
            return false;

        int32 arrErrorFd[2];
        if ( PosixProcessInternal::openExecErrorPipe( arrErrorFd ) == false )
        {
            PosixProcessInternal::closeLaunchPipePair( arrPipeFd );
            PosixProcessInternal::closeLaunchPipePair( arrInputFd );
            SW_LOG_ERROR_ID( "PosixProcess.PipeFailedCommand", "pipe() failed for command: %#", pCommand );
            return false;
        }

        const int32 descriptorMax    = PosixProcessInternal::getDescriptorLimit();
        const pid_t endWithParentPid = params._bEndWithParent ? getpid() : 0; // 자식이 fork 뒤에 부모가 바뀌었는지 견준다

        const pid_t childPid = fork();
        if ( childPid < 0 )
        {
            PosixProcessInternal::closeLaunchPipePair( arrPipeFd );
            PosixProcessInternal::closeLaunchPipePair( arrInputFd );
            PosixProcessInternal::closeLaunchPipePair( arrErrorFd );
            SW_LOG_ERROR_ID( "PosixProcess.ForkFailedCommand", "fork() failed for command: %#", pCommand );
            return false;
        }

        if ( childPid == 0 )
        {
            close( arrErrorFd[0] );
            PosixProcessInternal::runLaunchedChild( arrPipeFd, arrInputFd, arrErrorFd[1], descriptorMax, pWorkingFolder, image, endWithParentPid );
        }

        // ---- 부모 ----
        close( arrErrorFd[1] );
        const int32 execError = PosixProcessInternal::readExecError( arrErrorFd[0] ); // exec 가 되거나 질 때까지만 막힌다
        if ( execError != 0 )
        {
            PosixProcessInternal::closeLaunchPipePair( arrPipeFd );
            PosixProcessInternal::closeLaunchPipePair( arrInputFd );
            int32 status = 0;
            (void)PosixProcessInternal::retryOnInterrupt( [&]()
            { return waitpid( childPid, &status, 0 ); } );
            SW_LOG_ERROR_ID( "Process.LaunchFailed", "Could not start '%#' (%#): %#", image._path, strerror( execError ), pCommand );
            return false;
        }
        close( arrPipeFd[1] );
        if ( arrInputFd[0] >= 0 )
        {
            close( arrInputFd[0] );
            _pStdInWrite = PosixProcessInternal::encodeDescriptor( arrInputFd[1] );
        }

        // 자식과 부모 중 누가 먼저 도는지는 정해져 있지 않다. 그래서 그룹 설정은 양쪽에서 부른다(먼저 도는 쪽이
        // 이기고, 나중 것은 조용히 실패한다). POSIX 가 권하는 관용구다.
        setpgid( childPid, childPid );

        _pStdOutRead    = PosixProcessInternal::encodeDescriptor( arrPipeFd[0] );
        _bEndWithParent = params._bEndWithParent;
        _pNativeHandle  = reinterpret_cast<void*>( static_cast<uintptr_t>( childPid ) );
        _processID.store( static_cast<int32>( childPid ) );
        return true;
    }

    optional<Process::DetachedID> Process::launchDetached( const Command& command, const Params& params )
    {
        PosixProcessInternal::ExecImage image;
        if ( validateDetachedLaunchRequest( command, params ) == false || PosixProcessInternal::preparePosixExec( command, image ) == false )
            return nullopt;
        const string commandLine    = command.toCommandLine(); // 로그용
        const utf8*  pCommand       = commandLine.c_str();
        const utf8*  pWorkingFolder = params._workingFolder.empty() ? nullptr : params._workingFolder.c_str();
        const int32  descriptorMax  = PosixProcessInternal::getDescriptorLimit();

        int32 arrErrorFd[2];
        if ( PosixProcessInternal::openExecErrorPipe( arrErrorFd ) == false )
        {
            SW_LOG_ERROR_ID( "PosixProcess.PipeFailedCommand", "pipe() failed for command: %#", pCommand );
            return nullopt;
        }
        // 가운데가 손자의 pid 를 부모에게 넘기는 관 — 손자는 표준 입출력 위의 서술자를 모두 닫아 물려받지 않는다.
        int32 arrPidFd[2];
        if ( PosixProcessInternal::openExecErrorPipe( arrPidFd ) == false )
        {
            PosixProcessInternal::closeLaunchPipePair( arrErrorFd );
            SW_LOG_ERROR_ID( "PosixProcess.PipeFailedCommand", "pipe() failed for command: %#", pCommand );
            return nullopt;
        }

        // 두 번 fork 한다 — 가운데 프로세스는 손자를 띄우자마자 끝나고 여기서 바로 거둔다. 손자의 부모는 init 이 되어 끝나도
        // 좀비로 남지 않고, 이 프로세스는 손자가 언제 끝나든 기다리지 않는다. 손자의 exec 실패는 오류 파이프로 돌아온다.
        const pid_t middlePid = fork();
        if ( middlePid < 0 )
        {
            PosixProcessInternal::closeLaunchPipePair( arrErrorFd );
            PosixProcessInternal::closeLaunchPipePair( arrPidFd );
            SW_LOG_ERROR_ID( "PosixProcess.ForkFailedDetachedCommand", "fork() failed for detached command: %#", pCommand );
            return nullopt;
        }

        if ( middlePid == 0 )
        {
            // ---- 가운데 · 손자: exec 까지 async-signal-safe 한 함수만 ----
            setsid();
            close( arrErrorFd[0] );
            close( arrPidFd[0] );
            const pid_t grandchildPid = fork();
            if ( grandchildPid != 0 )
            {
                (void)PosixProcessInternal::retryOnInterrupt( [&]()
                { return write( arrPidFd[1], &grandchildPid, sizeof( grandchildPid ) ); } );
                _exit( grandchildPid < 0 ? PosixProcessInternal::kExecFailedExitCode : 0 );
            }

            const int32 nullFd = open( "/dev/null", O_RDWR );
            if ( nullFd >= 0 )
            {
                dup2( nullFd, STDIN_FILENO );
                dup2( nullFd, STDOUT_FILENO );
                dup2( nullFd, STDERR_FILENO );
            }
            PosixProcessInternal::closeDescriptorsAboveStandardInChild( descriptorMax, arrErrorFd[1] );

            if ( pWorkingFolder != nullptr && chdir( pWorkingFolder ) != 0 )
                PosixProcessInternal::exitWithExecError( arrErrorFd[1] );
            PosixProcessInternal::execImage( image );
            PosixProcessInternal::exitWithExecError( arrErrorFd[1] );
        }
        close( arrErrorFd[1] );
        close( arrPidFd[1] );

        int32         status        = 0;
        const pid_t   reaped        = PosixProcessInternal::retryOnInterrupt( [&]()
        { return waitpid( middlePid, &status, 0 ); } );
        const bool    bForked       = reaped == middlePid && WIFEXITED( status ) && WEXITSTATUS( status ) == 0;
        pid_t         grandchildPid = 0;
        const ssize_t pidBytes      = PosixProcessInternal::retryOnInterrupt( [&]()
        { return read( arrPidFd[0], &grandchildPid, sizeof( grandchildPid ) ); } );
        close( arrPidFd[0] );
        const int32 execError = PosixProcessInternal::readExecError( arrErrorFd[0] ); // 손자가 exec 하거나 질 때까지 — 가운데는 이미 끝나 쓰는 끝을 놓았다
        const bool  bLaunched = bForked && execError == 0;
        const bool  bPidRead  = pidBytes == static_cast<ssize_t>( sizeof( grandchildPid ) ) && grandchildPid > 0;
        if ( bLaunched == false || bPidRead == false )
        {
            SW_LOG_ERROR_ID( "Process.LaunchDetachedFailed", "Failed to launch detached command (%#): %#", execError != 0 ? strerror( execError ) : "fork failed", pCommand );
            return nullopt;
        }
        return Process::DetachedID{ static_cast<uint32>( grandchildPid ) };
    }

    bool Process::waitForDetachedExit( DetachedID id, uint32 timeoutMilliseconds )
    {
        // 손자의 부모는 init 이라 waitpid 로 기다릴 수 없다 — pidfd 가 끝남을 알린다. pidfd 를 열지 못한 실행은 시한 뒤 init 이 거뒀는지(ESRCH)로 답한다.
        const pid_t pid = static_cast<pid_t>( id._value );
        if ( PosixProcessInternal::waitForAnyProcessExit( { pid }, Duration::fromMilliseconds( timeoutMilliseconds ) ) )
            return true;
        return kill( pid, 0 ) != 0 && errno == ESRCH;
    }

    bool Process::launchURLPlatform( string_view url )
    {
        return launchDetached( Process::Command::fromSearchPath( "xdg-open", { string( url ) } ) ).has_value();
    }

    bool Process::showInFileManager( string_view filePath )
    {
        // 리눅스 파일 관리자에는 "선택한 채로 열기" 표준이 없다 — 그 폴더를 연다. Process 는 File 보다 아래 층이라 FileUtil 을 쓰지 않는다.
        const size_t separatorIndex = filePath.find_last_of( '/' );
        string       directory      = separatorIndex == string_view::npos ? string( "." ) : string( filePath.substr( 0, separatorIndex == 0 ? 1 : separatorIndex ) );
        // `-` 로 시작하는 상대 경로는 xdg-open 이 옵션으로 읽는다. 절대 경로가 아니면 `./` 를 붙여 이름으로 읽게 한다.
        if ( directory.front() != '/' )
            directory.insert( 0, "./" );
        return launchDetached( Process::Command::fromSearchPath( "xdg-open", { directory } ) ).has_value();
    }

    size_t Process::readOutputBytes( utf8* pBuffer, size_t capacity )
    {
        const int32 descriptor = PosixProcessInternal::decodeDescriptor( _pStdOutRead );
        for ( ;; )
        {
            const ssize_t bytesRead = read( descriptor, pBuffer, capacity );
            if ( bytesRead > 0 )
                return static_cast<size_t>( bytesRead );
            if ( bytesRead < 0 && errno == EINTR )
                continue;
            return 0;
        }
    }

    expected<int32> Process::waitForExit()
    {
        // pid 는 한 번만 읽어 지역 변수에 담는다. 아래 `terminate` 주석과 같은 이유다.
        const pid_t childPid = static_cast<pid_t>( _processID.load() );
        if ( childPid <= 0 )
            return unexpected( Error{ Error::Type::NotFound, "there is no child process to wait for (never launched or already reaped)" } );

        int32       status = 0;
        const pid_t reaped = PosixProcessInternal::retryOnInterrupt( [&]()
        { return waitpid( childPid, &status, 0 ); } );

        // 거둔 뒤에는 pid 를 놓는다. 그 번호는 OS 가 곧 다른 프로세스에 준다. 계속 들고 있으면 언젠가 소멸자의
        // `waitpid` 가 다른(정확히는 이 프로세스가 나중에 띄운 다른) 자식을 거둬, 그쪽의 `waitForExit` 에서 종료 코드를
        // 빼앗는다.
        _processID.store( 0 );
        _pNativeHandle = nullptr;

        if ( reaped < 0 )
            return unexpected( Error{ Error::Type::ExternalFailure, "waitpid failed on the child process" } );
        const optional<int32> exitCode = PosixProcessInternal::toExitCode( status );
        if ( exitCode.has_value() == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "waitpid returned a status that is neither an exit nor a signal" } );
        return *exitCode;
    }

    bool Process::terminate( int32 /*exitCode*/ )
    {
        // POSIX 는 자식의 종료 코드를 정할 수 없다. 시그널로 죽이고, `waitForExit` 은 128 + 시그널 번호를 준다.

        // pid 를 한 번만 읽어 지역 변수에 담는다. 이 함수는 다른 스레드가 `readOutputLine` · `waitForExit` 을 도는
        // 중에 불린다(`ModuleCompiler::cancel` 이 UI 스레드에서 그렇게 부른다). 확인한 뒤에 `waitForExit` 이 `_processID` 를
        // 0 으로 만들면 아래 `kill( -_processID, … )` 이 `kill( 0, … )` 이 되는데, 그것은 **이 프로세스 자신의 그룹에
        // SIGKILL 을 보내는 것**이다. 에디터가 통째로 죽는다. 지역 변수에 담아 두면 그 틈이 아예 없다.
        const pid_t childPid = static_cast<pid_t>( _processID.load() );
        if ( childPid <= 0 )
            return false;

        // 그룹 전체에 보낸다. 자식이 손자 프로세스를 띄웠다면(cmake → 컴파일러) 그것까지 죽는다.
        if ( kill( -childPid, SIGKILL ) != 0 && kill( childPid, SIGKILL ) != 0 )
        {
            SW_LOG_WARNING_ID( "PosixProcess.KillSIGKILLFailedPid", "kill(SIGKILL) failed for pid %#", static_cast<int32>( childPid ) );
            return false;
        }

        // 아직 죽지 않았을 수 있다. Windows 의 `TerminateProcess` 와 같은 요청이다. 확실히 하려면 호출하는 쪽이
        // `waitForExit` 으로 기다린다.
        return true;
    }

    bool Process::writeInput( string_view text )
    {
        if ( _pStdInWrite == nullptr )
            return false;
        // 자식이 먼저 끝났으면 쓰기가 SIGPIPE 를 낸다.
        ScopedPipeSignalBlock pipeSignalBlock;
        const int32           descriptor = PosixProcessInternal::decodeDescriptor( _pStdInWrite );
        size_t                written    = 0;
        while ( written < text.size() )
        {
            const ssize_t chunk = write( descriptor, text.data() + written, text.size() - written );
            if ( chunk < 0 && errno == EINTR )
                continue;
            if ( chunk <= 0 )
            {
                if ( chunk < 0 )
                    pipeSignalBlock.consumeBrokenPipeSignal( errno );
                return false;
            }
            written += static_cast<size_t>( chunk );
        }
        return true;
    }

    void Process::closeInput()
    {
        if ( _pStdInWrite != nullptr )
        {
            close( PosixProcessInternal::decodeDescriptor( _pStdInWrite ) );
            _pStdInWrite = nullptr;
        }
    }

    bool Process::requestStop()
    {
        const pid_t childPid = static_cast<pid_t>( _processID.load() );
        return childPid > 0 && ( kill( -childPid, SIGTERM ) == 0 || kill( childPid, SIGTERM ) == 0 );
    }

    bool Process::waitForAnyExit( const vector<const Process*>& listProcess, Duration timeout )
    {
        if ( listProcess.empty() )
            return false;
        vector<pid_t> listPid;
        listPid.reserve( listProcess.size() );
        for ( const Process* pProcess : listProcess )
        {
            const pid_t childPid = static_cast<pid_t>( pProcess->_processID.load() );
            if ( childPid <= 0 )
                return true; // 띄우지 않았거나 이미 거뒀다
            listPid.push_back( childPid );
        }
        return PosixProcessInternal::waitForAnyProcessExit( listPid, timeout );
    }

    bool Process::isRunning() const
    {
        const pid_t childPid = static_cast<pid_t>( _processID.load() );
        if ( childPid <= 0 )
            return false;

        // 핵심은 `WNOWAIT` 이다. 회수하지 않고 묻는다. `waitpid(WNOHANG)` 로 물으면 끝난 자식을 그 자리에서 회수해
        // 버려서, 이어서 부르는 `waitForExit` 이 종료 코드를 영영 받지 못한다.
        siginfo_t info{};
        info.si_pid = 0;
        if ( waitid( P_PID, static_cast<id_t>( childPid ), &info, WEXITED | WNOHANG | WNOWAIT ) != 0 )
            return false; // 물을 수 없다. 이미 거뒀거나 이 프로세스의 자식이 아니다

        return info.si_pid == 0; // 0 이면 아직 끝나지 않았다
    }

    int32 Process::getCurrentProcessID()
    {
        return static_cast<int32>( ::getpid() );
    }

    void Process::exitImmediately( int32 exitCode )
    {
        ::_exit( exitCode );
    }

    string Process::getHostName()
    {
        utf8 arrBuffer[constant::buffer::kMax256]{};
        if ( ::gethostname( arrBuffer, sizeof( arrBuffer ) - 1 ) != 0 )
            return {};
        return string( arrBuffer );
    }

    uint32 Process::getUsableProcessorCount()
    {
        uint32    count = 0;
        cpu_set_t set;
        CPU_ZERO( &set );
        if ( sched_getaffinity( 0, sizeof( set ), &set ) == 0 )
            count = static_cast<uint32>( CPU_COUNT( &set ) );
        if ( count == 0 )
            count = std::thread::hardware_concurrency();
        // 도커 `--cpus` 의 몫은 친화도 마스크에 보이지 않는다. .NET `Environment.ProcessorCount` 처럼 몫을 올림해 친화도 수로 자른다(내림하면 1.5 CPU 몫의 반을 놀린다).
        // 언리얼 `FPlatformMisc::NumberOfCores` 는 문서상 하드웨어 코어 수라 이 몫을 보지 않는다.
        string procSelfText;
        if ( readKernelFile( "/proc/self/cgroup", procSelfText ) == ReadResult::Read )
        {
            const optional<uint32> processorLimit = ControlGroup::findProcessorLimit( procSelfText, &Process::readKernelFile );
            if ( processorLimit.has_value() && *processorLimit < count )
                count = *processorLimit;
        }
        return count == 0 ? 1 : count;
    }

    optional<uint64> Process::readMemoryLimit()
    {
        string procSelfText;
        if ( readKernelFile( "/proc/self/cgroup", procSelfText ) != ReadResult::Read )
            return nullopt;
        return ControlGroup::findMemoryLimit( procSelfText, &Process::readKernelFile );
    }

    ReadResult Process::readKernelFile( string_view path, string& outText )
    {
        constexpr size_t kMaxKernelFileBytes = constant::memory::kBytesPerMegabyte; // 값 파일은 수십 바이트, /proc/self/status 도 몇 KB 다
        outText.clear();
        const string pathText( path );
        const int32  descriptor = PosixProcessInternal::retryOnInterrupt( [&]()
        { return ::open( pathText.c_str(), O_RDONLY | O_CLOEXEC ); } );
        if ( descriptor < 0 )
            return ReadResult::Missing;
        utf8 arrChunk[constant::buffer::kMax4096];
        bool bFailed = false;
        for ( ;; )
        {
            const ssize_t readSize = ::read( descriptor, arrChunk, sizeof( arrChunk ) );
            if ( readSize < 0 && errno == EINTR )
                continue;
            bFailed = readSize < 0 || ( readSize > 0 && outText.size() + static_cast<size_t>( readSize ) > kMaxKernelFileBytes );
            if ( readSize <= 0 || bFailed )
                break;
            outText.append( arrChunk, static_cast<size_t>( readSize ) );
        }
        ::close( descriptor );
        if ( bFailed )
            outText.clear();
        return bFailed ? ReadResult::Invalid : ReadResult::Read;
    }

    bool Process::isDebuggerPresent()
    {
        // ptrace 로 붙은 디버거(gdb · lldb)는 /proc/self/status 의 TracerPid 에 pid 를 남긴다. 0 이면 아무도 붙지 않았다.
        string statusText;
        if ( readKernelFile( "/proc/self/status", statusText ) != ReadResult::Read )
            return false;
        const string_view text( statusText );
        const string_view kField = "TracerPid:";
        size_t            cursor = text.find( kField );
        if ( cursor == string_view::npos )
            return false;
        cursor = text.find_first_not_of( " \t", cursor + kField.size() );
        return cursor != string_view::npos && text[cursor] != '0' && text[cursor] != '\n';
    }
    #endif

    // ------------------------------------------------------------------------------
    // Process — 환경 변수
    // ------------------------------------------------------------------------------
    bool Process::tryReadEnvironment( string_view name, string& outValue )
    {
        outValue.clear();
        if ( isValidEnvironmentName( name ) == false )
            return false;
        const utf8* const pValue = std::getenv( string{ name }.c_str() );
        if ( pValue == nullptr )
            return false;
        outValue = pValue;
        return true;
    }

    bool Process::trySetEnvironment( string_view name, string_view value )
    {
        return isValidEnvironmentName( name ) && ::setenv( string{ name }.c_str(), string{ value }.c_str(), 1 ) == 0;
    }

    bool Process::tryUnsetEnvironment( string_view name )
    {
        return isValidEnvironmentName( name ) && ::unsetenv( string{ name }.c_str() ) == 0;
    }

    // ------------------------------------------------------------------------------
    // StandardInputReader
    // ------------------------------------------------------------------------------

    bool StandardInputReader::readLinePlatform( const StopToken& stopToken, string& outLine )
    {
        for ( ;; )
        {
            if ( Process::takeBufferedLine( _partialLine, false, outLine ) )
                return true;
            if ( stopToken.isStopRequested() )
                return false;
            pollfd      descriptor{ STDIN_FILENO, POLLIN, 0 };
            const int32 ready = poll( &descriptor, 1, PosixProcessInternal::kPosixInputPollTimeoutMilliseconds );
            if ( ready <= 0 )
                continue; // 시한(멈춤 요청을 다시 본다) · EINTR
            utf8          arrBuffer[constant::buffer::kMax512];
            const ssize_t count = read( STDIN_FILENO, arrBuffer, sizeof( arrBuffer ) );
            if ( count <= 0 )
            {
                if ( Process::takeBufferedLine( _partialLine, true, outLine ) )
                    return true;
                _endOfInput.store( 1 );
                return false;
            }
            _partialLine.append( arrBuffer, static_cast<size_t>( count ) );
        }
    }

    void StandardInputReader::cancelReadPlatform()
    {
        // 읽기는 `poll` 이 입력이 있다고 한 뒤에만 한다 — 막힌 읽기가 없어 취소할 것이 없고, 멈춤 요청은 `poll` 의 시한마다 본다.
    }
} // namespace sw

#endif
