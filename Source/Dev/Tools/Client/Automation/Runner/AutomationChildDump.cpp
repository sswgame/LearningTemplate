#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationChildDump.h"

#include "Core/Base/Duration.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Process/Process.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/Windows/ScopedWindowsHandle.h"
    #include "Core/String/StringUtil.h"
    #include "Core/String/fixed_string.h"
    #include "Core/String/formatString.h"

    #include <DbgHelp.h>
#elif defined( SW_PLATFORM_POSIX )
    #include <signal.h>
#elif defined( SW_PLATFORM_WEB )
// 웹은 자식이 없어 OS 헤더가 필요 없다
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    expected<string> AutomationChildDump::request( const Process& child, string_view dumpPath )
    {
#if defined( SW_PLATFORM_WINDOWS )
        const int32 processID = child.getProcessID();
        if ( child.getNativeHandle() == nullptr || processID <= 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the child process is not running - nothing to dump" } );
        const string path{ dumpPath };
        // 파일 층(`PlatformFileUtil`)을 거치지 않고 OS 에 바로 연다(구분자는 실행 파일 이름과 같은 규칙으로 바꾼다).
        string nativePath{ path };
        StringUtil::replaceChar( nativePath, '/', '\\' );
        ScopedWindowsHandle file{ CreateFileW( StringUtil::utf8ToUTF16( nativePath.c_str() ).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr ) };
        if ( file.isValid() == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not create the dump file", path } );
        // 남의 프로세스라 스냅샷이 필요 없다(자기 덤프의 로더 교착은 덤프하는 스레드가 덤프되는 프로세스 안에 있을 때의 일이다 — `WindowsCrashHandler`).
        constexpr MINIDUMP_TYPE kDumpType = static_cast<MINIDUMP_TYPE>( MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory );
        const BOOL              bWritten  = MiniDumpWriteDump( static_cast<HANDLE>( child.getNativeHandle() ), static_cast<DWORD>( processID ), file.get(), kDumpType, nullptr, nullptr, nullptr );
        const DWORD             dumpError = bWritten != FALSE ? ERROR_SUCCESS : GetLastError();
        file.reset(); // 돌려주기 전에 닫는다(부른 쪽이 그 경로를 바로 읽는다)
        if ( bWritten == FALSE )
        {
            fixed_string<constant::buffer::kMax1024> detail;
            detail.assignFormatTruncated( "%# (error %#)", path, static_cast<uint32>( dumpError ) );
            return unexpected( Error{ ErrorKind::ExternalFailure, "MiniDumpWriteDump failed on the child process", detail.view() } );
        }
        return path;
#elif defined( SW_PLATFORM_POSIX )
        (void)dumpPath; // 남의 프로세스를 할당 없이 덤프할 길이 없다 — 자식의 크래시 처리기가 제 보고를 쓴다
        // 크래시 처리기가 스택을 따라가고 보고를 쓰는 시간 — 넘으면 부른 쪽이 죽인다(보고는 반쯤일 수 있다).
        constexpr Duration kCrashReportWait = Duration::fromSeconds( 15 );
        const pid_t        childPid         = static_cast<pid_t>( child.getProcessID() );
        if ( childPid <= 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the child process is not running - nothing to dump" } );
        // 그룹이 아니라 자식 하나에만 보낸다 — 손자의 크래시 보고는 이 멈춤과 무관하다.
        if ( kill( childPid, SIGABRT ) != 0 )
            return unexpected( Error{ ErrorKind::ExternalFailure, "kill(SIGABRT) failed on the child process" } );
        (void)Process::waitForAnyExit( { &child }, kCrashReportWait ); // 보고를 쓰고 끝나면 바로 깬다. 시한을 넘긴 자식은 부른 쪽이 죽인다
        return string( "the child's crash report (SIGABRT - see its CrashReports folder and log)" );
#elif defined( SW_PLATFORM_WEB )
        (void)child;
        (void)dumpPath;
        return unexpected( Error{ ErrorKind::Unsupported, "the browser has no child processes to dump" } );
#else
    #error "Unsupported platform"
#endif
    }
} // namespace sw
