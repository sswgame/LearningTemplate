/**
 * @file Process.h
 * @brief 자식 프로세스와 현재 프로세스의 정보를 다루는 공용 API입니다.
 * @details 자식 프로세스 실행·출력·제어·종료, 환경 변수·세션 ID·표준 출력, 스레드 크래시 스택 조회를 제공합니다.
 *          플랫폼별 구현은 `Windows/WindowsProcess.cpp`, `Posix/PosixProcess.cpp`, `Web/WebProcess.cpp`에 있습니다.
 *          표준 입력은 읽기 스레드를 소유하는 `StandardInputReader.h`에서 처리합니다.
 *          서버 종료 신호는 반영 가능한 원인 열거형이 필요해 `Foundation/Process/ShutdownSignal.h`에 둡니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"

namespace sw
{
    class CommandLine;

    /**
     * @struct ProcessCommand
     * @brief 띄울 실행 파일과 인자 목록입니다. `Process` 는 명령을 글 하나로 받지 않습니다 — 인자를 인용하는 일은 `Process` 안 한 곳만 합니다.
     * @details 셸을 거치지 않습니다. POSIX 는 `execv` 로 인자 배열을 그대로 넘기고, Windows 는 `toCommandLine`(CommandLineToArgvW 규칙)으로
     *          인용한 줄을 `CreateProcessW` 에 줍니다. 그래서 인자 안의 공백 · 따옴표 · 역슬래시 · `;` `&` `$` 는 그 인자의 글자일 뿐입니다.
     *          예전에는 부르는 쪽이 따옴표를 손으로 붙였고(이스케이프가 빠진 자리가 여럿이었다), POSIX 는 그 글을 `sh -c` 에 넘겼다.
     *          셸 문법(파이프 · 리디렉션 · `&&`)이 필요하면 셸을 실행 파일로 적는다(`/bin/sh` + `-c`, `cmd.exe` + `/c`) — 그때 셸 문법은 부르는 쪽 몫이다.
     *          실행 파일은 만드는 함수가 종류를 정한다 - 절대 경로(`at`)이거나 검색 경로에서 찾을 이름(`fromSearchPath` - `cmake` · `git`)이다.
     *          예전에는 글에 `/` 가 있는지로 경로인지 이름인지 추측했고(POSIX), Windows 는 `CreateProcessW` 가 작업 폴더까지 뒤졌다 - 상대 경로가 작업 폴더에 따라 달리 풀렸다.
     */
    struct SW_API ProcessCommand
    {

        string         _executable;
        vector<string> _listArgument;
        uint8          _bSearchPath : 1; ///< true 면 `_executable` 은 검색 경로에서 찾을 이름, false 면 절대 경로다
        /** @brief 빈 명령입니다(띄우면 실패한다). */
        ProcessCommand();

        /** @brief 절대 경로 @p executable 을 그대로 띄우는 명령입니다(검색하지 않는다). 인자 목록을 반드시 함께 받는다 - `launch( "a b c" )` 가 컴파일되지 않게. */
        [[nodiscard]] static ProcessCommand at( const AbsolutePath& executable, vector<string> listArgument );
        /** @brief 이름 @p executableName(`git` · `py`)을 검색 경로(PATH)에서 찾아 띄우는 명령입니다. 이름에 구분자가 있으면 띄울 때 실패한다(경로는 `at`). */
        [[nodiscard]] static ProcessCommand fromSearchPath( string_view executableName, vector<string> listArgument );
        /**
         * @brief 검색 경로 글 @p searchPath(플랫폼 구분자 — Windows `;`, 그 밖 `:`)의 칸마다 @p fileName 을 붙여 @p isExecutableFile 이 참인 첫 경로를 돌려줍니다. 없으면 빈 글입니다.
         * @details 절대 경로 칸만 본다. 빈 칸 · `.` · 상대 칸은 작업 폴더 기준이라 거기 심은 실행 파일이 PATH 의 것보다 먼저 돈다(Go `os/exec.LookPath` 가 1.19 부터 거절하는 자리).
         *          Windows 는 따옴표로 감싼 칸을 벗긴다. 두 플랫폼의 `launch` 가 이 함수 하나로 찾는다.
         */
        [[nodiscard]] static string findInSearchPath( string_view fileName, string_view searchPath, bool ( *isExecutableFile )( const string& path ) );
        /**
         * @brief 엔진 실행 파일(App · Server) @p executablePath 를 @p listArgument 로 띄우는 명령입니다. @p parent 가 자동화 실행이면 `-unattended` 를 더합니다(이미 있으면 그대로).
         * @details 자동화 실행(`-unattended` · `-scenario` — `CommandLine::isAutomatedRun`)의 자식도 자동화 실행이어야 한다. 빠지면 자식이 사람의 실행으로 떠
         *          사용자 설정을 읽고 사양으로 품질을 골라(WSL 의 클라이언트가 low) 서버와 합성이 갈렸고, 사람의 설정 · 세이브를 건드렸다.
         *          엔진 자식은 이것으로만 만든다 — 엔진 자식에 `at` 을 직접 부르는 모양은 린트(code-patterns 의 engineChildCommand)가 막고, 자기 자신을 띄울 때는
         *          `FileUtil::getExecutablePath()` 를 넘긴다(File 은 위 층이라 여기서 부르지 않는다). 엔진이 아닌 도구(Tracy · tint · 편집기)는 그 예외 표에 까닭과 함께 있다.
         * @return 경로가 비었으면 빈 명령입니다 — 띄우기가 실패로 알린다.
         */
        [[nodiscard]] static ProcessCommand forEngineChild( const CommandLine& parent, const AbsolutePath& executablePath, vector<string> listArgument );

        /** @brief 실행 파일을 포함해 CommandLineToArgvW 규칙으로 인용한 명령줄입니다. Windows 가 `CreateProcessW` 에 넘기는 글이고, 양쪽 모두 로그에 씁니다. */
        [[nodiscard]] string toCommandLine() const;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 프로세스 출력 한 줄을 받는 콜백입니다.
     * @details 표준 에러는 표준 출력에 합쳐져 들어옵니다. 두 구현 모두 일부러 그렇게 합니다(Windows 는
     *          `si.hStdError = hStdOutWrite`, POSIX 는 자식 프로세스에서 `dup2` 로 둘을 같은 파이프에 겁니다). 빌드 로그처럼 두
     *          스트림이 원래 순서대로 섞여야 읽을 수 있는 출력을 다루는 것이 이 클래스의 용도이기 때문입니다. 그래서 어느 쪽에서
     *          온 줄인지 가려낼 방법은 없습니다.
     */
    using ProcessOutputDelegate = Delegate<void( string_view line )>;
} // namespace sw

