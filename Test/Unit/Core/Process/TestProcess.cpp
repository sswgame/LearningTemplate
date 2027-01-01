// Process — 띄우기 · 줄 읽기 · execute · 종료 코드 259 · 강제 종료 · isRunning 이 종료 코드를 먹지 않음 · 핸들 상속 제한 · 분리 실행 · 표준 입력 파이프,
// 셸 없는 인자 전달(Windows 인용 왕복 · POSIX 글자 그대로) · 없는 실행 파일 · 자식에만 닿는 환경 덮어쓰기.
#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/Process/StandardInputReader.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/Stopwatch.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Process/ProcessTestAccess.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"

    #include <shellapi.h>
#elif defined( SW_PLATFORM_POSIX )
    #include <cerrno>
    #include <csignal>
    #include <sys/wait.h>
    #include <unistd.h>
    #if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        #include "Core/Process/Posix/ScopedPipeSignalBlock.h"
    #endif
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    /** @struct StandardInputReaderTestAccess @brief `StandardInputReader` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StandardInputReaderTestAccess
    {
        static void stop( StandardInputReader& self ) { self.stop(); }
    };

} // namespace sw

SW_TEST_FILE_BEGIN( TestProcess )

/**
 * @brief 프로세스 생성 및 표준 출력 라인 읽기
 */
SW_TEST_CASE( ProcessTest, LaunchAndReadOutput )
{
    sw::Process proc;
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "echo", "SW_PROCESS_TEST_OUTPUT" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "echo", { "SW_PROCESS_TEST_OUTPUT" } );
#else
    #error "Unsupported platform"
#endif

    const bool bLaunched = proc.launch( cmd );
    SW_EXPECT_TRUE( bLaunched );

    sw::string line;
    bool       bFound = false;
    while ( proc.readOutputLine( line ) )
    {
        if ( line.find( "SW_PROCESS_TEST_OUTPUT" ) != sw::string::npos )
            bFound = true;
    }

    const sw::expected<int32> exitCode = proc.waitForExit();
    SW_EXPECT_TRUE( bFound );
    SW_EXPECT_TRUE( exitCode == 0 );
}

/**
 * @brief 정적 execute 헬퍼를 통한 출력 콜백 수신
 */
SW_TEST_CASE( ProcessTest, ExecuteHelper )
{
    // 셸 문법(`&&`)이 필요하면 셸을 실행 파일로 적고 셸 줄을 인자 하나로 준다 — `Process` 는 셸을 거치지 않는다.
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "echo LINE1 && echo LINE2" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "sh", { "-c", "echo LINE1 && echo LINE2" } );
#else
    #error "Unsupported platform"
#endif

    sw::vector<sw::string>    listLine;
    const sw::expected<int32> exitCode = sw::Process::execute(
        cmd,
        {},
        SW_DELEGATE_LAMBDA( sw::Process::OutputDelegate, [&listLine]( sw::string_view line )
    {
        listLine.push_back( sw::string( line ) );
    } ) );

    SW_REQUIRE_TRUE( exitCode.has_value() );
    SW_EXPECT_EQUAL( 0, *exitCode );
    SW_EXPECT_TRUE( listLine.size() >= 2 );
}

/**
 * @brief 종료 코드 259 로 끝난 프로세스를 "실행 중" 으로 보지 않는다
 * @details `isRunning` 은 `GetExitCodeProcess` 가 준 값을 `STILL_ACTIVE` 와 비교했는데, 그 상수는 259 다.
 *          즉 259 로 끝난 프로세스는 영원히 실행 중으로 보인다. 종료했는지는 종료 코드가 아니라
 *          핸들 자체에 물어야 한다.
 */
#if defined( SW_PLATFORM_WINDOWS ) // STILL_ACTIVE(259) 충돌은 Windows 종료 코드 규약의 문제다
SW_TEST_CASE( ProcessTest, ExitCodeStillActiveIsNotMistakenForRunning )
{
    sw::Process proc;

    SW_REQUIRE_TRUE( proc.launch( sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "exit", "259" } ) ) );
    SW_EXPECT_TRUE( proc.waitForExit() == 259 ); // 기다리지 못하면 값이 없어 진다
    SW_EXPECT_FALSE( proc.isRunning() );
}
#endif

/**
 * @brief 실행 중인 프로세스 강제 종료 — 양쪽 플랫폼에서
 * @details 주의: 종료 대신 자식이 스스로 끝날 때까지 기다리는 구현(`pclose` 가 `sleep 10` 을 10초 기다려 주는 식)도
 *          통과할 수 있다 — 그래서 종료 코드가 0 이 아닌지를 본다.
 * @note 종료 코드가 갈리는 유일한 자리다. Windows 는 우리가 준 값(99)을 자식에게 물리고, POSIX 는
 *       신호로 죽이므로 코드를 정해 줄 수 없어 셸 규약대로 `128 + SIGKILL` 이 된다. **어느 쪽이든
 *       0 이 아닌 것이 핵심이다** — 0 이면 자식이 스스로 끝난 것이고, 그러면 이 케이스는 종료를
 *       검증하지 못한 것이다.
 */
SW_TEST_CASE( ProcessTest, TerminateProcess )
{
    sw::Process proc;

#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command cmd              = sw::Process::Command::fromSearchPath( "ping.exe", { "127.0.0.1", "-n", "10" } );
    const int32                expectedExitCode = 99;
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command cmd              = sw::Process::Command::fromSearchPath( "sleep", { "10" } );
    const int32                expectedExitCode = 128 + SIGKILL;
#else
    #error "Unsupported platform"
#endif

    SW_REQUIRE_TRUE( proc.launch( cmd ) );
    SW_EXPECT_TRUE( proc.isRunning() );

    SW_EXPECT_TRUE( proc.terminate( 99 ) );

    // 강제 종료는 요청이라 돌아온 직후에는 아직 죽지 않았을 수 있다. 끝났는지는 기다려야 알 수
    // 있으므로 여기서 기다린다. 종료 코드가 0 이 아닌 것이 우리가 죽였다는 증거다 — 자식이 스스로
    // 끝났다면 0 이다(그리고 10초를 기다렸다는 뜻이기도 하다).
    SW_EXPECT_TRUE( proc.waitForExit() == expectedExitCode ); // 기다리지 못하면 값이 없어 진다
    SW_EXPECT_FALSE( proc.isRunning() );
}

/**
 * @brief 강제 종료는 자식이 띄운 손자까지 끝내 출력 파이프가 닫힌다
 * @details 루트만 죽이면 손자(`git` 이 띄운 `git-lfs`, 여기서는 셸이 띄운 대기)가 파이프의 쓰는 끝을 쥐고 있어 읽는 스레드가 손자가 끝날 때까지 막힌다
 *          (에디터 소스 컨트롤 잡의 종료가 1 초 넘게 걸렸다). Windows 는 Job 객체째, POSIX 는 프로세스 그룹째 죽인다.
 */
