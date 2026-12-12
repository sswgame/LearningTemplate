/**
 * @file WebProcess.cpp
 * @brief 웹(wasm32)의 프로세스 — 브라우저 탭 안이라 다른 프로세스를 띄우거나 기다릴 수 없다.
 * @details 띄우기(`launch` · `launchDetached`)는 이유를 남기고 실패한다 — 그 길(모듈 컴파일 · 외부 도구)은 에디터 · 개발 빌드의 일이고 웹 빌드는 배포 클라이언트다.
 *          URL 열기는 브라우저 새 탭(`window.open`), 호스트 이름은 페이지 주소의 호스트다. 언리얼 HTML5 의 `FPlatformProcess` 도 같은 자리를 비웠다(기억).
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"

#if defined( SW_PLATFORM_WEB )
    #include <thread>
    #include <unistd.h>

// 브라우저 쪽 본문은 WebProcess.js(Emscripten JS 라이브러리)다.
extern "C"
{
    int   swWebOpenURL( const char* pURL );
    char* swWebHostName();
}

namespace sw
{
    void Process::shutdown()
    {
        _bufferedOutput.clear();
        _pNativeHandle = nullptr;
        _processID.store( 0 );
    }

    bool Process::launch( const ProcessCommand& command, const ProcessParams& params )
    {
        (void)params;
        SW_LOG_ERROR_ID( "WebProcess.LaunchUnsupported", "A browser tab cannot launch a process: %#", command._executable );
        return false;
    }

    optional<DetachedProcessID> Process::launchDetached( const ProcessCommand& command, const ProcessParams& params )
    {
        (void)params;
        SW_LOG_ERROR_ID( "WebProcess.LaunchUnsupported", "A browser tab cannot launch a process: %#", command._executable );
        return nullopt;
    }

    bool Process::waitForDetachedExit( DetachedProcessID id, uint32 timeoutMilliseconds )
    {
        (void)id;
        (void)timeoutMilliseconds;
        return true; // 띄운 프로세스가 없다
    }

    bool Process::launchURLPlatform( string_view url )
    {
        const string text( url );
        return swWebOpenURL( text.c_str() ) != 0; // 팝업 차단이면 null — 실패로 알린다
    }

    bool Process::showInFileManager( string_view filePath )
    {
        (void)filePath;
        return false; // 브라우저 파일 시스템(MEMFS · IDBFS)은 OS 파일 관리자에 보이지 않는다
    }

    size_t Process::readOutputBytes( utf8* pBuffer, size_t capacity )
    {
        (void)pBuffer;
        (void)capacity;
        return 0; // 브라우저에는 자식 프로세스가 없다 — 읽을 출력도 없다
    }

    expected<int32> Process::waitForExit()
    {
        return unexpected( Error{ ErrorKind::Unsupported, "the browser has no child processes to wait for" } );
    }

    bool Process::terminate( int32 exitCode )
    {
        (void)exitCode;
        return false;
    }

    bool Process::writeInput( string_view text )
    {
        (void)text;
        return false;
    }

    void Process::closeInput()
    {
    }

    bool Process::requestStop()
    {
        return false;
    }

    #if !defined( SW_SHIPPING )
    expected<string> Process::requestDump( string_view dumpPath )
    {
        (void)dumpPath;
        return unexpected( Error{ ErrorKind::Unsupported, "the browser has no child processes to dump" } );
    }
    #endif

    bool Process::isRunning() const
    {
        return false;
    }

    bool Process::waitForAnyExit( const vector<const Process*>& listProcess, Duration timeout )
    {
        (void)listProcess;
        (void)timeout;
        return true; // 띄운 프로세스가 없다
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
        utf8* const  pHost = swWebHostName();
        const string host  = pHost != nullptr ? string( pHost ) : string();
        free( pHost );
        return host;
    }

    uint32 Process::getUsableProcessorCount()
    {
        const uint32 count = std::thread::hardware_concurrency(); // navigator.hardwareConcurrency — 브라우저에는 친화도 마스크가 없다
        return count == 0 ? 1 : count;
    }

    optional<uint64> Process::readMemoryLimit()
    {
        return nullopt; // 브라우저 힙 상한은 사양 조사가 물리 메모리로 이미 읽는다(sysconf)
    }

    #if !defined( SW_SHIPPING )
    bool Process::isDebuggerPresent()
    {
        return false;
    }
    #endif
} // namespace sw
#endif

// ------------------------------------------------------------------------------
// WebThreadCrashStack: 웹(wasm32)은 시그널이 없어 대체 시그널 스택을 깔 것이 없다. 스택 오버플로는 wasm 트랩(JS 예외)이다.
// ------------------------------------------------------------------------------
#if defined( SW_PLATFORM_WEB )
namespace sw
{
    void ThreadCrashStack::initializeCurrentThread()
    {
    }

    void ThreadCrashStack::releaseCurrentThread()
    {
    }
} // namespace sw
#endif