namespace sw
{
    /** @brief 자식에게 줄 환경 변수 한 개(이름 · 값)입니다. 값이 비어도 "빈 값으로 정함" 이다. */
    struct ProcessEnvironmentEntry
    {
        string _name{};
        string _value{};
    };
} // namespace sw

namespace sw
{
    /**
     * @brief `Process` 가 아직 도는 자식을 놓을 때(소멸 · 다시 `launch`) 하는 일입니다. 어느 쪽이든 자식을 거둔 뒤 놓는다 — 좀비를 남기지 않는다.
     * @details 언리얼 `FProcState`(Linux)도 도는 자식의 핸들을 닫을 때 끝날 때까지 기다린다. 기다리지 않고 버릴 실행은 `Process::launchDetached`(두 번 fork — init 이 거둔다)다.
     */
    enum class ProcessReleaseMode : uint8
    {
        WaitForExit, ///< 끝날 때까지 기다린다(경고를 남긴다 — 놓기 전에 `waitForExit` · `terminate` 를 부르는 것이 보통이다)
        Terminate,   ///< 그룹째 죽이고(`terminate`) 거둔다 — 놓는 것이 곧 취소인 자식(빌드 · 외부 도구)
    };

    /**
     * @struct ProcessParams
     * @brief 프로세스 생성 옵션입니다.
     */
    struct ProcessParams
    {
        string _workingFolder{};
        bool   _bCreateWindow{ false };
        /** @brief 자식의 표준 입력을 파이프로 연결합니다 — `writeInput` · `closeInput` 으로 씁니다. 끄면 자식의 표준 입력은 비어 있다(NUL · /dev/null). */
        bool _bPipeStandardInput{ false };
        /**
         * @brief Windows 에서 자식을 새 프로세스 그룹으로 띄웁니다(`CREATE_NEW_PROCESS_GROUP`) — `requestStop` 이 그 그룹에 Ctrl+Break 를 보낼 수 있게.
         * @details 모든 자식에 걸면 터미널의 Ctrl+C 가 자식(빌드 중인 컴파일러)에 닿지 않으므로 옵션이다. POSIX 는 늘 자기 그룹이라 무시합니다.
         */
        bool _bNewProcessGroup{ false };
        /**
         * @brief 자식 트리가 이 프로세스(부모)와 함께 끝나게 합니다 — 부모가 비정상 종료해도 자식이 고아로 남지 않는다(감사 E-15: 에디터가 죽으면 넷 플레이 서버 · 클라이언트가 남았다).
         * @details Windows 는 자식을 묶는 Job 에 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 를 걸어 마지막 핸들이 닫힐 때(이 `Process` 를 놓거나 부모가 죽을 때) 트리째 끝낸다.
         *          Linux · Android 는 자식이 `PR_SET_PDEATHSIG`(SIGKILL)을 걸고, 이 `Process` 를 놓을 때도 그룹에 SIGKILL 을 보낸다 — 두 구현이 같은 뜻이다.
         *          그 신호는 띄운 스레드를 따르므로 Linux · Android 는 주 스레드에서만 띄울 수 있고, 다른 스레드에서 띄우면 `launch` 가 오류로 거절한다
         *          (그 밖의 POSIX 는 부모 사망 신호가 없어 놓을 때만 끝낸다). `launch` 만 받는다. `launchDetached` 는 켜면 거절한다(분리한 자식은 부모와 묶지 않는다).
         *          언리얼 `FPlatformProcess::CreateProc` 의 `bLaunchDetached=false` 자식이 에디터 Job 에 묶이는 것과 같은 자리다.
         */
        bool _bEndWithParent{ false };
        /**
         * @brief 이 프로세스의 환경에 덮어써서 자식에게 줄 환경 변수들입니다. 비면 환경을 그대로 물려줍니다.
         * @details `launch` 만 받는다 — `launchDetached` 는 비어 있지 않으면 거절한다(조용히 무시하지 않는다). 이름이 비었거나 `=` 를 품으면 launch 가 실패합니다.
         *          부모 프로세스의 환경은 바뀌지 않는다(`Process::trySetEnvironment` 은 부모 전체에 새고 다른 스레드가 읽는다).
         */
        vector<ProcessEnvironmentEntry> _listEnvironment{};
        /** @brief 아직 도는 자식을 놓을 때 할 일입니다(`ProcessReleaseMode`). `launchDetached` 는 쓰지 않는다(놓을 자식이 없다). */
        ProcessReleaseMode _releaseMode{ ProcessReleaseMode::WaitForExit };
    };
} // namespace sw

