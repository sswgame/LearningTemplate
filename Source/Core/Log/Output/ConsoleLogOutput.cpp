#include "pch.h"

#include "Core/Log/Output/ConsoleLogOutput.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/LogRecord.h"

#if defined( SW_PLATFORM_LINUX )
    #include <unistd.h>
#elif defined( SW_PLATFORM_ANDROID )
    #include <android/log.h>
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_WEB )
// 따로 들일 OS 헤더가 없다(PlatformOSHeaders · 표준 출력)
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        struct ConsoleLogOutputInternal
        {
            /** @brief 깃발들을 한 원자에 모았다 — 프로세스 전역이다. */
            static inline atomic<uint32> s_flags{ 0 };

            enum class Flag : uint32
            {
                FlushEveryLine   = 1u << 0, ///< 줄마다 비운다(`setFlushEveryLine`)
                Muted            = 1u << 1, ///< 쓰지 않는다(`setMuted`)
                ProblemLinesOnly = 1u << 2, ///< Warning · Error 의 본문만 쓴다(`setProblemLinesOnly`)
            };

            static void setFlag( Flag flag, bool bOn )
            {
                if ( bOn )
                    s_flags.fetch_or( static_cast<uint32>( flag ), std::memory_order_relaxed );
                else
                    s_flags.fetch_and( ~static_cast<uint32>( flag ), std::memory_order_relaxed );
            }
            static bool hasFlag( Flag flag ) { return ( s_flags.load( std::memory_order_relaxed ) & static_cast<uint32>( flag ) ) != 0; }

            /** @brief 이 수준의 줄을 바로 비우는가 — Error 는 늘, 나머지는 `setFlushEveryLine` 일 때. */
            static bool shouldFlush( LogLevel level ) { return level == LogLevel::Error || hasFlag( Flag::FlushEveryLine ); }

            /** @brief Warning · Error 의 본문만 씁니다(`setProblemLinesOnly`). 크래시 경로도 부르므로 할당하지 않고 조각마다 바로 쓴다. */
            static void writeProblemLine( const LogRecord& record )
            {
                if ( record._level != LogLevel::Error && record._level != LogLevel::Warning )
                    return;
                const string_view text = record._formatted.view();
                ParsedLogLine     line{};
                const bool        bParsed = ParsedLogLine::tryParse( text.substr( 0, text.rfind( "\n -> " ) ), line );
                const string_view body    = bParsed ? line._message : text;

                // 본문이 `파일:줄: error:` 로 시작하지 않는 줄(설정 · 파이프라인 전체의 오류)은 심각도만 앞에 붙인다.
                const string_view severity = record._level == LogLevel::Error ? string_view{ "error: " } : string_view{ "warning: " };
                if ( body.substr( 0, body.find( '\n' ) ).find( severity ) == string_view::npos )
                    (void)std::fwrite( severity.data(), 1, severity.size(), stdout );
                (void)std::fwrite( body.data(), 1, body.size(), stdout );
                (void)std::fputs( "\n", stdout );
                if ( shouldFlush( record._level ) )
                    (void)std::fflush( stdout );
            }
        };
    } // namespace

    void ConsoleLogOutput::setFlushEveryLine( bool bFlushEveryLine )
    {
        ConsoleLogOutputInternal::setFlag( ConsoleLogOutputInternal::Flag::FlushEveryLine, bFlushEveryLine );
    }

    void ConsoleLogOutput::setMuted( bool bMuted )
    {
        ConsoleLogOutputInternal::setFlag( ConsoleLogOutputInternal::Flag::Muted, bMuted );
    }

    void ConsoleLogOutput::setProblemLinesOnly( bool bProblemLinesOnly )
    {
        ConsoleLogOutputInternal::setFlag( ConsoleLogOutputInternal::Flag::ProblemLinesOnly, bProblemLinesOnly );
    }

    ConsoleLogOutput::ConsoleLogOutput()
        : _mutex{}
        , _defaultConsoleAttribute{ 0 }
        , _bHasConsole{ SW_FALSE }
        , _pCachedConsoleHandle{ nullptr }
    {
    }

    ConsoleLogOutput::~ConsoleLogOutput()
    {
        ConsoleLogOutput::close();
    }

    bool ConsoleLogOutput::open()
    {
        scoped_lock<mutex> lock{ _mutex };

#if defined( SW_PLATFORM_WINDOWS )
        SetConsoleOutputCP( CP_UTF8 );
        SetConsoleCP( CP_UTF8 );

        const HANDLE consoleHandle = GetStdHandle( STD_OUTPUT_HANDLE );
        DWORD        dwMode{ 0 };
        const bool   bConsoleModeQueried = consoleHandle != nullptr && consoleHandle != INVALID_HANDLE_VALUE && GetConsoleMode( consoleHandle, &dwMode );
        if ( bConsoleModeQueried )
        {
            CONSOLE_SCREEN_BUFFER_INFO consoleInfo{};
            GetConsoleScreenBufferInfo( consoleHandle, &consoleInfo );
            _pCachedConsoleHandle    = consoleHandle;
            _defaultConsoleAttribute = static_cast<uint16>( consoleInfo.wAttributes );
            _bHasConsole             = SW_TRUE;
        }
        else
        {
            _pCachedConsoleHandle = nullptr;
            _bHasConsole          = SW_FALSE;
        }
#elif defined( SW_PLATFORM_LINUX )
        // 터미널이 아니면(journald · 파일 · 테스트 파이프) 색 이스케이프를 쓰지 않는다.
        _bHasConsole = isatty( STDOUT_FILENO ) != 0 ? SW_TRUE : SW_FALSE;
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        _bHasConsole = SW_FALSE; // logcat · 브라우저 콘솔은 색 이스케이프를 받지 않는다
#else
    #error "Unsupported platform"
#endif
        // 콘솔이 없어도 표준 출력에는 언제나 쓸 수 있다. 색만 포기한다.
        return true;
    }

    void ConsoleLogOutput::close()
    {
        scoped_lock<mutex> lock{ _mutex };
        (void)std::fflush( stdout );
        _pCachedConsoleHandle = nullptr;
        _bHasConsole          = SW_FALSE;
    }

    void ConsoleLogOutput::write( const LogRecord& record )
    {
        if ( ConsoleLogOutputInternal::hasFlag( ConsoleLogOutputInternal::Flag::Muted ) )
            return;
        scoped_lock<mutex> lock{ _mutex };
        writeLocked( record );
    }

    void ConsoleLogOutput::writeWithoutWaiting( const LogRecord& record )
    {
        if ( ConsoleLogOutputInternal::hasFlag( ConsoleLogOutputInternal::Flag::Muted ) || _mutex.try_lock() == false )
            return;
        writeLocked( record );
        _mutex.unlock();
    }

    void ConsoleLogOutput::writeLocked( const LogRecord& record )
    {
        if ( ConsoleLogOutputInternal::hasFlag( ConsoleLogOutputInternal::Flag::ProblemLinesOnly ) )
        {
            ConsoleLogOutputInternal::writeProblemLine( record );
            return;
        }
        const LogLevel level    = record._level;
        const utf8*    pMessage = record._formatted.c_str();

#if defined( SW_PLATFORM_WINDOWS )
        const bool   bUseColor     = _bHasConsole && _pCachedConsoleHandle != nullptr;
        const HANDLE consoleHandle = static_cast<HANDLE>( _pCachedConsoleHandle );
        if ( bUseColor )
        {
            static constexpr auto kArrLevelColor = EnumArray<LogLevel, WORD>::makeKeyed( {
                {  LogLevel::Error,                    FOREGROUND_RED | FOREGROUND_INTENSITY},
                {LogLevel::Warning, FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY},
                {   LogLevel::Info,                  FOREGROUND_GREEN | FOREGROUND_INTENSITY},
                {  LogLevel::Trace,                                     FOREGROUND_INTENSITY},
            } );
            SetConsoleTextAttribute( consoleHandle, kArrLevelColor[level] );
        }
        (void)std::fputs( pMessage, stdout );
        if ( ConsoleLogOutputInternal::shouldFlush( level ) )
            (void)std::fflush( stdout );
        if ( bUseColor )
            SetConsoleTextAttribute( consoleHandle, static_cast<WORD>( _defaultConsoleAttribute ) );
        else
            OutputDebugStringA( pMessage );
#elif defined( SW_PLATFORM_ANDROID )
        // 앱의 표준 출력은 /dev/null 이다 — logcat 이 콘솔이다(언리얼 Android 도 __android_log).
        static constexpr auto kArrPriority = EnumArray<LogLevel, int32>::makeKeyed( {
            {  LogLevel::Error,   ANDROID_LOG_ERROR},
            {LogLevel::Warning,    ANDROID_LOG_WARN},
            {   LogLevel::Info,    ANDROID_LOG_INFO},
            {  LogLevel::Trace, ANDROID_LOG_VERBOSE},
        } );
        const int32           priority     = level < LogLevel::Count ? kArrPriority[level] : ANDROID_LOG_INFO;
        __android_log_write( priority, "SW", pMessage );
#elif defined( SW_PLATFORM_POSIX )
        // ANSI 이스케이프: 굵은 빨강(Error), 굵은 노랑(Warning), 굵은 초록(Info), 회색(Trace). 터미널이 아니면(웹은 늘) 색 없이 쓴다.
        static constexpr auto        kArrAnsiColor = EnumArray<LogLevel, const utf8*>::makeKeyed( {
            {  LogLevel::Error, "\033[1;31m"},
            {LogLevel::Warning, "\033[1;33m"},
            {   LogLevel::Info, "\033[1;32m"},
            {  LogLevel::Trace, "\033[0;90m"},
        } );
        static constexpr const utf8* kAnsiReset    = "\033[0m";

        const bool bCanPrintAnsiColor = _bHasConsole && level < LogLevel::Count;
        if ( bCanPrintAnsiColor )
        {
            (void)std::fputs( kArrAnsiColor[level], stdout );
            (void)std::fputs( pMessage, stdout );
            (void)std::fputs( kAnsiReset, stdout );
        }
        else
        {
            (void)std::fputs( pMessage, stdout );
        }
        if ( ConsoleLogOutputInternal::shouldFlush( level ) )
            (void)std::fflush( stdout );
#else
    #error "Unsupported platform"
#endif
    }
} // namespace sw