SW_TEST_CASE( ProcessTest, TerminateEndsGrandchildren )
{
    sw::Process proc;
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "ping", "127.0.0.1", "-n", "20" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "sh", { "-c", "sleep 20; :" } ); // `; :` — 셸이 sleep 으로 바뀌지(exec) 않고 손자로 띄운다
#else
    #error "Unsupported platform"
#endif
    SW_REQUIRE_TRUE( proc.launch( cmd ) );
    const sw::Stopwatch watch;
    SW_EXPECT_TRUE( proc.terminate( 99 ) );
    sw::string line;
    while ( proc.readOutputLine( line ) )
    {
    }
    (void)proc.waitForExit();
    SW_EXPECT_TRUE( watch.getElapsed().toMicroseconds() < 5'000'000 ); // 손자가 남으면 20 초 가까이 막힌다
}

/**
 * @brief 자식이 스스로 끝나면 묻는 쪽이 바로 안다
 * @details `isRunning` 이 자기 깃발만 보면 자식이 끝나도 `waitForExit` 을 부르기 전까지 true 라, 취소 UI 가
 *          끝난 빌드를 "돌고 있다" 고 보여 준다. OS 에 물어 곧 false 가 되어야 하고, 그러면서도
 *          종료 코드는 그대로 남아 있어야 한다(POSIX 에서
 *          묻는 김에 자식을 거둬 버리면 뒤이은 `waitForExit` 이 오류를 준다 — 실제로 쉬운 함정이다).
 */
SW_TEST_CASE( ProcessTest, IsRunningTurnsFalseWithoutEatingTheExitCode )
{
    sw::Process proc;

#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "exit", "7" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "sh", { "-c", "exit 7" } );
#else
    #error "Unsupported platform"
#endif

    SW_REQUIRE_TRUE( proc.launch( cmd ) );

    // 끝날 때까지 묻는다 — 자식이 끝났는데도 영원히 true 면 여기서 걸린다.
    const bool bSawStopped = sw::test::TestRunner::waitUntil( [&proc]()
    { return proc.isRunning() == false; } );
    SW_EXPECT_TRUE_MSG( bSawStopped, "자식이 끝났는데도 isRunning 이 계속 true 다" );

    // 묻는 것이 자식을 거두지는 않았어야 한다.
    SW_EXPECT_TRUE( proc.waitForExit() == 7 ); // 기다리지 못하면 값이 없어 진다
    // 두 플랫폼 모두 기다린 뒤 자식을 놓는다. 다시 기다리면 같은 종료 코드가 아니라 오류이고 id 는 0 이다.
    SW_EXPECT_FALSE( proc.waitForExit().has_value() );
    SW_EXPECT_EQUAL( 0, proc.getProcessID() );
}

/**
 * @brief 자식은 자기 출력 파이프 말고는 이 프로세스의 핸들 · 서술자를 물려받지 않는다
 * @details 다른 스레드가 거의 동시에 띄운 자식의 파이프(여기서는 테스트가 만든 상속 가능한 파이프로 흉내 낸다)를 새 자식이 물려받으면,
 *          그 파이프의 읽기는 새 자식이 끝날 때까지 EOF 를 못 받는다. Windows 에서 `bInheritHandles = TRUE` 만 주면 상속
 *          가능한 핸들이 전부 넘어가고, POSIX 에서는 CLOEXEC 없는 서술자가 exec 를 넘어간다. 그래서 여기서는 오래 사는 자식을 띄운 뒤
 *          흉내 낸 파이프의 쓰기 끝을 닫고 읽으면 바로 EOF 여야 한다. 물려받았다면 자식이 끝나야 오므로, 판정은 읽기가 돌아온 순간 자식이 살아 있는가다.
 */
SW_TEST_CASE( ProcessTest, ChildInheritsOnlyItsOwnPipe )
{
#if defined( SW_PLATFORM_WINDOWS )
    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength        = sizeof( SECURITY_ATTRIBUTES );
    inheritable.bInheritHandle = TRUE;
    HANDLE hForeignRead        = nullptr;
    HANDLE hForeignWrite       = nullptr;
    SW_REQUIRE_TRUE( CreatePipe( &hForeignRead, &hForeignWrite, &inheritable, 0 ) != FALSE );
    const sw::Process::Command longCommand = sw::Process::Command::fromSearchPath( "ping.exe", { "127.0.0.1", "-n", "30" } ); // 테스트가 끝낼 때 죽인다 — 바쁜 기계에서도 읽기 전에 끝나지 않게 길게
#elif defined( SW_PLATFORM_POSIX )
    int32 arrForeignFd[2] = { -1, -1 };
    SW_REQUIRE_TRUE( pipe( arrForeignFd ) == 0 );
    const sw::Process::Command longCommand = sw::Process::Command::fromSearchPath( "sleep", { "30" } );
#else
    #error "Unsupported platform"
#endif

    sw::Process child;
    SW_REQUIRE_TRUE( child.launch( longCommand ) );

    // 흉내 낸 "남의 파이프" 의 쓰기 끝을 닫고 읽는다. 아무도 물려받지 않았다면 바로 끝(EOF)이다.
    // 판정은 시간이 아니라 사건이다: 물려받았다면 읽기는 자식이 끝나야 돌아오므로, 읽기가 돌아온 순간 자식은 이미 끝나 있다.
#if defined( SW_PLATFORM_WINDOWS )
    CloseHandle( hForeignWrite );
    utf8       byte      = 0;
    DWORD      readCount = 0;
    const BOOL bRead     = ReadFile( hForeignRead, &byte, 1, &readCount, nullptr );
    CloseHandle( hForeignRead );
    SW_EXPECT_TRUE( bRead == FALSE || readCount == 0 );
#elif defined( SW_PLATFORM_POSIX )
    close( arrForeignFd[1] );
    utf8          byte      = 0;
    const ssize_t readCount = read( arrForeignFd[0], &byte, 1 );
    close( arrForeignFd[0] );
    SW_EXPECT_EQUAL( static_cast<ssize_t>( 0 ), readCount );
#else
    #error "Unsupported platform"
#endif
    const bool bChildStillRunning = child.isRunning();

    child.terminate( 1 );
    (void)child.waitForExit();

    SW_EXPECT_TRUE_MSG( bChildStillRunning, "새 자식이 남의 파이프를 물려받았다 — 그 파이프의 읽기가 자식이 끝날 때까지 막혔다" );
}

/**
 * @brief 분리 실행은 기다리지 않고 돌아오고, 명령은 실제로 돈다
 * @details "탐색기에서 보기" 같은 자리 — 사용자가 닫을 때까지 사는 프로그램을 띄운다. `execute` 로 띄우면 부른 스레드(에디터 UI)가
 *          그 프로그램이 출력 파이프를 놓을 때까지 멈춘다. 판정은 시간이 아니라 사건이다: 자식은 "놓아 주기" 파일을 기다렸다가 표식에 done 을
 *          쓰고, 그 파일은 `launchDetached` 가 돌아온 뒤에 이 케이스가 만든다. 분리 실행이 자식을 기다렸다면 놓아 주기가 영영 오지 않아
 *          자식은 시한 뒤 timeout 을 쓴다. 예전 판정(돌아오기까지 700 ms 미만)은 기계가 바쁘면 2 초가 걸려 졌다(묶음 검증 2026-11-10).
 */