namespace sw
{
    /** @brief 분리 실행한 프로세스의 id 입니다 — Windows 는 띄운 프로세스, POSIX 는 두 번 fork 한 손자(실제로 명령을 도는 쪽)의 id 다(`Process::launchDetached`). */
    struct DetachedProcessID
    {
        uint32 _value{ 0 };
    };

    /**
     * @class Process
     * @brief 외부 OS 프로세스를 만들고, 표준 출력을 파이프로 받아 오고, 종료를 기다리는 클래스입니다.
     * @details 두 구현이 같은 일을 합니다. Windows 는 `CreateProcess`, POSIX 는 `fork` + `exec` 으로 자식을 만들고, 양쪽 모두
     *          자식을 직접 들고 있습니다. 그래서 pid 조회 · 강제 종료 · 실행 중인지 확인이 모두 됩니다. 달라지는 곳은 두
     *          군데뿐이고 각 함수 주석에 적어 두었습니다. 종료 코드를 정해 줄 수 있는지(`terminate`), 그리고 시그널로 죽은
     *          자식의 종료 코드를 무엇으로 볼지(`waitForExit`)입니다.
     */
    class SW_API Process
    {
    public:
        /** @brief 빈 프로세스 핸들로 만듭니다. */
        Process();
        /**
         * @brief 파이프를 닫고 자식을 거둔 뒤 자원을 정리합니다. 아직 돌면 `ProcessParams::_releaseMode` 대로 기다리거나 죽인 뒤 거둡니다.
         * @details 예전에는 도는 자식을 분리했다 — POSIX 에서는 그 자식이 나중에 끝나면 이 프로세스(에디터 · 서버)가 끝날 때까지 좀비로 남았다.
         *          기다리지 않을 실행은 `launchDetached` 를 쓴다. 파이프를 먼저 닫으므로 출력에 막힌 자식은 EPIPE 로 끝난다.
         */
        ~Process();

        Process( const Process& )            = delete;
        Process& operator=( const Process& ) = delete;

        Process( Process&& other ) noexcept;
        Process& operator=( Process&& other ) noexcept;

        /**
         * @brief 자식 프로세스를 비동기로 실행하고 입출력 파이프를 연결합니다.
         * @param command 실행 파일과 인자(셸을 거치지 않는다 — `ProcessCommand`)
         * @param params 작업 디렉터리 등 프로세스 옵션
         * @return 프로세스를 만들었으면 true. 실행 파일이 비었거나 찾지 못하면 false 입니다(POSIX 도 셸의 127 이 아니라 여기서 진다).
         */
        bool launch( const ProcessCommand& command, const ProcessParams& params = {} );

        /**
         * @brief 파이프에서 다음 출력 한 줄을 읽습니다.
         * @param outLine 읽은 줄을 담을 버퍼
         * @return 읽었으면 true, EOF 이거나 파이프가 닫혔으면 false
         * @details 줄 분리는 모든 플랫폼이 이 함수 하나다(`takeBufferedLine`) — 플랫폼은 바이트 조각 읽기(`readOutputBytes`)만 한다. 예전에는 POSIX 가 `fgets` 한 번의
         *          결과(4095 바이트)를 한 줄로 돌려 긴 줄(zenity 다중 선택)이 둘로 쪼개졌다(언리얼 `FMonitoredProcess` 도 조각을 쌓아 개행으로 자르는 코드 하나다).
         */
        [[nodiscard]] bool readOutputLine( string& outLine );
        /**
         * @brief @p inoutBuffer 에 끝난 줄이 있으면 떼어 @p outLine 에 담고(개행 문자는 뺀다) true 입니다. CRLF 는 개행 하나다.
         * @details 버퍼 끝의 `\r` 은 다음 조각이 `\n` 일 수 있어 @p bEndOfStream 이 아니면 보류한다(조각 경계의 CRLF 가 빈 줄을 만들지 않는다).
         *          @p bEndOfStream 이면 개행 없이 남은 마지막 줄도 꺼낸다(`echo -n quit | server` 의 마지막 명령). 자식 출력과 표준 입력(`StandardInputReader`)이 이 함수 하나로 나눈다.
         *          개행 없이 `kMaxBufferedLineBytes` 를 넘은 조각은 그 자리(UTF-8 글자 경계)에서 잘라 한 줄로 낸다.
         */
        [[nodiscard]] static bool takeBufferedLine( string& inoutBuffer, bool bEndOfStream, string& outLine );
        /** @brief 개행을 기다리며 쌓는 줄 조각의 상한(1 MiB)입니다. 개행을 보내지 않는 자식 · 입력이 버퍼를 끝없이 키우지 않게 한다. */
        static constexpr size_t kMaxBufferedLineBytes = constant::memory::kBytesPerMegabyte;

        /**
         * @brief 프로세스가 끝나기를 기다리고 종료 코드를 반환합니다.
         * @return 프로세스 종료 코드. 기다릴 자식이 없거나(띄우지 않음 · 이미 거둠 · 웹) OS 대기가 실패하면 그 까닭의 오류입니다 — 예전에는 -1 이라
         *         -1 로 끝난 프로세스와 갈리지 않았다. POSIX 에서 시그널로 죽은 자식은 `128 + 시그널 번호` 입니다(셸 규약.
         *         예: SIGKILL 이면 137). 시그널로 죽은 프로세스에는 종료 코드가 없기 때문입니다.
         * @details 두 플랫폼 모두 여기서 자식을 놓습니다(POSIX 는 회수하고 pid 를, Windows 는 프로세스 핸들을). POSIX 의 pid 는 OS 가 곧 재사용하므로
         *          계속 보관하면 나중에 다른 자식을 회수하게 됩니다. 그래서 `waitForExit` 뒤의 `getProcessID` 는 0 이고, 두 번째 `waitForExit` 은 오류입니다.
         */
        [[nodiscard]] expected<int32> waitForExit();

        /**
         * @brief 프로세스에 강제 종료를 요청합니다.
         * @param exitCode 자식에게 줄 종료 코드. POSIX 에서는 이 값을 쓸 수 없습니다. 시그널로 죽이므로 종료 코드를 정해 줄
         *                 방법이 없고, `waitForExit` 이 `128 + SIGKILL` 을 반환합니다.
         * @return 요청이 받아들여지면 true
         * @details 반환됐다고 해서 자식이 이미 죽은 것은 아닙니다. 죽었는지 확인해야 한다면 `waitForExit` 으로 기다리십시오.
         *          그 전까지는 `isRunning` 도 true 일 수 있습니다. 다른 스레드가 `readOutputLine` 을 돌고 있어도 안전합니다. 자식이
         *          죽으면 파이프의 쓰기 쪽이 닫혀 그 스레드의 읽기가 false 를 반환합니다. POSIX 는 프로세스 그룹째 죽입니다.
         *          자식이 띄운 손자 프로세스(빌드라면 cmake 가 띄운 컴파일러)까지 멈춰야 취소가 끝나기 때문입니다. Windows 는 같은 뜻으로 Job 객체째 죽입니다 —
         *          루트만 죽이면 손자(`git` 이 띄운 `git-lfs`)가 출력 파이프를 쥐고 있어 읽는 스레드가 손자가 끝날 때까지 막힌다.
         */
        bool terminate( int32 exitCode = 1 );

        /**
         * @brief 자식의 표준 입력에 씁니다(`_bPipeStandardInput` 으로 띄웠을 때만). 다 쓰면 true, 자식이 입력을 닫았으면(EPIPE) false 입니다.
         * @details POSIX 는 쓰는 동안만 이 스레드에서 SIGPIPE 를 막는다. 처리기를 전역으로 무시로 바꾸면 그 설정이 exec 를 넘어 이후 띄우는 모든 자식에 상속된다.
         */
        [[nodiscard]] bool writeInput( string_view text );
        /** @brief 자식의 표준 입력을 닫습니다(자식은 EOF 를 받는다). 두 번 불러도 됩니다. */
        void closeInput();
        /**
         * @brief 자식에게 정상 종료를 요청합니다(강제 종료인 `terminate` 와 다르다). 보냈으면 true 입니다.
         * @details POSIX 는 자식의 프로세스 그룹에 SIGTERM(`launch` 가 자식을 제 그룹의 우두머리로 만든다 — 자식이 띄운 손자까지 닿는다).
         *          Windows 는 `CTRL_BREAK_EVENT` 를 자식의 프로세스 그룹에 보낸다(`_bNewProcessGroup` 으로 띄운 자식만). 이 프로세스가 콘솔에
         *          붙어 있지 않으면 보낼 수 없어 false 입니다(서비스 · 콘솔 없는 CI) — 부르는 쪽은 표준 입력 명령 같은 다른 길을 씁니다.
         */
        [[nodiscard]] bool requestStop();

#if !defined( SW_SHIPPING )
        // 개발 전용이다. 부르는 곳은 DevTools 자동화 실행기 하나다(배포 크래시 보고는 자기 덤프 `CrashHandler` 를 쓴다).
        /**
         * @brief 죽이기 전에 자식의 모든 스레드 스택을 남깁니다 — 멈춘 자식을 시한으로 죽이는 부모가 부른다(`AutomationPerBackend`, 언리얼 Gauntlet 의 시한 덤프 자리).
         * @details Windows 는 자식 핸들로 미니덤프(모든 스레드의 스택 · 스레드 정보)를 @p dumpPath 에 쓴다 — 쓰는 동안 자식의 스레드가 멈추고 다 쓰면 다시 돈다.
         *          POSIX 는 살아 있는 남의 프로세스를 할당 없이 덤프할 길이 없어 자식에게 SIGABRT 를 보내 자식의 크래시 처리기가 제 보고를 쓰게 하고, 끝나기를 잠깐 기다린다
         *          (@p dumpPath 는 쓰지 않는다). 어느 쪽이든 자식을 죽이는 것은 부른 쪽의 `terminate` 다.
         * @return 남긴 자리(Windows 는 @p dumpPath, POSIX 는 자식의 크래시 보고)를 적은 글입니다. 띄우지 않았거나 쓰지 못하면 그 까닭입니다.
         */
        [[nodiscard]] expected<string> requestDump( string_view dumpPath );
#endif