SW_TEST_CASE( ProcessTest, DetachedLaunchReturnsWithoutWaiting )
{
    const sw::AbsolutePath markerPath  = sw::test::TestRunner::makeScratchPath( "detached_marker.txt" );
    const sw::AbsolutePath releasePath = sw::test::TestRunner::makeScratchPath( "detached_release.txt" );
    // 셸 줄에 경로를 넣지 않는다 — 작업 폴더를 표식의 폴더로 두고 파일 이름만 쓴다(셸 인용을 이 테스트가 떠안지 않게).
    sw::Process::Params params;
    params._workingFolder = sw::PathUtil::getFolderPart( markerPath.str() );
    // 놓아 주기를 1 초 간격으로 10 번 본다(케이스 시한 30 초 안) — 그 안에 오지 않으면 timeout(분리 실행이 기다렸다는 뜻).
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath(
        "cmd.exe", { "/c", "(for /l %i in (1,1,10) do @(if exist detached_release.txt (echo done> detached_marker.txt& exit 0) else ping.exe 127.0.0.1 -n 2 > nul)) & echo timeout> detached_marker.txt" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath(
        "sh", { "-c", "i=0; while [ $i -lt 10 ]; do if [ -f detached_release.txt ]; then echo done > detached_marker.txt; exit 0; fi; sleep 1; i=$((i+1)); done; echo timeout > detached_marker.txt" } );
#else
    #error "Unsupported platform"
#endif

    const sw::optional<sw::Process::DetachedID> detached = sw::Process::launchDetached( command, params );
    SW_REQUIRE_TRUE( detached.has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( releasePath, "go" ).has_value() ); // 돌아온 뒤에만 닿는 줄 — 기다렸다면 자식은 이미 timeout 을 썼다

    // 명령이 끝에 남기는 표식 — 다 쓸 때까지 기다린다(케이스 폴더는 케이스가 끝나면 지워지므로 쓰는 중이면 안 된다).
    sw::string text;
    const bool bFinished = sw::test::TestRunner::waitUntil( [&markerPath, &text]()
    {
        // 표식이 생기기 전에는 읽지 않는다 — 없는 파일을 읽으면 읽는 쪽이 Error 를 남기고, 기다리는 동안 그 줄이 쌓인다.
        return sw::FileUtil::exists( markerPath ) && sw::FileUtil::readTextFile( markerPath, text ).has_value() && text.find( '\n' ) != sw::string::npos;
    }, sw::Duration::fromSeconds( 20 ) );
    SW_EXPECT_TRUE_MSG( bFinished, "분리 실행한 명령이 표식을 남기지 않았다 — 띄우지 못했거나 돌지 않았다" );
    SW_EXPECT_TRUE_MSG( text.find( "done" ) != sw::string::npos, "분리 실행이 명령이 끝나기를 기다렸다 — 자식이 놓아 주기를 받지 못하고 timeout 을 썼다" );
    // 셸이 작업 폴더(케이스 폴더)를 놓을 때까지 — 표식 뒤에 끝나는 그 프로세스(POSIX 는 손자)를 id 로 기다린다.
    SW_EXPECT_TRUE_MSG( sw::Process::waitForDetachedExit( *detached, 20000 ), "분리 실행한 명령이 표식을 쓴 뒤에도 끝나지 않았다" );
}

/**
 * @brief 표준 입력 파이프로 쓴 줄을 자식이 읽고, 입력을 닫으면 자식이 EOF 로 끝난다
 */
SW_TEST_CASE( ProcessTest, StandardInputPipeReachesTheChild )
{
    sw::Process::Params params;
    params._bPipeStandardInput = SW_TRUE;
    sw::Process process;
#if defined( SW_PLATFORM_WINDOWS )
    SW_REQUIRE_TRUE( process.launch( sw::Process::Command::fromSearchPath( "findstr.exe", { "x" } ), params ) );
#elif defined( SW_PLATFORM_POSIX )
    SW_REQUIRE_TRUE( process.launch( sw::Process::Command::fromSearchPath( "grep", { "x" } ), params ) );
#else
    #error "Unsupported platform"
#endif
    SW_REQUIRE_TRUE( process.writeInput( "axb\nccc\n" ) );
    sw::ProcessTestAccess::closeInput( process );
    sw::string line;
    sw::string output;
    while ( process.readOutputLine( line ) )
    {
        output += line;
        output += '\n';
    }
    SW_EXPECT_TRUE( process.waitForExit() == 0 ); // 기다리지 못하면 값이 없어 진다
    SW_EXPECT_EQUAL( sw::string( "axb\n" ), output );
}

/**
 * @brief `waitForAnyExit` 는 자식이 끝나는 사건으로 돌아오고 자식을 거두지 않는다
 * @details 자식 둘은 표준 입력이 닫힐 때까지 산다(시간으로 끝나지 않는다). 하나의 입력만 닫으면 그 끝남이 대기를 깨운다.
 *          변이: 끝남을 보지 못하면 둘째 대기가 시한까지 서서 false 로 지고, 대기가 자식을 거두면 뒤의 `waitForExit` 이 값을 잃는다.
 */
SW_TEST_CASE( ProcessTest, WaitForAnyExitReturnsWhenAChildEnds )
{
    sw::Process::Params params;
    params._bPipeStandardInput = SW_TRUE;
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "findstr.exe", { "x" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "grep", { "x" } );
#else
    #error "Unsupported platform"
#endif
    sw::Process running;
    sw::Process ending;
    SW_REQUIRE_TRUE( running.launch( command, params ) );
    SW_REQUIRE_TRUE( ending.launch( command, params ) );
    const sw::vector<const sw::Process*> listProcess{ &running, &ending };
    SW_EXPECT_FALSE( sw::Process::waitForAnyExit( listProcess, sw::Duration::zero() ) ); // 둘 다 입력을 기다린다

    sw::ProcessTestAccess::closeInput( ending ); // EOF 를 받은 자식만 끝난다
    SW_EXPECT_TRUE( sw::Process::waitForAnyExit( listProcess, sw::Duration::fromSeconds( 20 ) ) );
    SW_EXPECT_TRUE( running.isRunning() );
    SW_EXPECT_TRUE( ending.waitForExit().has_value() ); // 대기가 거두지 않았다

    sw::ProcessTestAccess::closeInput( running );
    SW_EXPECT_TRUE( running.waitForExit().has_value() );
    SW_EXPECT_TRUE( sw::Process::waitForAnyExit( listProcess, sw::Duration::zero() ) ); // 거둔 자식은 끝난 것이다
}

namespace
{
    /** @brief 인용이 틀리기 쉬운 인자들 — 공백 · 따옴표 · 역슬래시(따옴표 앞 · 끝) · 빈 인자 · 비ASCII(한글) · 셸 글자. */
    sw::vector<sw::string> makeTrickyProcessArguments()
    {
        return { "plain",
                 "with space",
                 "quote\"inside",
                 "back\\slash",
                 "trailing\\",
                 "space then slash quote\\\"x",
                 "\\\\server\\share\\",
                 "",
                 "\xED\x95\x9C\xEA\xB8\x80 arg",
                 "$HOME;&|<>^`x`" };
    }

    /** @brief 이 테스트가 방금 띄운 자식 @p childID 가 끝났으면 true 입니다. 엔진에는 pid 로 남의 생사를 묻는 입구가 없어(pid 는 다시 쓰인다) 테스트가 제 자식만 OS 에 묻는다. */
    bool hasChildEnded( int32 childID )
    {
#if defined( SW_PLATFORM_WINDOWS )
        const HANDLE hProcess = OpenProcess( SYNCHRONIZE, FALSE, static_cast<DWORD>( childID ) );
        if ( hProcess == nullptr )
            return GetLastError() != ERROR_ACCESS_DENIED;
        const bool bEnded = WaitForSingleObject( hProcess, 0 ) != WAIT_TIMEOUT;
        CloseHandle( hProcess );
        return bEnded;
#elif defined( SW_PLATFORM_POSIX )
        return kill( static_cast<pid_t>( childID ), 0 ) != 0 && errno == ESRCH;
#else
    #error "Unsupported platform"
#endif
    }
} // namespace

/**
 * @brief Windows 명령줄은 CommandLineToArgvW 로 되읽으면 넣은 인자와 같다
 * @details `CreateProcessW` 에 주는 글이 `toCommandLine` 이고, 자식(MSVC C 런타임)은 그것을 CommandLineToArgvW 와 같은 규칙으로 나눈다.
 *          예전에는 부르는 쪽이 따옴표만 붙여 따옴표 · 끝 역슬래시가 든 경로가 인자를 깨거나 늘렸다.
 */
#if defined( SW_PLATFORM_WINDOWS ) // POSIX 는 인자 배열을 execv 에 그대로 넘긴다 — 아래 케이스가 실제 자식으로 본다
SW_TEST_CASE( ProcessTest, WindowsCommandLineRoundTripsThroughTheArgumentSplitter )
{
    const sw::optional<sw::AbsolutePath> toolPath = sw::AbsolutePath::tryMake( "C:\\Program Files\\Tool\\tool.exe" );
    SW_REQUIRE_TRUE( toolPath.has_value() );
    const sw::Process::Command command       = sw::Process::Command::at( *toolPath, makeTrickyProcessArguments() );
    const sw::wstring          wideLine      = sw::StringUtil::utf8ToUTF16( command.toCommandLine().c_str() );
    int32                      argumentCount = 0;
    LPWSTR*                    ppArgument    = CommandLineToArgvW( wideLine.c_str(), &argumentCount );
    SW_REQUIRE_TRUE( ppArgument != nullptr );
    sw::vector<sw::string> listParsed;
    for ( int32 index = 0; index < argumentCount; ++index )
    {
        listParsed.push_back( sw::StringUtil::utf16ToUTF8( ppArgument[index] ) );
    }
    LocalFree( static_cast<HLOCAL>( ppArgument ) );

    const sw::string commandLine = command.toCommandLine();
    SW_REQUIRE_TRUE_MSG( command._listArgument.size() + 1 == listParsed.size(), commandLine );
    SW_EXPECT_EQUAL( command._executable, listParsed[0] );
    for ( size_t index = 0; index < command._listArgument.size(); ++index )
    {
        SW_EXPECT_TRUE_MSG( command._listArgument[index] == listParsed[index + 1], commandLine );
    }
}
#endif

/**
 * @brief POSIX 자식은 셸 없이 인자를 한 글자도 바뀌지 않고 받는다 — `$` `;` `&` 도 글자 그대로다
 * @details `printf '%s\n' <인자…>` 를 띄워 한 줄에 인자 하나씩 되읽는다. 예전에는 `sh -c` 가 명령 글을 다시 해석했다.
 */
#if defined( SW_PLATFORM_POSIX ) // Windows 는 위 케이스가 CommandLineToArgvW 로 본다
SW_TEST_CASE( ProcessTest, PosixChildReceivesArgumentsUnchanged )
{
    const sw::vector<sw::string> listArgument = makeTrickyProcessArguments();
    sw::Process::Command         command      = sw::Process::Command::fromSearchPath( "printf", { "%s\\n" } );
    command._listArgument.insert( command._listArgument.end(), listArgument.begin(), listArgument.end() );

    sw::vector<sw::string>    listLine;
    const sw::expected<int32> exitCode = sw::Process::execute( command, {}, SW_DELEGATE_LAMBDA( sw::Process::OutputDelegate, [&listLine]( sw::string_view line )
    {
        listLine.push_back( sw::string( line ) );
    } ) );
    SW_REQUIRE_TRUE( exitCode.has_value() );
    SW_EXPECT_EQUAL( 0, *exitCode );
    SW_REQUIRE_EQUAL( listArgument.size(), listLine.size() );
    for ( size_t index = 0; index < listArgument.size(); ++index )
    {
        SW_EXPECT_EQUAL( listArgument[index], listLine[index] );
    }
}
#endif

/**
 * @brief 없는 실행 파일 · 빈 실행 파일은 띄우기에서 진다(POSIX 도 셸의 127 로 넘어가지 않는다)
 */
SW_TEST_CASE( ProcessTest, MissingExecutableFailsToLaunch )
{
    SW_EXPECT_LOG( "Process.LaunchFailed" ); // 검색 경로에 없는 이름
    SW_EXPECT_LOG( "Process.NoExecutable" ); // 빈 명령(띄우기 · 분리 실행)
    sw::Process process;
    SW_EXPECT_FALSE( process.launch( sw::Process::Command::fromSearchPath( "sw_no_such_program_7f3a", { "x" } ) ) );
    SW_EXPECT_FALSE( process.launch( sw::Process::Command{} ) );
    SW_EXPECT_FALSE( sw::Process::launchDetached( sw::Process::Command{} ) );
    // 동기 실행도 띄우기 실패는 종료 코드(-1)가 아니라 오류다 — -1 로 끝난 프로세스와 갈린다.
    const sw::expected<int32> missing = sw::Process::execute( sw::Process::Command::fromSearchPath( "sw_no_such_program_7f3a", { "x" } ) );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().detail().find( "sw_no_such_program_7f3a" ) != sw::string_view::npos );
}

/**
 * @brief 경로 명령(`Process::Command::at`)의 실행 파일이 없으면 띄우기 · 분리 실행 · 동기 실행 모두 진다(감사 P0-16)
 * @details POSIX 는 예전에 자식이 exec 에 지고 `_exit( 127 )` 만 해 부모가 true 를 돌려줬다 — 지금은 CLOEXEC 오류 파이프로 errno 가 돌아온다(Windows 는 CreateProcess 가 진다).
 */
SW_TEST_CASE( ProcessTest, MissingPathExecutableFailsToLaunch )
{
    SW_EXPECT_LOG( "Process.LaunchFailed" );
    SW_EXPECT_LOG( "Process.LaunchDetachedFailed" );
    sw::fixed_string<sw::constant::buffer::kMax1024> missingPath;
    formatstring( missingPath, "%#/sw_no_such_dir_7f3a/sw_no_such_program", sw::ProcessRoots::get()._project.str() );
    const sw::optional<sw::AbsolutePath> missing = sw::AbsolutePath::tryMake( missingPath.view() );
    SW_REQUIRE_TRUE( missing.has_value() );
    sw::Process process;
    SW_EXPECT_FALSE( process.launch( sw::Process::Command::at( *missing, { "x" } ) ) );
    SW_EXPECT_FALSE( sw::Process::launchDetached( sw::Process::Command::at( *missing, { "x" } ) ) );
    SW_EXPECT_FALSE( sw::Process::execute( sw::Process::Command::at( *missing, { "x" } ) ).has_value() );
}

/**
 * @brief 줄 분리는 조각 경계를 넘는다 — 끝의 CR 은 다음 조각을 기다리고(CRLF 가 빈 줄을 만들지 않는다), 끝난 스트림에서는 줄을 닫는다(감사 P0-17)
 */
SW_TEST_CASE( ProcessTest, BufferedLineSplitsAcrossChunks )
{
    sw::string buffer = "abc\r";
    sw::string line;
    SW_EXPECT_FALSE( sw::Process::takeBufferedLine( buffer, false, line ) ); // \n 이 다음 조각일 수 있다
    buffer += "\ndef";
    SW_REQUIRE_TRUE( sw::Process::takeBufferedLine( buffer, false, line ) );
    SW_EXPECT_TRUE( line == "abc" );
    SW_EXPECT_FALSE( sw::Process::takeBufferedLine( buffer, false, line ) ); // "def" 는 아직 끝나지 않았다
    buffer += "\r";
    SW_REQUIRE_TRUE( sw::Process::takeBufferedLine( buffer, true, line ) ); // 끝난 스트림의 \r 은 줄 끝이다
    SW_EXPECT_TRUE( line == "def" );
    SW_EXPECT_TRUE( buffer.empty() );
}

/**
 * @brief 끝난 스트림에서는 개행 없는 마지막 줄도 꺼낸다 — 표준 입력(`StandardInputReader`)이 같은 함수를 써서 `echo -n quit | server` 의 마지막 명령이 남는다
 */
SW_TEST_CASE( ProcessTest, BufferedLineReturnsUnterminatedTailAtEnd )
{
    sw::string buffer = "first\nquit";
    sw::string line;
    SW_REQUIRE_TRUE( sw::Process::takeBufferedLine( buffer, false, line ) );
    SW_EXPECT_TRUE( line == "first" );
    SW_EXPECT_FALSE( sw::Process::takeBufferedLine( buffer, false, line ) ); // 아직 끝나지 않았으면 기다린다
    SW_REQUIRE_TRUE( sw::Process::takeBufferedLine( buffer, true, line ) );
    SW_EXPECT_TRUE( line == "quit" );
    SW_EXPECT_TRUE( buffer.empty() );
    SW_EXPECT_FALSE( sw::Process::takeBufferedLine( buffer, true, line ) ); // 빈 버퍼는 줄이 없다
}

/**
 * @brief 개행 없이 상한을 넘은 조각은 상한의 글자 경계에서 잘라 한 줄로 낸다 - 개행을 보내지 않는 자식 · 입력이 버퍼를 끝없이 키우지 않는다
 */
SW_TEST_CASE( ProcessTest, BufferedLineIsCutAtTheLimit )
{
    const size_t kLimit = sw::Process::kMaxBufferedLineBytes;
    sw::string   buffer( kLimit - 1, 'a' );
    buffer += "\xEA\xB0\x80"; // 상한에 걸친 3 바이트 글자(U+AC00)
    buffer += "tail";
    sw::string line;
    SW_REQUIRE_TRUE( sw::Process::takeBufferedLine( buffer, false, line ) );
    SW_EXPECT_EQUAL( kLimit - 1, line.size() ); // 글자 가운데를 자르지 않는다
    SW_EXPECT_EQUAL( sw::string( "\xEA\xB0\x80tail" ), buffer );
    SW_EXPECT_FALSE( sw::Process::takeBufferedLine( buffer, false, line ) ); // 상한 아래의 나머지는 개행을 기다린다
}

/**
 * @brief 검색 경로의 빈 칸 · `.` · 상대 칸은 건너뛰고 절대 경로 칸만 본다(작업 폴더에 심은 실행 파일이 먼저 돌지 않는다). 두 플랫폼이 같은 규칙이다
 */
SW_TEST_CASE( ProcessTest, SearchPathSkipsEmptyAndRelativeEntries )
{
    const auto anyFile = []( const sw::string& )
    { return true; }; // 처음 물어본 후보가 답이다 — 건너뛴 칸이 무엇인지 보인다
#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_EQUAL( sw::string( "C:\\sw_tools\\probe.exe" ), sw::Process::Command::findInSearchPath( "probe.exe", ";.;bin;\"C:\\sw_tools\"", anyFile ) );
    SW_EXPECT_TRUE( sw::Process::Command::findInSearchPath( "probe.exe", ";.;bin;", anyFile ).empty() );
#elif defined( SW_PLATFORM_POSIX )
    SW_EXPECT_EQUAL( sw::string( "/opt/sw_tools/probe" ), sw::Process::Command::findInSearchPath( "probe", ":.:bin:/opt/sw_tools/", anyFile ) );
    SW_EXPECT_TRUE( sw::Process::Command::findInSearchPath( "probe", ":.:bin:", anyFile ).empty() );
#else
    #error "Unsupported platform"
#endif
}

/**
 * @brief 브라우저 열기는 평범한 http(s) 주소만 받는다. 다른 스킴(`file:` · `javascript:` · 처리기), 호스트 없는 주소, 셸에 뜻이 있는 글자는 입구에서 거절한다
 */
SW_TEST_CASE( ProcessTest, LaunchURLRefusesAnythingButPlainHTTP )
{
    SW_EXPECT_TRUE( sw::ProcessTestAccess::isOpenableURL( "https://accounts.example.com/auth?client_id=a%20b&state=x" ) );
    SW_EXPECT_TRUE( sw::ProcessTestAccess::isOpenableURL( "HTTP://127.0.0.1:8080/callback" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "https://" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "https:///etc/passwd" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "file:///etc/passwd" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "javascript:alert(1)" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "ms-msdt:/id PCWDiagnostic" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "https://example.com/\"quoted\"" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "https://example.com/$(whoami)" ) );
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( "https://example.com/a b" ) );
    sw::string longURL{ "https://example.com/" };
    for ( int32 index = 0; index < 9000; ++index )
    {
        longURL.push_back( 'a' );
    }
    SW_EXPECT_FALSE( sw::ProcessTestAccess::isOpenableURL( longURL ) );

    SW_EXPECT_LOG( "Process.RefusedURL" );
    SW_EXPECT_FALSE( sw::Process::launchURL( "file:///etc/passwd" ) ); // 처리기에 닿기 전에 진다 — 아무것도 뜨지 않는다
}

/**
 * @brief 환경 덮어쓰기의 긴 값(1 KB 넘는 PATH 확장)이 잘리지 않고 자식에게 그대로 간다
 */
SW_TEST_CASE( ProcessTest, EnvironmentOverrideKeepsLongValues )
{
    constexpr const utf8* kName = "SW_PROCESS_TEST_ENV_LONG";
    const sw::string      value( 3000, 'v' );
    sw::Process::Params   params;
    params._listEnvironment.push_back( sw::Process::EnvironmentEntry{ kName, value } );
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "echo", "%SW_PROCESS_TEST_ENV_LONG%" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "printenv", { kName } );
#else
    #error "Unsupported platform"
#endif
    sw::Process process;
    SW_REQUIRE_TRUE( process.launch( command, params ) );
    sw::string line;
    sw::string output;
    while ( process.readOutputLine( line ) )
    {
        output += line;
    }
    SW_EXPECT_TRUE( process.waitForExit() == 0 ); // 기다리지 못하면 값이 없어 진다
    SW_EXPECT_EQUAL( value, output );
}

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
/**
 * @brief [ProcessTest] 끝난 자식에 표준 입력을 쓰면 false 이고 이 프로세스는 SIGPIPE 로 죽지 않는다. SIGPIPE 처리기는 그대로다(전역 무시가 이후 자식에 상속되지 않게)
 */