        /**
         * @brief 프로세스가 아직 실행 중인지 반환합니다.
         * @details 양쪽 모두 OS 에 직접 묻습니다. POSIX 는 `waitid(WNOHANG | WNOWAIT)` 라서 묻기만 하고 회수하지는 않습니다.
         *          회수하면 이어서 부를 `waitForExit` 이 종료 코드를 잃기 때문입니다. 자기가 보관한 플래그만 보면 자식이 스스로
         *          끝나도 true 로 남습니다.
         */
        bool isRunning() const;
        /**
         * @brief @p listProcess 가운데 하나라도 끝나거나 @p timeout 이 지날 때까지 잠듭니다. 끝난 것이 있으면 true 입니다(거두지 않는다 — 종료 코드는 `waitForExit`).
         * @details 여러 자식을 시한과 함께 지켜보는 쪽(`AutomationPerBackend`)이 `isRunning` 을 간격마다 묻지 않게 한다. Windows 는 프로세스 핸들을 함께 기다리고(64 개까지),
         *          POSIX 는 자식마다 pidfd 를 열어 `poll` 한다. 띄우지 않았거나 이미 거둔 것이 섞여 있으면 바로 true, 빈 목록이면 기다릴 것이 없어 바로 false 다.
         */
        [[nodiscard]] static bool waitForAnyExit( const vector<const Process*>& listProcess, Duration timeout );

        /**
         * @brief 프로세스 ID 를 반환합니다. 시작하기 전에는 0 입니다.
         * @details `waitForExit` 이 자식을 놓은 뒤에도 0 입니다.
         */
        int32 getProcessID() const { return _processID.load(); }
        /** @brief 네이티브 프로세스 핸들입니다(Windows: HANDLE, POSIX: pid 를 그대로 담은 값). */
        void* getNativeHandle() const { return _pNativeHandle; }

        /**
         * @brief 동기 실행 도우미입니다. 프로세스를 실행하고, 출력을 델리게이트로 바로바로 넘기며, 끝날 때까지 기다립니다.
         * @param command 실행 파일과 인자
         * @param params 작업 디렉터리 등 프로세스 옵션
         * @param onOutput 출력 줄을 받을 델리게이트(표준 에러가 합쳐져 들어옵니다)
         * @return 띄웠으면 그 프로세스의 종료 코드, 띄우지 못했으면(실행 파일 없음 · 빈 명령) 명령줄이 대상인 오류입니다.
         *         예전에는 띄우기 실패도 종료 코드 -1 이라 -1 로 끝난 프로세스와 갈리지 않았고, 부르는 쪽마다 -1 을 따로 비교했다.
         */
        [[nodiscard]] static expected<int32> execute( const ProcessCommand& command, const ProcessParams& params = {}, const ProcessOutputDelegate& onOutput = {} );

        /**
         * @brief 출력을 받지 않고 기다리지도 않고 프로세스를 띄웁니다. 띄웠으면 true 입니다(종료 코드는 볼 수 없습니다).
         * @details 뷰어 · 새 창 게임처럼 사용자가 닫을 때까지 사는 프로그램을 띄울 때 씁니다. `execute` 는 출력 파이프가 닫힐
         *          때까지 기다리므로, 그런 프로그램(또는 그것이 띄운 손자)이 파이프를 물고 있으면 부른 스레드가 그동안 멈춥니다.
         *          언리얼의 `CreateProc( bLaunchDetached )` 에 해당합니다.
         *          자식은 이 프로세스의 핸들 · 서술자를 하나도 물려받지 않습니다(POSIX 는 표준 입출력을 /dev/null 로, 두 번 fork 해
         *          좀비를 남기지 않습니다).
         * @return 띄운 프로세스의 id 입니다(`waitForDetachedExit` 로 끝을 기다릴 수 있다). 띄우지 못했으면 없음이고 이유는 로그로 남겼다.
         */
        static optional<DetachedProcessID> launchDetached( const ProcessCommand& command, const ProcessParams& params = {} );
        /**
         * @brief 분리 실행한 프로세스 @p id 가 끝날 때까지 많아야 @p timeoutMilliseconds 기다립니다. 끝났거나 이미 없으면 true 입니다.
         * @details 핸들을 들지 않은 실행이라 id 로 찾는다. 끝난 뒤 같은 id 를 다른 프로세스가 받으면 그것을 기다릴 수 있다(짧게 기다리는 테스트 · 도구만 쓴다).
         *          Windows 는 `OpenProcess( SYNCHRONIZE )` 의 대기, POSIX 는 pidfd 의 `poll` 이다(손자는 제 자식이 아니라 `waitpid` 로 기다릴 수 없다).
         */
        [[nodiscard]] static bool waitForDetachedExit( DetachedProcessID id, uint32 timeoutMilliseconds );