SW_TEST_CASE( ProcessTest, WriteInputToEndedChildKeepsSigpipeDisposition )
{
    struct sigaction before{};
    SW_REQUIRE_TRUE( sigaction( SIGPIPE, nullptr, &before ) == 0 );

    sw::Process::Params params;
    params._bPipeStandardInput = SW_TRUE;
    sw::Process process;
    SW_REQUIRE_TRUE( process.launch( sw::Process::Command::fromSearchPath( "true", {} ), params ) );
    SW_EXPECT_TRUE( process.waitForExit() == 0 );
    SW_EXPECT_FALSE( process.writeInput( "after exit\n" ) ); // 읽는 끝이 닫혔다(EPIPE)

    struct sigaction after{};
    SW_REQUIRE_TRUE( sigaction( SIGPIPE, nullptr, &after ) == 0 );
    SW_EXPECT_TRUE( before.sa_handler == after.sa_handler );
}

/**
 * @brief [ProcessTest] `ScopedPipeSignalBlock` 은 범위 동안만 이 스레드의 SIGPIPE 를 막고, 진 쓰기가 낸 신호를 거두며, 나갈 때 앞 마스크로 되돌린다
 * @details 변이: 신호를 거두지 않으면 마스크를 되돌리는 순간 SIGPIPE 가 전달돼 프로세스가 죽는다.
 */
SW_TEST_CASE( ProcessTest, PipeSignalBlockRestoresTheThreadMask )
{
    sigset_t beforeMask;
    SW_REQUIRE_TRUE( pthread_sigmask( SIG_SETMASK, nullptr, &beforeMask ) == 0 );
    int32 arrPipeFd[2] = { -1, -1 };
    SW_REQUIRE_TRUE( pipe( arrPipeFd ) == 0 );
    close( arrPipeFd[0] ); // 읽는 쪽이 없다
    {
        sw::ScopedPipeSignalBlock signalBlock;
        sigset_t                  insideMask;
        SW_EXPECT_TRUE( pthread_sigmask( SIG_SETMASK, nullptr, &insideMask ) == 0 && sigismember( &insideMask, SIGPIPE ) == 1 );
        const utf8    byte         = 'x';
        const ssize_t writtenCount = write( arrPipeFd[1], &byte, 1 );
        const int32   writeError   = errno;
        SW_EXPECT_TRUE( writtenCount == -1 && writeError == EPIPE );
        signalBlock.consumeBrokenPipeSignal( writeError );
    }
    close( arrPipeFd[1] );
    sigset_t afterMask;
    SW_REQUIRE_TRUE( pthread_sigmask( SIG_SETMASK, nullptr, &afterMask ) == 0 );
    SW_EXPECT_EQUAL( sigismember( &beforeMask, SIGPIPE ), sigismember( &afterMask, SIGPIPE ) );
    sigset_t pendingSignal;
    SW_REQUIRE_TRUE( sigpending( &pendingSignal ) == 0 );
    SW_EXPECT_EQUAL( 0, sigismember( &pendingSignal, SIGPIPE ) );
}
#endif

#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) // 웹에는 표준 입력 읽기가 없다
namespace
{
    /** @brief 범위 동안 이 프로세스의 표준 입력을 새 파이프로 바꾸고, 나갈 때 되돌립니다. 표준 입력을 읽는 객체보다 먼저 선언합니다. */
    class ScopedStandardInputPipe
    {
    public:
        ScopedStandardInputPipe()
            : _bReady{ SW_FALSE }
        {
    #if defined( SW_PLATFORM_WINDOWS )
            _hPrevious           = GetStdHandle( STD_INPUT_HANDLE );
            const bool bReplaced = CreatePipe( &_hRead, &_hWrite, nullptr, 0 ) != FALSE && SetStdHandle( STD_INPUT_HANDLE, _hRead ) != FALSE;
            _bReady              = bReplaced ? SW_TRUE : SW_FALSE;
    #elif defined( SW_PLATFORM_POSIX )
            _previousFd             = dup( STDIN_FILENO ); // 표준 입력이 닫힌 채 떴으면 -1 이고, 되돌릴 때도 닫는다
            int32      arrPipeFd[2] = { -1, -1 };
            const bool bCreated     = pipe( arrPipeFd ) == 0;
            _writeFd                = arrPipeFd[1];
            const bool bReplaced    = bCreated && dup2( arrPipeFd[0], STDIN_FILENO ) == STDIN_FILENO;
            _bReady                 = bReplaced ? SW_TRUE : SW_FALSE;
            if ( bCreated && arrPipeFd[0] != STDIN_FILENO )
                close( arrPipeFd[0] );
    #else
        #error "Unsupported platform"
    #endif
        }
        ~ScopedStandardInputPipe()
        {
            closeWriteEnd();
    #if defined( SW_PLATFORM_WINDOWS )
            SetStdHandle( STD_INPUT_HANDLE, _hPrevious );
            if ( _hRead != nullptr )
                CloseHandle( _hRead );
    #elif defined( SW_PLATFORM_POSIX )
            if ( _previousFd >= 0 )
            {
                (void)dup2( _previousFd, STDIN_FILENO );
                close( _previousFd );
            }
            else
            {
                close( STDIN_FILENO );
            }
    #else
        #error "Unsupported platform"
    #endif
        }
        ScopedStandardInputPipe( const ScopedStandardInputPipe& )            = delete;
        ScopedStandardInputPipe& operator=( const ScopedStandardInputPipe& ) = delete;

        bool isReady() const { return _bReady == SW_TRUE; }