        /**
         * @brief 기본 브라우저로 @p url 을 엽니다. 기다리지 않습니다. 띄웠으면 true, `isOpenableURL` 이 거절하거나 띄우지 못하면 오류를 남기고 false 입니다.
         * @details Windows 는 `ShellExecuteW( "open" )`(언리얼 `FPlatformProcess::LaunchURL` 과 같다), POSIX 는 `xdg-open <주소>` 를 셸 없이 인자 하나로, 웹은 `window.open` 입니다.
         *          세 처리기 모두 주소의 스킴에 걸린 프로그램을 띄우므로(`file:` 은 실행 파일, `ms-msdt:` 같은 처리기) 입구에서 http(s) 만 통과시킨다.
         *          주소는 로그인 흐름에서 서버 · 플랫폼 응답으로 올 수 있다.
         */
        static bool launchURL( string_view url );
        /**
         * @brief @p url 이 `http://` · `https://`(대소문자 무시) 뒤에 비지 않은 호스트가 오고, RFC 3986 글자(비예약 · 예약 · `%`) 가운데 따옴표 · `$` 를 뺀 것만 쓰면 true 입니다.
         * @details 공백 · 따옴표 · 역슬래시 · 백틱 · `$` · 제어 문자를 거절한다. 셸을 거치지는 않지만 `xdg-open` 이 셸 스크립트라 잘못 만든 주소를 입구에서 거른다.
         *          외부 로그인 주소는 쿼리를 퍼센트 인코딩하므로(`PercentUtil::encode`) 이 규칙에 걸리지 않는다.
         */
        [[nodiscard]] static bool isOpenableURL( string_view url );

        /**
         * @brief 파일 관리자에서 @p filePath 를 고른 채 엽니다. 기다리지 않습니다. 열었으면 true 입니다.
         * @details Windows 는 `SHOpenFolderAndSelectItems`(탐색기 창을 쓰거나 새로 연다), POSIX 는 선택한 채로 열기 표준이 없어 그 폴더를 `xdg-open` 합니다.
         *          예전에는 `explorer.exe /select,"<경로>"` 를 띄웠는데, explorer 의 인자 규칙이 CommandLineToArgvW 와 달라 인용 규칙 밖의 예외가 필요했다.
         */
        static bool showInFileManager( string_view filePath );

        /** @brief 이 프로세스의 ID 입니다. 같은 폴더를 나눠 쓰는 프로세스끼리 파일 이름이 겹치지 않게 가를 때 씁니다. */
        static int32 getCurrentProcessID();
        /**
         * @brief 이 프로세스를 정리 없이 곧바로 끝냅니다(멈춤 감시 · 테스트 시한 — 멈춘 스레드가 잠금을 쥐고 있을 수 있는 자리).
         * @details `std::_Exit` 는 Windows(UCRT)에서 `ExitProcess` 로 모든 DLL 의 분리 처리(모듈 정적 소멸자)를 부르는 스레드에서 돌려, 멈춤 감시 스레드가 에디터 모듈의
         *          정적 소멸자를 돌다 `reportFatalError`(에디터 상태를 다른 스레드에서 읽음)로 끝났다. Windows 는 `TerminateProcess`, POSIX 는 `_exit` 다.
         */
        [[noreturn]] static void exitImmediately( int32 exitCode );

        /**
         * @brief 이 기계의 호스트 이름입니다. 얻지 못하면 빈 글입니다.
         * @details 프로세스마다 남긴 파일(트레이스 등)이 같은 기계에서 나왔는지 가를 때 씁니다 — 같은 기계면 단조 시계를 나눠 쓴다.
         */
        static string getHostName();

        /**
         * @brief 이 프로세스가 쓸 수 있는 논리 프로세서 수입니다(최소 1). 워커 풀 크기와 사양 조사는 이 값을 씁니다.
         * @details `std::thread::hardware_concurrency` 는 기계 전체를 세어 친화도 · Job Object(부하 검증의 하드웨어 흉내 `py -3 -m Scripts load`) ·
         *          컨테이너 CPU 몫을 보지 못한다. Windows 는 프로세스 친화도 마스크의 비트 수를 Job Object CPU 속도 제한(`JobObjectLimit::readProcessorLimit`)으로, 리눅스 · Android 는 `sched_getaffinity` 의 비트 수를 컨트롤 그룹 CPU 몫
         *          (`ControlGroup::readProcessorLimit`)으로 자른 값이고, 못 읽으면 기계 전체 값이다. 몫을 읽으려고 스레드 형식(Core 층 1)이 아니라 여기 둔다.
         */
        static uint32 getUsableProcessorCount();
        /**
         * @brief OS 가 이 프로세스에 건 메모리 한도(바이트)입니다. Windows 는 Job Object(`JobObjectLimit::readMemoryLimit`), 리눅스 · Android 는 컨트롤 그룹
         *        (`ControlGroup::readMemoryLimit`)이고, 웹이거나 한도가 없으면 비어 있다. 사양 조사가 물리 메모리와 작은 쪽을 고른다.
         * @details `getUsableProcessorCount` 와 같은 자리다. 플랫폼마다 한도를 읽는 형식이 달라도 부르는 쪽은 이것 하나만 부른다.
         */
        [[nodiscard]] static optional<uint64> readMemoryLimit();

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        /**
         * @brief 커널 의사 파일(`/proc` · `/sys`) 하나를 끝까지 읽습니다. 열지 못하면(없음 · 권한 · SELinux 거절) `Missing`, 읽기 오류나 1 MB 를 넘으면 `Invalid` 입니다.
         * @details 로그를 남기거나 파일 읽기 관찰자를 호출하지 않습니다. `/proc` · `/sys`는 일반 디스크 파일이 아니며, 없는 cgroup 파일도 흔하므로 호출자가 건너뜁니다.
         *          파일 크기를 먼저 재는 `FileUtil` 방식은 크기가 0인 procfs에서 빈 결과를, 보통 4096으로 보이는 sysfs에서 짧은 읽기 오류를 낼 수 있습니다.
         */
        [[nodiscard]] static ReadResult readKernelFile( string_view path, string& outText );
#endif

#if !defined( SW_SHIPPING )
        // 개발 전용이다. 부르는 곳은 넷 디버거 대기(`NetEndpoint` 의 개발 갈래)와 테스트 실행기뿐이다.
        /**
         * @brief 이 프로세스에 디버거가 붙어 있는지 OS 에 묻습니다.
         * @details Windows 는 `IsDebuggerPresent`(PEB 를 읽어 싸다), Linux 는 `/proc/self/status` 의 `TracerPid`(파일을 읽는다 — 자주 부르는
         *          쪽은 답을 잠시 들고 있는다). 중단점에 멈춘 동안 시간 초과를 늦추는 데 쓴다(`NetEndpoint` 디버거 대기).
         */
        static bool isDebuggerPresent();
#endif