        bool write( sw::string_view text ) const
        {
    #if defined( SW_PLATFORM_WINDOWS )
            DWORD writtenCount = 0;
            return WriteFile( _hWrite, text.data(), static_cast<DWORD>( text.size() ), &writtenCount, nullptr ) != FALSE && writtenCount == text.size();
    #elif defined( SW_PLATFORM_POSIX )
            return ::write( _writeFd, text.data(), text.size() ) == static_cast<ssize_t>( text.size() );
    #else
        #error "Unsupported platform"
    #endif
        }

        /** @brief 쓰는 끝을 닫습니다 — 읽는 쪽은 남은 바이트 뒤에 EOF 를 봅니다. */
        void closeWriteEnd()
        {
    #if defined( SW_PLATFORM_WINDOWS )
            if ( _hWrite != nullptr )
                CloseHandle( _hWrite );
            _hWrite = nullptr;
    #elif defined( SW_PLATFORM_POSIX )
            if ( _writeFd >= 0 )
                close( _writeFd );
            _writeFd = -1;
    #else
        #error "Unsupported platform"
    #endif
        }

    private:
    #if defined( SW_PLATFORM_WINDOWS )
        HANDLE _hPrevious{ nullptr };
        HANDLE _hRead{ nullptr };
        HANDLE _hWrite{ nullptr };
    #elif defined( SW_PLATFORM_POSIX )
        int32 _previousFd{ -1 };
        int32 _writeFd{ -1 };
    #else
        #error "Unsupported platform"
    #endif
        uint8 _bReady : 1;
    };
} // namespace

/** @brief [StandardInputReaderTest] 줄을 차례로 넘기고, 입력이 끝나면 개행 없는 마지막 줄도 넘긴다(`echo -n quit | server`) */
SW_TEST_CASE( StandardInputReaderTest, LinesArriveInOrderIncludingTheUnterminatedTail )
{
    ScopedStandardInputPipe input;
    SW_REQUIRE_TRUE( input.isReady() );
    sw::StandardInputReader reader;
    reader.start();
    SW_REQUIRE_TRUE( input.write( "a\nb" ) );
    input.closeWriteEnd();
    sw::vector<sw::string> listLine;
    const bool             bReceived = sw::test::TestRunner::waitUntil( [&reader, &listLine]()
    {
        reader.pollLines( listLine );
        return listLine.size() >= 2;
    } );
    SW_REQUIRE_TRUE_MSG( bReceived, "표준 입력의 두 줄이 오지 않았다" );
    sw::StandardInputReaderTestAccess::stop( reader );
    reader.pollLines( listLine );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listLine.size() );
    SW_EXPECT_EQUAL( sw::string( "a" ), listLine[0] );
    SW_EXPECT_EQUAL( sw::string( "b" ), listLine[1] );
}

/**
 * @brief [StandardInputReaderTest] 상대가 입력을 닫지 않아 읽기가 막혀 있어도 멈춤이 돌아온다
 * @details 변이: 막힌 읽기를 취소하지 않으면 `stop` 이 읽기 스레드를 기다리다 시한에 치명 오류로 프로세스를 끝낸다. 그래서 자식 프로세스에서 돈다 — 같은 샤드의 남은 케이스와 보고를 잃지 않는다.
 */
SW_TEST_CASE( StandardInputReaderTest, StopReturnsWhileTheInputStaysOpen, ._timeout = sw::Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    ScopedStandardInputPipe input;
    SW_REQUIRE_TRUE( input.isReady() );
    sw::StandardInputReader reader;
    reader.start();
    SW_REQUIRE_TRUE( input.write( "ready\n" ) );
    sw::vector<sw::string> listLine;
    const bool             bReceived = sw::test::TestRunner::waitUntil( [&reader, &listLine]()
    {
        reader.pollLines( listLine );
        return listLine.empty() == false;
    } );
    SW_REQUIRE_TRUE_MSG( bReceived, "표준 입력의 첫 줄이 오지 않았다" );
    sw::StandardInputReaderTestAccess::stop( reader ); // 쓰는 끝이 열려 있어 다음 읽기는 막혀 있다
    SW_REQUIRE_TRUE( input.write( "late\n" ) );
    reader.pollLines( listLine );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listLine.size() ); // 멈춘 뒤 쓴 줄은 읽지 않는다
    SW_EXPECT_EQUAL( sw::string( "ready" ), listLine[0] );
}
#endif

/**
 * @brief `Process::Params::_listEnvironment` 는 자식의 환경에만 닿고 부모의 환경은 그대로다. 잘못된 이름과 분리 실행은 조용히 넘기지 않고 진다
 * @details 변이: 덮어쓰기를 무시하면 첫 단언이 지고, 부모 환경을 바꾸면 둘째 단언이 진다.
 */
SW_TEST_CASE( ProcessTest, EnvironmentOverrideReachesOnlyTheChild )
{
    constexpr const utf8* kName = "SW_PROCESS_TEST_ENV_OVERRIDE";
    sw::Process::Params   params;
    params._listEnvironment.push_back( sw::Process::EnvironmentEntry{ kName, "from-option" } );
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "echo", "%SW_PROCESS_TEST_ENV_OVERRIDE%" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "printenv", { kName } );
#else
    #error "Unsupported platform"
#endif
    sw::Process process;
    SW_REQUIRE_TRUE( process.launch( command, params ) );
    sw::string line;
    bool       bFound = false;
    while ( process.readOutputLine( line ) )
    {
        if ( line.find( "from-option" ) != sw::string::npos )
            bFound = true;
    }
    SW_EXPECT_TRUE( process.waitForExit() == 0 ); // 기다리지 못하면 값이 없어 진다
    SW_EXPECT_TRUE( bFound );
    sw::string ignoredValue;
    SW_EXPECT_FALSE( sw::Process::tryReadEnvironment( kName, ignoredValue ) );

    SW_EXPECT_LOG( "Process.InvalidEnvironmentName" );
    SW_EXPECT_LOG( "Process.DetachedEnvironment" );
    sw::Process::Params badParams;
    badParams._listEnvironment.push_back( sw::Process::EnvironmentEntry{ "A=B", "x" } );
    sw::Process badProcess;
    SW_EXPECT_FALSE( badProcess.launch( command, badParams ) );
    SW_EXPECT_FALSE( sw::Process::launchDetached( command, params ) );
}

#if defined( SW_PLATFORM_POSIX )
namespace
{
    /** @brief @p childPid 가 이미 거둬졌으면(이 프로세스의 자식이 아니면 — ECHILD) true 입니다. 좀비 · 아직 도는 자식이면 false 입니다. */
    bool isChildReaped( pid_t childPid )
    {
        int32 status = 0;
        return waitpid( childPid, &status, WNOHANG ) < 0 && errno == ECHILD;
    }
} // namespace

/**
 * @brief [ProcessTest] 도는 자식을 놓으면(소멸) 끝날 때까지 기다려 거둔다 — 좀비가 남지 않는다
 * @details 예전에는 도는 자식을 분리해, 그 자식이 나중에 끝나면 이 프로세스가 끝날 때까지 좀비로 남았다(`waitpid` 가 ECHILD 가 아니라 그 pid 를 준다).
 */