        // --- 환경 변수 ---
        // 프로세스의 환경 변수를 읽고 정하는 유일한 자리입니다. `std::getenv` · `GetEnvironmentVariable` 을 부르는 곳은 플랫폼 Process 구현 파일의 이 절뿐입니다.
        // 환경 변수에는 세 상태가 있다(없음, 빈 값 `FOO=`, 값 있음). 곳곳에서 `getenv` 를 직접 부르면 빈 값을 없음으로 읽는 곳과 있음으로 읽는 곳이 갈린다.
        // 그래서 읽기를 두 함수로 나눠 호출 쪽이 정책을 이름으로 고른다(Godot `OS::get_environment` · `has_environment` 자리). 씬 환경(`EnvironmentUtil`)과 무관합니다.
        // Windows 는 `GetEnvironmentVariableW` 로 읽어 UTF-8 로 돌려준다(CRT 의 `getenv` 는 ANSI 코드 페이지라 한글 사용자 이름이 든 `LOCALAPPDATA` 가 깨진다). 정하기는 OS 환경과
        // CRT 복사본을 함께 바꾼다(CRT 를 쓰는 서드파티 코드인 Tracy 클라이언트가 `getenv` 로 읽는다). 메인 스레드 설정 단계에서 쓰는 것을 전제로 한다(`setenv` 는 스레드 안전하지 않다).

        /**
         * @brief 변수 @p name 이 정해져 있으면 값을 @p outValue 에 담고 true 입니다. 빈 값도 true 이며 @p outValue 는 빈 글입니다.
         * @details 사용자가 일부러 비워 정한 값을 존중해야 하는 변수(허용 목록 · 비밀 · 명시적 선택)가 쓴다.
         * @return 변수가 없으면 false 이고 @p outValue 는 비어 있습니다.
         */
        [[nodiscard]] static bool tryReadEnvironment( string_view name, string& outValue );
        /** @brief `tryReadEnvironment` 와 같지만 빈 값을 없음으로 읽습니다(값이 있을 때만 true). 경로 · 포트처럼 빈 글이 쓸모없는 변수가 쓴다(빈 `HOME` 으로 상대 경로를 만들지 않는다). */
        [[nodiscard]] static bool tryReadEnvironmentNonEmpty( string_view name, string& outValue );
        /** @brief 변수 @p name 을 @p value 로 정합니다(이미 있으면 바꿉니다). 이름이 비었거나 `=` 를 품었거나 OS 가 거절하면 false 입니다. */
        [[nodiscard]] static bool trySetEnvironment( string_view name, string_view value );
        /** @brief 변수 @p name 이 정해져 있는지(빈 값 포함)만 묻습니다. 값이 필요 없는 "자식 역할이다" 같은 표식 검사용입니다. */
        [[nodiscard]] static bool hasEnvironment( string_view name );
        /** @brief 변수 @p name 을 지웁니다(없던 변수도 true). 이름이 비었거나 `=` 를 품었거나 OS 가 거절하면 false 입니다. */
        [[nodiscard]] static bool tryUnsetEnvironment( string_view name );

        /**
         * @brief 이 실행을 다른 실행과 가르는 16 자리 16진수 세션 ID 입니다(언리얼 `FApp::GetSessionId`). 로그 파일 이름 · 크래시 파일 이름 · 텔레메트리가 같은 값을 써서 짝지어집니다.
         * @details 프로세스 ID 처럼 실행마다 하나이고 바뀌지 않는 값이라 프로세스 값이다(로그가 크래시 모듈에 기대지 않게 여기에 둔다). 처음 부를 때 시각과 난수를 섞어 정한다.
         *          처음 부르는 스레드가 여럿일 수 있다(로그 워커가 파일을 여는 순간과 크래시 보고 스레드가 덤프 경로를 만드는 순간). 함수 지역 정적 초기화(스레드 안전)로
         *          한 값만 보이게 한다. 크래시 처리기는 설치할 때 미리 불러 크래시 경로에서 만들지 않는다. 할당하지 않는다.
         */
        static const utf8* getSessionID();