SW_TEST_CASE( ProcessTest, ReleasingARunningChildWaitsAndReapsIt )
{
    pid_t childPid = 0;
    {
        sw::Process process;
        SW_REQUIRE_TRUE( process.launch( sw::Process::Command::fromSearchPath( "sleep", { "0.3" } ) ) );
        childPid = static_cast<pid_t>( process.getProcessID() );
        SW_REQUIRE_TRUE( childPid > 0 );
        SW_EXPECT_LOG( "Process.WaitingOnRelease" ); // 기다림은 놓기 전에 거두지 않은 호출자에게 알린다
    }
    SW_EXPECT_TRUE( isChildReaped( childPid ) );
}

/** @brief [ProcessTest] `Process::ReleaseMode::Terminate` 로 띄운 자식은 놓을 때 죽이고 거둔다 — 기다리지 않고 좀비도 남지 않는다 */
SW_TEST_CASE( ProcessTest, ReleasingWithTerminateKillsAndReapsTheChild )
{
    sw::Process::Params params;
    params._releaseMode                     = sw::Process::ReleaseMode::Terminate;
    pid_t                          childPid = 0;
    const sw::MonotonicNanoseconds start    = sw::MonotonicClock::now();
    {
        sw::Process process;
        SW_REQUIRE_TRUE( process.launch( sw::Process::Command::fromSearchPath( "sleep", { "30" } ), params ) );
        childPid = static_cast<pid_t>( process.getProcessID() );
        SW_REQUIRE_TRUE( childPid > 0 );
    }
    SW_EXPECT_TRUE( isChildReaped( childPid ) );
    SW_EXPECT_TRUE( sw::MonotonicClock::now() - start < sw::Duration::fromSeconds( 10 ) ); // 30 초를 기다리지 않았다
}
#endif

/**
 * @brief 부모와 함께 끝낼 자식(`Process::Params::_bEndWithParent`)은 `Process` 를 놓으면 트리째 끝난다 — 부모가 죽을 때도 같은 장치(Windows Job · Linux 부모 사망 신호)가 끝낸다(감사 E-15)
 * @details 예전에는 Job 에 KILL_ON_JOB_CLOSE 가 없어 에디터가 죽으면 넷 플레이 서버 · 클라이언트가 고아로 남았다. 분리 실행은 이 옵션을 거절한다.
 */
SW_TEST_CASE( ProcessTest, EndWithParentChildEndsWhenReleased )
{
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "ping.exe", { "127.0.0.1", "-n", "30" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "sleep", { "30" } );
#else
    #error "Unsupported platform"
#endif
    sw::Process::Params params;
    params._bEndWithParent = SW_TRUE;
    int32 childID{ 0 };
    {
        sw::Process proc;
        SW_REQUIRE_TRUE( proc.launch( cmd, params ) );
        childID = proc.getProcessID();
        SW_REQUIRE_TRUE( childID > 0 );
    } // 놓는다 — 부모가 죽은 것과 같은 길(마지막 Job 핸들이 닫힌다 · 그룹에 SIGKILL)
    const bool bEnded = sw::test::TestRunner::waitUntil( [childID]()
    { return hasChildEnded( childID ); } );
    SW_EXPECT_TRUE( bEnded );

    SW_EXPECT_LOG( "Process.DetachedEndWithParent" );
    SW_EXPECT_FALSE( sw::Process::launchDetached( cmd, params ) ); // 분리한 자식은 부모와 묶지 않는다
}

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
/**
 * @brief [ProcessTest] Linux 의 부모 사망 신호는 띄운 스레드를 따르므로, 부모와 함께 끝낼 자식을 주 스레드 밖에서 띄우면 거절한다
 * @details 짧게 사는 스레드에서 띄운 자식은 그 스레드가 끝날 때 SIGKILL 을 받아, 살아 있는 부모의 자식이 죽었다.
 */
SW_TEST_CASE( ProcessTest, EndWithParentChildOffMainThreadIsRefused )
{
    SW_EXPECT_LOG( "PosixProcess.EndWithParentOffMainThread" );
    const sw::Process::Command cmd = sw::Process::Command::fromSearchPath( "sleep", { "30" } );
    sw::Process::Params        params;
    params._bEndWithParent = SW_TRUE;
    bool       bLaunched   = true;
    sw::thread launchThread{ sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        sw::Process proc;
        bLaunched = proc.launch( cmd, params );
    } };
    launchThread.join();
    SW_EXPECT_FALSE( bLaunched );
}
#endif

/** @brief [ProcessTest] 분리 실행의 끝 기다리기: 도는 동안은 시한에 걸리고, 끝나면 참이다(id 는 명령을 실제로 도는 프로세스, POSIX 는 손자) */
SW_TEST_CASE( ProcessTest, DetachedExitCanBeAwaited )
{
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "ping.exe", { "127.0.0.1", "-n", "3" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "sleep", { "2" } );
#else
    #error "Unsupported platform"
#endif
    const sw::optional<sw::Process::DetachedID> detached = sw::Process::launchDetached( command );
    SW_REQUIRE_TRUE( detached.has_value() );
    SW_EXPECT_NOT_EQUAL( 0u, detached->_value );
    SW_EXPECT_FALSE_MSG( sw::Process::waitForDetachedExit( *detached, 100 ), "2 초 도는 명령이 0.1 초 안에 끝났다고 했다 — id 가 가운데 프로세스를 가리킨다" );
    SW_EXPECT_TRUE( sw::Process::waitForDetachedExit( *detached, 20000 ) );
}

/** @brief [ProcessTest] 이동 생성 · 이동 대입은 자식을 새 핸들로 넘기고 옛 핸들을 비운다(`swapWith`). 변이: 맞바꾸지 않으면 옛 핸들의 pid 가 남아 진다 */
SW_TEST_CASE( ProcessTest, MoveHandsTheChildOver )
{
#if defined( SW_PLATFORM_WINDOWS )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "cmd.exe", { "/c", "exit", "7" } );
#elif defined( SW_PLATFORM_POSIX )
    const sw::Process::Command command = sw::Process::Command::fromSearchPath( "sh", { "-c", "exit 7" } );
#else
    #error "Unsupported platform"
#endif
    sw::Process first;
    SW_REQUIRE_TRUE( first.launch( command ) );
    const int32 childID = first.getProcessID();
    sw::Process moved( std::move( first ) );
    SW_EXPECT_EQUAL( 0, first.getProcessID() );
    SW_EXPECT_EQUAL( childID, moved.getProcessID() );
    sw::Process assigned;
    assigned = std::move( moved );
    SW_EXPECT_EQUAL( 0, moved.getProcessID() );
    SW_EXPECT_EQUAL( childID, assigned.getProcessID() );
    const sw::expected<int32> exitCode = assigned.waitForExit();
    SW_REQUIRE_TRUE( exitCode.has_value() );
    SW_EXPECT_EQUAL( 7, *exitCode );
}

SW_TEST_FILE_END()