        /**
         * @brief @p text 를 표준 출력에 그대로 쓰고 바로 비웁니다(줄바꿈을 붙이지 않습니다). 다 썼으면 true 입니다.
         * @details 명령줄 도구의 결과 글(도움말 · 목록)용이다. 로그(`SW_LOG_*`)는 시각 · 범주 머리를 붙이고 로그 수준에 따라 사라지므로, 사람이나 스크립트가 그대로 읽는
         *          출력(`-help` 의 인자 목록)은 이것으로 쓴다. 실패 알림은 로그이고, 로거가 서기 전이면 `SW_LOW_LEVEL_ERROR` 다. 표준 출력을 직접 부르는 자리는 `Process.cpp` 의 이 함수 하나다.
         */
        [[nodiscard]] static bool writeStandardOutput( string_view text );

    private:
        void shutdown();
        /** @brief (플랫폼) 출력 파이프에서 바이트를 @p capacity 까지 읽습니다. 끝(EOF · 닫힘)이면 0 입니다. 읽을 것이 올 때까지 막힌다. */
        [[nodiscard]] size_t readOutputBytes( utf8* pBuffer, size_t capacity );
        /** @brief (플랫폼) `isOpenableURL` 을 통과한 @p url 을 기본 브라우저로 엽니다. */
        [[nodiscard]] static bool launchURLPlatform( string_view url );

    private:
        void*  _pNativeHandle;
        void*  _pStdOutRead;
        void*  _pNativeThread;
        void*  _pNativeJob;  ///< 자식 트리를 묶는 Job 객체(Windows) — `terminate` 가 손자까지 죽인다(POSIX 의 프로세스 그룹). POSIX 는 nullptr
        void*  _pStdInWrite; ///< 표준 입력 파이프의 쓰는 끝(Windows HANDLE, POSIX 는 서술자 + 1 — 0 은 없음)
        string _bufferedOutput;
        /**
         * @brief 자식의 pid(없으면 0). 원자다 — `terminate` 는 다른 스레드가 `readOutputLine` · `waitForExit` 을 도는 중에 불리는 것이
         *        계약이고(`ModuleCompiler::cancel` · 테스트의 자식 시한), `waitForExit` 은 거둔 뒤 이것을 0 으로 쓴다(보통 정수면 ThreadSanitizer 가
         *        두 스레드의 쓰기를 짚는다).
         */
        atomic<int32>      _processID;
        ProcessReleaseMode _releaseMode;      ///< 아직 도는 자식을 놓을 때 할 일(`launch` 의 옵션)
        bool               _bNewProcessGroup; ///< `requestStop` 이 보낼 수 있는 자식인가(Windows) NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
        bool               _bEndWithParent;   ///< 놓을 때 자식 트리를 끝낸다(`ProcessParams::_bEndWithParent` — POSIX 의 shutdown 이 본다) NOLINT(sw-bool-flag): 위 칸과 같은 형식으로 둔다(이동 생성이 칸마다 옮긴다)
    };
} // namespace sw

// ------------------------------------------------------------------------------
// ThreadCrashStack — 스레드마다 크래시 보고가 쓸 스택 영역을 준비합니다(스택 오버플로 대비).
// ------------------------------------------------------------------------------
namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) ThreadCrashStack — 스레드 시작 때 부르는 준비. 크래시 보고(`CrashHandler`, Diagnostics)보다 아래층이라
    //    작업 스레드를 띄우는 곳(로그 백엔드 · 파일 · 태스크)이 보고기를 몰라도 부를 수 있다
    // ------------------------------------------------------------------------------
    /** @brief 스레드별 크래시 스택 준비입니다. */
    struct SW_API ThreadCrashStack
    {
        /**
         * @brief 이 스레드에서 스택 오버플로가 나도 리포트를 쓸 수 있게 준비합니다. 엔진이 만드는 스레드는 시작할 때 부릅니다.
         * @details 스택 오버플로는 스택이 바닥난 채로 핸들러에 들어옵니다. 준비가 없으면 핸들러가 첫 호출에서 다시 넘쳐 **아무것도 남기지
         *          못합니다**(실측: 덤프 파일 0 바이트). Windows 는 `SetThreadStackGuarantee` 로 넘친 뒤에 쓸 영역을 남겨 두고, POSIX 는
         *          이 스레드 전용 대체 시그널 스택을 깝니다 — `sigaltstack` 은 스레드마다라, `CrashHandler::install` 을 부른 스레드만으로는 덮이지 않습니다.
         *          핸들러 설치 전에 불러도 됩니다(로거 작업 스레드가 그렇다). 두 번 불러도 됩니다.
         */
        static void initializeCurrentThread();

        /**
         * @brief 이 스레드의 준비를 정리합니다(POSIX 는 대체 스택을 끄고 돌려줍니다, Windows 는 할 일이 없습니다).
         * @details `CrashHandler::uninstall`(마지막 처리기)이 부른 스레드의 것을 정리합니다. 다른 스레드의 것은 그 스레드가 끝날 때 돌려줍니다.
         */
        static void releaseCurrentThread();
    };
} // namespace sw
