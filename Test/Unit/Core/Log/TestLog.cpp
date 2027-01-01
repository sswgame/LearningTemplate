#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Logger.h"
#include "Core/Log/Output/ConsoleLogOutput.h"
#include "Core/Log/Output/FileLogOutput.h"
#include "Core/Log/Output/ILogOutput.h"
#include "Core/Log/Output/JSONLinesLogOutput.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/DateTime.h"
#include "Core/Time/WallClock.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Log/Backend/AsyncLogBackendTestAccess.h"
#include "Unit/Core/Log/FormattedLogCapture.h"
#include "Unit/Core/Log/LogContextTestAccess.h"
#include "Unit/Core/Log/LoggerTestAccess.h"
#include "Unit/Core/Log/ScopedGlobalLogBackend.h"

#include <cstdlib>

namespace sw
{
    /** @struct LogRecordLineTextTestAccess @brief `LogRecord::LineText` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LogRecordLineTextTestAccess
    {
        static bool isInline( const LogRecord::LineText& self ) { return self.isInline(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestLog )

// 로그 — 전역 백엔드 · 폴더, 레벨마다 리스너까지 닿기, 런타임 상세도, 컴파일 상한, id 로 찾기, 서식 치환, 잘못된 UTF-8, 호출자,
// 여러 스레드 · 큰 묶음 · 리스너 붙였다 떼기, 출력 장치 상한, 잘못된 바이트만 바꾸기, 같은 이름 파일의 호출자, 시간별 파일 장치,
// 자식 역할(`SW_TEST_CHILD_ROLE`)로 보는 교착 · 콘솔 · stderr · 백엔드 없는 리스너, 크래시 flush 가 장치 락에서 기다리지 않기, 큐가 찬 줄의 순서.
// 옛 `ReleaseListenerCodeWithinDropsOnlyThatRange` 는 옮기지 않았다 — `removeListenerCodeWithin` 이 지금 백엔드에 없다.
// 케이스가 일부러 내는 Warning · Error 는 테스트 id(`Test.Log*`)를 붙이고 `SW_EXPECT_LOG` 로 적는다(실행기가 그 밖의 Warning · Error 를 실패로 센다).

namespace
{
    // LogCapture 는 모든 빌드에서 쓴다 — 로그가 검사 구성 전용이 아니게 됐으므로 검증도 그래야 한다.
    /** @brief 로그 매크로가 실제로 기록한 내용을 확인할 때 붙이는 메시지 접두사입니다. */
    constexpr const utf8* kCapturePrefix = "[TestLog] ";

    /**
     * @class LogCapture
     * @brief 전역 백엔드에 리스너를 붙여 접두사가 맞는 LogEntry만 모으는 테스트 백엔드
     * @note 접두사로 걸러 다른 스레드/서브시스템의 로그가 섞이지 않게 합니다. 여러 스레드가 함께 로그를 남기는 케이스도 쓰니 목록은 잠금 아래 둔다.
     */
    class LogCapture
    {
    public:
        /** @brief 전역 백엔드에 리스너를 등록합니다. */
        LogCapture()
        {
            _subscription = sw::Logger::registerGlobalListener( SW_DELEGATE_LAMBDA(
                sw::LogWrittenDelegate,
                [this]( const sw::LogEntry& entry )
            {
                if ( sw::StringUtil::startsWith( entry._message, kCapturePrefix ) )
                {
                    sw::scoped_lock<sw::mutex> lock{ _mutex };
                    _listEntry.push_back( entry );
                }
            } ) );
        }

        LogCapture( const LogCapture& )            = delete;
        LogCapture& operator=( const LogCapture& ) = delete;

        /** @brief 리스너가 실제로 등록되었는지 반환합니다. */
        bool isAttached() const
        {
            return _subscription.isActive();
        }

        /** @brief 수집된 로그 목록의 사본입니다(잠금 밖에서 읽는다). */
        [[maybe_unused]] sw::vector<sw::LogEntry> getEntries() const
        {
            sw::scoped_lock<sw::mutex> lock{ _mutex };
            return _listEntry;
        }

        /** @brief 수집된 로그 개수입니다. */
        uint32 getCount() const
        {
            sw::scoped_lock<sw::mutex> lock{ _mutex };
            return static_cast<uint32>( _listEntry.size() );
        }

        /** @brief 수집된 줄 가운데 id 가 @p pID 인 줄 수입니다(id 없는 줄은 세지 않는다). */
        uint32 countWithID( const utf8* pID ) const
        {
            sw::scoped_lock<sw::mutex> lock{ _mutex };
            uint32                    count = 0;
            for ( const sw::LogEntry& entry : _listEntry )
            {
                if ( entry._pID != nullptr && sw::StringUtil::equals( entry._pID, pID ) )
                    ++count;
            }
            return count;
        }

    private:
        mutable sw::mutex        _mutex;
        sw::vector<sw::LogEntry> _listEntry;
        sw::Subscription         _subscription; ///< 마지막 멤버라 먼저 풀린다(목록 · 잠금보다 먼저)
    };

    /** @brief 아무 데도 쓰지 않고 받은 줄 수만 세는 테스트용 출력 장치. */
    class CountingLogOutput final : public sw::ILogOutput
    {
    public:
        uint32             _writeCount{ 0 };
        [[nodiscard]] bool open() override { return true; }
        void               close() override {}
        void               write( const sw::LogRecord& ) override { ++_writeCount; }
    };

    /** @brief 받은 줄 수를 장치 밖에 세는 출력 장치 — 장치가 백엔드와 함께 사라진 뒤에도 셉니다. */
    class OutsideCountLogOutput final : public sw::ILogOutput
    {
    public:
        explicit OutsideCountLogOutput( sw::atomic<uint32>& writeCount )
            : _writeCount{ writeCount }
        {
        }
        [[nodiscard]] bool open() override { return true; }
        void               close() override {}
        void               write( const sw::LogRecord& ) override { _writeCount.fetch_add( 1 ); }

    private:
        sw::atomic<uint32>& _writeCount;
    };

    /**
     * @brief `TestLog.BlockHere` 를 담은 줄의 `write` 에서 장치 락을 쥔 채 문이 열리기를 기다리는 테스트용 출력 장치입니다(락을 쥔 채 멈춘 장치 — 크래시한 스레드 · 막힌 콘솔).
     * @details 받은 줄 가운데 `TestLog.LineOrder <번호>` 의 번호를 받은 순서대로 모은다. 문은 시한이 지나면 스스로 열린다 — 결함이 있어도 테스트가 멈추지 않고 진다.
     */
    class BlockingLogOutput final : public sw::ILogOutput
    {
    public:
        sw::atomic<bool>   _bHeld{ false };
        sw::atomic<bool>   _bOpen{ false };
        sw::atomic<uint32> _skippedCount{ 0 }; ///< `writeWithoutWaiting` 이 락을 잡지 못해 버린 줄 수

        [[nodiscard]] bool open() override { return true; }
        void               close() override {}
        void               write( const sw::LogRecord& record ) override
        {
            sw::scoped_lock<sw::mutex> lock{ _mutex };
            if ( record._formatted.view().find( "TestLog.BlockHere" ) != sw::string::npos )
            {
                _bHeld.store( true );
                (void)sw::test::TestRunner::waitUntil( [this]()
                { return _bOpen.load(); } );
            }
            const size_t    orderStart = record._formatted.view().find( "TestLog.LineOrder " );
            uint64          order{ 0 };
            sw::string_view rest;
            const bool      bOrderLine = orderStart != sw::string::npos;
            if ( bOrderLine && sw::StringUtil::parseDecimalPrefix( record._formatted.view().substr( orderStart + 18 ), order, rest ) )
                _listOrder.push_back( static_cast<uint32>( order ) ); // 번호를 못 읽은 줄은 빠지고 아래 개수 비교가 진다
        }
        void writeWithoutWaiting( const sw::LogRecord& record ) override
        {
            if ( _mutex.try_lock() == false )
            {
                _skippedCount.fetch_add( 1 );
                return;
            }
            (void)record;
            _mutex.unlock();
        }
        /** @brief 받은 번호들입니다(백엔드를 내린 뒤 읽는다). */
        sw::vector<uint32> takeOrder()
        {
            sw::scoped_lock<sw::mutex> lock{ _mutex };
            return std::move( _listOrder );
        }

    private:
        sw::mutex                     _mutex;
        sw::vector<uint32> _listOrder SW_GUARDED_BY( _mutex );
    };

    /** @brief 이 날짜 · 시각의 레코드 하나. 연도를 먼 미래로 두어 실제 로그 파일과 이름이 겹치지 않게 한다. */
    sw::LogRecord makeProbeRecord( int32 hour, sw::LogLevel level, const utf8* pText )
    {
        sw::LogRecord record{};
        record._formatted = pText;
        record._localTime = sw::DateTime{ sw::CalendarDate{ 2099, 1, 2 }, hour, 0, 0 };
        record._level     = level;
        return record;
    }

    /** @brief `FileLogOutput` 의 시간별 파일을 보는 도우미 — 장치는 케이스 폴더에 연다(`FileLogOutput::Folder`), 케이스 폴더는 테스트 틀이 치운다. */
    struct FileLogOutputTest
    {
        /** @brief 그 시각에 쓰는 파일의 경로(`LOG_<연>-<월>-<일>-<시>_<세션>.txt`)입니다. */
        static sw::AbsolutePath makeProbeLogPath( const sw::FileLogOutput& output, int32 hour )
        {
            sw::fixed_string<sw::constant::buffer::kMax256> fileName;
            formatstring( fileName, "LOG_2099-1-2-%#_%#.txt", hour, sw::Process::getSessionID() );
            return output.getLogFolderPath().join( fileName.view() );
        }
    };

    /** @brief 자식 하나의 시한(초) — 기동 몇 초에 교착 판정 몫을 더한다. */
    constexpr sw::Duration kLogChildTimeout = sw::Duration::fromSeconds( 120 );

    /**
     * @class BlockedFolderLogOutput
     * @brief 열 때 폴더를 만드는 장치입니다. 길을 파일이 막고 있으면 `FileUtil` 이 열다가 오류 로그를 남깁니다(`FileLogOutput` 이 로그 폴더를 못 만들 때와 같은 모양).
     */
    class BlockedFolderLogOutput final : public sw::ILogOutput
    {
    public:
        sw::AbsolutePath       _blockedFolder;
        sw::vector<sw::string> _listFormatted;
        uint8                  _bFolderReady : 1;
        explicit BlockedFolderLogOutput( sw::AbsolutePath blockedFolder )
            : _blockedFolder{ std::move( blockedFolder ) }
            , _bFolderReady{ SW_TRUE }
        {
        }

        [[nodiscard]] bool open() override
        {
            _bFolderReady = sw::FileUtil::ensureFolderExists( _blockedFolder ).has_value();
            return _bFolderReady;
        }
        void close() override {}
        void write( const sw::LogRecord& record ) override { _listFormatted.push_back( sw::string( record._formatted.view() ) ); }
    };

    /** @class SelfLoggingLogOutput @brief `open` 이나 첫 `write` 안에서 로그를 남기는 장치입니다 — 장치가 부르는 쪽으로 로그를 되돌리는 모양을 만듭니다. */
    class SelfLoggingLogOutput final : public sw::ILogOutput
    {
    public:
        uint32 _openCount{ 0 };
        uint32 _writeCount{ 0 };
        uint8  _bLogInOpen  : 1;
        uint8  _bLogInWrite : 1;
        SelfLoggingLogOutput( bool bLogInOpen, bool bLogInWrite )
            : _bLogInOpen{ bLogInOpen }
            , _bLogInWrite{ bLogInWrite }
        {
        }

        [[nodiscard]] bool open() override
        {
            ++_openCount;
            if ( _bLogInOpen )
                SW_LOG_WARNING_ID( "Test.LogProbe", "[Probe] a log written while the device is opening" );
            return true;
        }
        void close() override {}
        void write( const sw::LogRecord& ) override
        {
            ++_writeCount;
            if ( _bLogInWrite && _writeCount == 1 )
                SW_LOG_WARNING_ID( "Test.LogProbe", "[Probe] a log written from inside write" );
        }
    };

    /** @brief 교착 시나리오 하나를 자식으로 돌린다 — 교착이면 시한에 자식이 죽고 `ChildRunResult::runChildRole` 이 실패를 적는다. */
    sw::test::ChildRunResult runDeadlockScenario( const utf8* pScenario )
    {
        return sw::test::ChildRunResult::runChildRole( "LogTest.DeadlockChildRunsAScenario", pScenario, kLogChildTimeout );
    }
} // namespace

/**
 * @brief [LogTest] 로거 초기화
 */
SW_TEST_CASE( LogTest, LoggerInitialized )
{
    const sw::string_view folderPath = sw::Logger::getGlobalBackend()->getLogFolderPath();
    SW_EXPECT_FALSE( folderPath.empty() );
}

/**
 * @brief [LogTest] 로그 폴더 존재
 */
SW_TEST_CASE( LogTest, LogFolderExists )
{
    const sw::AbsolutePath folderPath = sw::FileUtil::toDiskPath( sw::Logger::getGlobalBackend()->getLogFolderPath() );
    if ( folderPath.empty() == false )
        SW_EXPECT_TRUE( sw::FileUtil::isFolder( folderPath ) );
}

/**
 * @brief [LogTest] 각 레벨의 로그가 백엔드까지 전달됨
 */
SW_TEST_CASE( LogTest, WriteLogDeliversEveryLevel )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    SW_EXPECT_LOG( "Test.LogLevelProbe" ); // Warning · Error 줄은 이 테스트가 전달을 보려는 대상이다

    // 기본 런타임 상세도는 Info 라 Trace 가 버려진다 — 이 테스트는 네 레벨 모두를 보는 것이
    // 목적이므로 잠깐 올렸다가 되돌린다(컴파일 상한과 런타임 상세도는 다른 축이다).
    const sw::LogLevel previousVerbosity = sw::Logger::getRuntimeVerbosity();
    sw::Logger::setRuntimeVerbosity( sw::LogLevel::Trace );
    const sw::ScopeExit restoreVerbosity{ [previousVerbosity]()
    { sw::Logger::setRuntimeVerbosity( previousVerbosity ); } };

    SW_LOG_INFO_ID( "TestLog.InfoLevelLog", "[TestLog] Info level log" );
    SW_LOG_WARNING_ID( "Test.LogLevelProbe", "[TestLog] Warning level log" );
    SW_LOG_ERROR_ID( "Test.LogLevelProbe", "[TestLog] Error level log" );
    SW_LOG_TRACE_ID( "TestLog.TraceLevelLog", "[TestLog] Trace level log" ); // Trace 는 Debug 만 컴파일한다 — 아래 기대 수가 그것을 따른다

    constexpr sw::LogLevel arrExpectedLevel[] = {
        sw::LogLevel::Info,
        sw::LogLevel::Warning,
        sw::LogLevel::Error,
        sw::LogLevel::Trace,
    };
    constexpr const utf8* arrExpectedMessage[] = {
        "[TestLog] Info level log",
        "[TestLog] Warning level log",
        "[TestLog] Error level log",
        "[TestLog] Trace level log",
    };
    constexpr uint32 expectedCount = SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_TRACE ) ? 4u : 3u;

    SW_REQUIRE_EQUAL( expectedCount, capture.getCount() );

    const sw::vector<sw::LogEntry> listEntry = capture.getEntries();
    for ( uint32 logIndex = 0; logIndex < expectedCount; ++logIndex )
    {
        const sw::LogEntry& entry = listEntry[logIndex];
        SW_EXPECT_EQUAL( static_cast<uint32>( arrExpectedLevel[logIndex] ), static_cast<uint32>( entry._level ) );
        SW_EXPECT_EQUAL( sw::string( arrExpectedMessage[logIndex] ), entry._message );
        SW_EXPECT_EQUAL( sw::string( SW_LOG_TAG ), entry._tag );
        SW_EXPECT_FALSE( entry._file.empty() );
        SW_EXPECT_TRUE( entry._line > 0 );
    }
}

/**
 * @brief [LogTest] 런타임 상세도가 그보다 덜 심각한 줄을 버리는지
 * @details 배포본에서 고객에게 상세도를 올려 재현을 받는 것이 이 값의 용도다. 컴파일 상한과는 다른
 *          축이다 — 상한은 "무엇을 남길 수 있나", 이 값은 "지금 무엇을 남길까" 를 정한다.
 */
SW_TEST_CASE( LogTest, RuntimeVerbosityDropsLessSevere )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );
    SW_EXPECT_LOG( "Test.LogVerbosityProbe" ); // 남는 Error 줄은 이 테스트가 보려는 대상이다

    const sw::LogLevel  previousVerbosity = sw::Logger::getRuntimeVerbosity();
    const sw::ScopeExit restoreVerbosity{ [previousVerbosity]()
    { sw::Logger::setRuntimeVerbosity( previousVerbosity ); } };

    // Error 만 남기게 하면 Warning 아래는 버려져야 한다.
    sw::Logger::setRuntimeVerbosity( sw::LogLevel::Error );
    SW_EXPECT_TRUE( sw::Logger::shouldLog( sw::LogLevel::Error ) );
    SW_EXPECT_TRUE( sw::Logger::shouldLog( sw::LogLevel::Warning ) == false );

    SW_LOG_ERROR_ID( "Test.LogVerbosityProbe", "[TestLog] kept" );
    SW_LOG_WARNING_ID( "TestLog.Dropped", "[TestLog] dropped" );
    SW_LOG_INFO_ID( "TestLog.Dropped", "[TestLog] dropped" );
    SW_EXPECT_EQUAL( 1u, capture.getCount() );

    // Warning 까지 올리면 배포본 기본(컴파일 상한 Warning)과 같은 상태가 된다.
    sw::Logger::setRuntimeVerbosity( sw::LogLevel::Warning );
    SW_EXPECT_TRUE( sw::Logger::shouldLog( sw::LogLevel::Warning ) );
    SW_EXPECT_TRUE( sw::Logger::shouldLog( sw::LogLevel::Info ) == false );
}

/**
 * @brief [LogTest] Error/Warning 은 모든 빌드에 컴파일되는지
 * @details SW_DEBUG 가 아닐 때 매크로가 통째로 사라지면 배포본에 로그가 하나도 없다.
 *          상한이 Warning 밑으로 내려가면 여기서 걸린다.
 */
SW_TEST_CASE( LogTest, ErrorAndWarningSurviveEveryBuild )
{
    static_assert( SW_LOG_COMPILED_VERBOSITY >= SW_LOG_VERBOSITY_WARNING, "Error/Warning 은 어떤 빌드에서도 컴파일되어야 한다" );
    SW_EXPECT_TRUE( SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_ERROR ) );
    SW_EXPECT_TRUE( SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_WARNING ) );
}

/**
 * @brief [LogTest] `getErrorCount` 는 Error 줄만 세고, 미룬 줄은 쓸 때 한 번만 센다
 */
SW_TEST_CASE( LogTest, ErrorCountSkipsWarningsAndCountsDeferredLinesOnce )
{
    SW_EXPECT_LOG( "Test.LogErrorCountProbe" );
    const uint64 before = sw::Logger::getErrorCount();
    SW_LOG_WARNING_ID( "Test.LogErrorCountProbe", "[TestLog] warning" );
    SW_EXPECT_EQUAL( before, sw::Logger::getErrorCount() );
    {
        const sw::ScopedDeferredLog deferred;
        SW_LOG_ERROR_ID( "Test.LogErrorCountProbe", "[TestLog] deferred error" );
        SW_EXPECT_EQUAL( before, sw::Logger::getErrorCount() ); // 아직 쓰지 않았다
    }
    SW_EXPECT_EQUAL( before + 1, sw::Logger::getErrorCount() );
    SW_LOG_ERROR_ID( "Test.LogErrorCountProbe", "[TestLog] error" );
    SW_EXPECT_EQUAL( before + 2, sw::Logger::getErrorCount() );
}

/**
 * @brief [LogTest] id 가 붙은 줄(`SW_LOG_*_ID`)은 문구와 상관없이 리스너의 `LogEntry::_pID` 로 찾아지고, id 없는 줄은 어떤 id 로도 잡히지 않는다
 */
SW_TEST_CASE( LogTest, LinesAreFoundByIDNotWording )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );
    SW_EXPECT_LOG( "Test.LogIDProbe" );
    SW_EXPECT_LOG( "Test.LogIDOther" );
    SW_LOG_WARNING_ID( "Test.LogIDProbe", "[TestLog] first wording %#", 1 );
    SW_LOG_ERROR_ID( "Test.LogIDProbe", "[TestLog] completely different wording" );
    SW_LOG_WARNING_ID( "Test.LogIDOther", "[TestLog] third" );
    SW_LOG_INFO_ID( "TestLog.TestLogIDProbeOnlyWord", "[TestLog] Test.LogIDProbe is only a word in a line without an id" ); // id 없는 줄 — 어떤 id 로도 잡히지 않는다
    SW_EXPECT_EQUAL( 2u, capture.countWithID( "Test.LogIDProbe" ) );
    SW_EXPECT_EQUAL( 1u, capture.countWithID( "Test.LogIDOther" ) );
    SW_EXPECT_EQUAL( 0u, capture.countWithID( "Test.LogIDMissing" ) );
}

/**
 * @brief [LogTest] 로그 레벨 개수
 */
SW_TEST_CASE( LogTest, LogLevelCount )
{
    constexpr uint32 expected = 4u;
    SW_EXPECT_EQUAL( expected, static_cast<uint32>( sw::LogLevel::Count ) );
}

/**
 * @brief [LogTest] 로그 매크로가 %# 인자를 치환해 기록함
 */
SW_TEST_CASE( LogTest, LogMacrosFormatArguments )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    SW_EXPECT_LOG( "Test.LogFormatProbe" ); // Warning · Error 줄은 이 테스트가 치환을 보려는 대상이다

    // 기본 런타임 상세도는 Info 라 Trace 가 버려진다 — 이 테스트는 네 레벨 모두를 보는 것이
    // 목적이므로 잠깐 올렸다가 되돌린다(컴파일 상한과 런타임 상세도는 다른 축이다).
    const sw::LogLevel previousVerbosity = sw::Logger::getRuntimeVerbosity();
    sw::Logger::setRuntimeVerbosity( sw::LogLevel::Trace );
    const sw::ScopeExit restoreVerbosity{ [previousVerbosity]()
    { sw::Logger::setRuntimeVerbosity( previousVerbosity ); } };

    SW_LOG_INFO_ID( "TestLog.SWLOGINFO", "[TestLog] SW_LOG_INFO %#", 123 );
    SW_LOG_WARNING_ID( "Test.LogFormatProbe", "[TestLog] SW_LOG_WARNING %#", "warning" );
    SW_LOG_ERROR_ID( "Test.LogFormatProbe", "[TestLog] SW_LOG_ERROR %#", 404 );
    SW_LOG_TRACE_ID( "TestLog.SWLOGTRACE", "[TestLog] SW_LOG_TRACE %#", 3.14f ); // Trace 는 Debug 만 컴파일한다

    SW_REQUIRE_EQUAL( SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_TRACE ) ? 4u : 3u, capture.getCount() );
    SW_EXPECT_EQUAL( sw::string( "[TestLog] SW_LOG_INFO 123" ), capture.getEntries()[0]._message );
    SW_EXPECT_EQUAL( sw::string( "[TestLog] SW_LOG_WARNING warning" ), capture.getEntries()[1]._message );
    SW_EXPECT_EQUAL( sw::string( "[TestLog] SW_LOG_ERROR 404" ), capture.getEntries()[2]._message );

    // 실수 자릿수는 기본 정밀도에 달려 있으므로 앞부분만 확인합니다.
    if ( capture.getCount() == 4u )
        SW_EXPECT_TRUE( sw::StringUtil::startsWith( capture.getEntries()[3]._message, "[TestLog] SW_LOG_TRACE 3.14" ) );
}

/**
 * @brief [LogTest] `SW_ENSURE` 는 조건의 참 · 거짓을 돌려주고, 거짓이면 단언 줄(`SW_ASSERT_LOG_ID`)을 남긴다 · 참이면 아무것도 남기지 않는다
 */
SW_TEST_CASE( LogTest, EnsureReturnsConditionAndReportsFailure )
{
    // 단언 줄은 "[TestLog] " 접두로 시작하지 않아 LogCapture 가 거른다 — 메시지에 든 탐침 글자로 직접 모은다.
    uint32                 failedLineCount = 0;
    const sw::Subscription subscription    = sw::Logger::registerGlobalListener( SW_DELEGATE_LAMBDA(
        sw::LogWrittenDelegate,
        [&failedLineCount]( const sw::LogEntry& entry )
    {
        if ( sw::StringUtil::contains( entry._message, "ensure probe" ) && sw::StringUtil::contains( entry._message, "ASSERT failed" ) )
            ++failedLineCount;
    } ) );
    SW_REQUIRE_TRUE( subscription.isActive() );
    [[maybe_unused]] sw::test::ScopedAssertCapture assertCapture;
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 거짓 조건의 Error 줄은 이 테스트가 보려는 대상이다

    int32 evaluated = 0;
    SW_EXPECT_TRUE( SW_ENSURE( ++evaluated == 1, "ensure probe holds %#", 1 ) );
    SW_EXPECT_EQUAL( 0u, failedLineCount );

    const bool bProbe = false;
    SW_EXPECT_FALSE( SW_ENSURE( bProbe, "ensure probe failed %#", 7 ) );
    SW_EXPECT_EQUAL( 1, evaluated ); // 식은 한 번만 평가한다
    SW_EXPECT_EQUAL( 1u, failedLineCount );
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}

/**
 * @brief [LogTest] 비-UTF8(ANSI/CP949) 문자열 전달 시에도 안전하게 처리됨
 */
SW_TEST_CASE( LogTest, NonUTF8FallbackSafety )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    // 유효하지 않은 UTF-8 바이트 시퀀스 (0xFF, 0xFE 등)
    const utf8 invalidUTF8Bytes[] = { '[', 'T', 'e', 's', 't', 'L', 'o', 'g', ']', ' ', 'B', 'a', 'd', ':', static_cast<utf8>( 0xFF ), static_cast<utf8>( 0xFE ), '\0' };
    SW_LOG_INFO_ID( "TestLog.InvalidUtf8Probe", "%#", invalidUTF8Bytes );

    SW_REQUIRE_EQUAL( 1u, capture.getCount() );
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( capture.getEntries()[0]._message, "[TestLog] Bad:" ) );
}

/**
 * @brief [LogTest] 잠금 안의 줄은 놓은 뒤 남긴 순서대로 나온다 — 안쪽 범위가 끝나도 바깥 잠금을 쥔 동안은 나오지 않는다
 */
SW_TEST_CASE( LogTest, DeferredLinesAppearAfterTheOutermostLockIsReleased )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    sw::mutex outerMutex;
    sw::mutex innerMutex;
    {
        const sw::ScopedDeferredLog deferredLog;
        sw::scoped_lock<sw::mutex>   outerLock{ outerMutex };
        SW_LOG_INFO_ID( "TestLog.DeferredOrder", "%#first", kCapturePrefix );
        {
            const sw::ScopedDeferredLog innerDeferredLog;
            sw::scoped_lock<sw::mutex>   innerLock{ innerMutex };
            SW_LOG_INFO_ID( "TestLog.DeferredOrder", "%#second", kCapturePrefix );
        }
        SW_EXPECT_EQUAL( 0u, capture.getCount() );
    }
    SW_REQUIRE_EQUAL( 2u, capture.getCount() );
    SW_EXPECT_TRUE( capture.getEntries()[0]._message == "[TestLog] first" );
    SW_EXPECT_TRUE( capture.getEntries()[1]._message == "[TestLog] second" );
    SW_EXPECT_EQUAL( 2u, capture.countWithID( "TestLog.DeferredOrder" ) );

    SW_LOG_INFO_ID( "TestLog.DeferredOrder", "%#after", kCapturePrefix );
    SW_EXPECT_EQUAL( 3u, capture.getCount() );
}

/**
 * @brief [LogTest] 미룬 줄의 시각 · 시계 · 스레드 · 문맥 · 순번은 남긴 순간의 것이다 — 나중에 닿아도 그 사이 다른 스레드가 남긴 줄보다 앞이다
 */
SW_TEST_CASE( LogTest, DeferredLineKeepsTheMomentItWasLogged )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );
    const sw::ScopeExit clearClock{ []()
    { sw::Logger::clearClockNumber(); } };

    sw::LogContext context;
    context._principalID = 0x42;
    sw::Logger::setClockNumber( sw::LogClock::Frame, 10 );
    const sw::UnixMilliseconds loggedFrom = sw::WallClock::nowUnixMilliseconds();
    sw::UnixMilliseconds       loggedTo   = loggedFrom;
    {
        const sw::ScopedDeferredLog deferredLog;
        {
            const sw::LogContext::Scope contextScope{ context };
            SW_LOG_INFO_ID( "TestLog.DeferredMoment", "%#deferred", kCapturePrefix );
        }
        loggedTo = sw::WallClock::nowUnixMilliseconds();
        SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [loggedTo]()
        { return sw::WallClock::nowUnixMilliseconds() > loggedTo; } ) ); // 쓰는 순간의 시각이 남긴 순간과 갈린다
        sw::Logger::setClockNumber( sw::LogClock::Frame, 11 );
        sw::thread other( sw::ThreadTestAccess::getKey(), "TestWorker", []()
        { SW_LOG_INFO_ID( "TestLog.DeferredMoment", "%#other", kCapturePrefix ); } );
        other.join();
        SW_REQUIRE_EQUAL( 1u, capture.getCount() ); // 다른 스레드의 줄은 미루지 않는다
    }
    SW_REQUIRE_EQUAL( 2u, capture.getCount() );
    const sw::vector<sw::LogEntry> listEntry = capture.getEntries();
    const sw::LogEntry&            other     = listEntry[0];
    const sw::LogEntry&            deferred  = listEntry[1];
    SW_REQUIRE_TRUE( deferred._message == "[TestLog] deferred" );

    SW_EXPECT_TRUE( loggedFrom <= deferred._metadata._time && deferred._metadata._time <= loggedTo );
    SW_EXPECT_TRUE( deferred._metadata._time < other._metadata._time );
    SW_EXPECT_TRUE( deferred._metadata._sequence < other._metadata._sequence );
    SW_EXPECT_TRUE( deferred._metadata._bHasClock && deferred._metadata._clock == sw::LogClock::Frame );
    SW_EXPECT_EQUAL( uint64( 10 ), deferred._metadata._clockNumber );
    SW_EXPECT_EQUAL( uint64( 11 ), other._metadata._clockNumber );
    SW_EXPECT_EQUAL( uint64( 0x42 ), deferred._metadata._context._principalID );
    SW_EXPECT_TRUE( sw::LogContextTestAccess::isEmpty( other._metadata._context ) );
    SW_EXPECT_TRUE( deferred._metadata._threadID != 0 && deferred._metadata._threadID != other._metadata._threadID );
}

/**
 * @brief [LogTest] 크래시 비우기도 미룬 줄을 남긴 순간의 값으로 쓴다 — 범위가 끝날 때 다시 쓰지 않는다
 */
SW_TEST_CASE( LogTest, CrashFlushWritesDeferredLinesWithTheirOwnMoment )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );
    const sw::ScopeExit clearClock{ []()
    { sw::Logger::clearClockNumber(); } };
    sw::Logger::setClockNumber( sw::LogClock::Tick, 10 );
    {
        const sw::ScopedDeferredLog deferredLog;
        SW_LOG_INFO_ID( "TestLog.DeferredMoment", "%#deferred", kCapturePrefix );
        const uint64 sequenceAfter = sw::LogEvent::Metadata::getNextSequence();
        sw::Logger::setClockNumber( sw::LogClock::Tick, 11 );
        sw::ScopedDeferredLog::flushForCrash();
        SW_REQUIRE_EQUAL( 1u, capture.getCount() );
        SW_EXPECT_EQUAL( uint64( 10 ), capture.getEntries()[0]._metadata._clockNumber );
        SW_EXPECT_TRUE( capture.getEntries()[0]._metadata._sequence < sequenceAfter );
    }
    SW_EXPECT_EQUAL( 1u, capture.getCount() );
}

/**
 * @brief [LogTest] 백엔드는 받은 사건의 값만 쓴다 — 리스너 · 비동기 큐를 지난 텍스트 줄이 쓰는 순간의 시계 · 시각을 다시 재지 않는다
 */
SW_TEST_CASE( LogTest, BackendWritesTheMomentOfTheEvent )
{
    sw::AsyncLogBackend                           logger( sw::test::TestRunner::makeScratchPath( "backend.log" ) );
    sw::unique_ptr<sw::test::FormattedLogCapture> output     = sw::make_unique<sw::test::FormattedLogCapture>();
    sw::test::FormattedLogCapture* const          pCapturing = output.get();
    SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) );
    sw::vector<sw::LogEntry> listEntry;
    const sw::Subscription   subscription = logger.registerLogWrittenListener( SW_DELEGATE_LAMBDA( sw::LogWrittenDelegate, [&listEntry]( const sw::LogEntry& entry )
    { listEntry.push_back( entry ); } ) );
    logger.initialize();

    const sw::ScopeExit clearClock{ []()
    { sw::Logger::clearClockNumber(); } };
    sw::Logger::setClockNumber( sw::LogClock::Tick, 10 );
    sw::LogEvent event{ sw::LogLevel::Info, "Test", "moment", sw::source_location::current() };
    event._metadata._time = sw::UnixMilliseconds{ ( event._metadata._time.toSeconds() - 3600 ) * 1000 + 42 }; // 한 시간 전, 42 ms
    sw::Logger::setClockNumber( sw::LogClock::Tick, 11 );
    logger.writeEvent( event );
    logger.shutdown();

    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_TRUE( listEntry[0]._metadata._time == event._metadata._time );
    SW_EXPECT_EQUAL( event._metadata._sequence, listEntry[0]._metadata._sequence );
    SW_REQUIRE_EQUAL( size_t( 1 ), pCapturing->_listFormatted.size() );
    const sw::string& line = pCapturing->_listFormatted[0];
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( line, ".042] [Test] [Info] [tick=10] - moment" ), line.c_str() );
    sw::DateTime calendar;
    SW_REQUIRE_TRUE( sw::WallClock::toLocalCalendar( event._metadata._time.toSeconds(), calendar ) );
    sw::fixed_string<sw::constant::buffer::kMax64> expectedTime;
    formatstring( expectedTime, "%04d-%02d-%02d %02d:%02d:%02d.042", calendar._date._year, calendar._date._month, calendar._date._day, calendar._hour, calendar._minute, calendar._second );
    SW_EXPECT_EQUAL( sw::string_view( expectedTime.c_str() ), sw::string_view( listEntry[0]._timeText ) );
}

/**
 * @brief [LogTest] 줄의 범주는 id 의 영역이다(`LogEntry::getCategory`) — 파일마다 등록하는 호출자 이름은 없다
 */
SW_TEST_CASE( LogTest, LogCategoryComesFromID )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    SW_EXPECT_LOG( "Test.LogCallerProbe" ); // Warning 줄은 이 테스트가 범주를 보려는 대상이다
    SW_LOG_INFO_ID( "TestLog.CustomCallerMessage", "[TestLog] Custom caller message" );
    SW_LOG_WARNING_ID( "Test.LogCallerProbe", "[TestLog] Warning from caller" );

    SW_REQUIRE_EQUAL( 2u, capture.getCount() );
    SW_EXPECT_TRUE( capture.getEntries()[0].getCategory() == "TestLog" );
    SW_EXPECT_EQUAL( sw::string( "[TestLog] Custom caller message" ), capture.getEntries()[0]._message );
    SW_EXPECT_TRUE( capture.getEntries()[1].getCategory() == "Test" );
    SW_EXPECT_EQUAL( sw::string( "[TestLog] Warning from caller" ), capture.getEntries()[1]._message );
}

/**
 * @brief [LogTest] 8개 스레드 동시 대량 로깅 스트레스 테스트 (데이터 레이스/크래시 검증)
 */
SW_TEST_CASE( LogTest, ConcurrentMultiThreadedLogging )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    constexpr uint32 kThreadCount       = 8;
    constexpr uint32 kLogsPerThread     = 100;
    constexpr uint32 kExpectedTotalLogs = kThreadCount * kLogsPerThread;

    sw::thread arrWorker[kThreadCount];
    for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        arrWorker[threadIndex] = sw::thread( sw::ThreadTestAccess::getKey(), "TestWorker", [threadIndex]
        {
            for ( uint32 logIndex = 0; logIndex < kLogsPerThread; ++logIndex )
            {
                SW_LOG_INFO_ID( "TestLog.ThreadLog", "[TestLog] Thread %# Log %#", threadIndex, logIndex );
            }
        } );
    }

    for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        if ( arrWorker[threadIndex].joinable() )
            arrWorker[threadIndex].join();
    }

    SW_EXPECT_EQUAL( kExpectedTotalLogs, capture.getCount() );
}

/**
 * @brief [LogTest] 큐 용량(4096) 초과 시 동기 폴백 안전성 검증
 */
SW_TEST_CASE( LogTest, QueueOverflowFallbackStress )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    constexpr uint32 kHeavyLogCount = 6000;
    for ( uint32 logIndex = 0; logIndex < kHeavyLogCount; ++logIndex )
    {
        SW_LOG_INFO_ID( "TestLog.HeavyBurstLog", "[TestLog] Heavy burst log %#", logIndex );
    }

    SW_EXPECT_EQUAL( kHeavyLogCount, capture.getCount() );
}

/**
 * @brief [LogTest] 로거 shutdown 시 큐 잔여 로그 플러시(Drain) 일관성 검증
 */
SW_TEST_CASE( LogTest, ShutdownQueueDrainConsistency )
{
    LogCapture capture;
    SW_REQUIRE_TRUE( capture.isAttached() );

    constexpr uint32 kPollCount = 500;
    for ( uint32 logIndex = 0; logIndex < kPollCount; ++logIndex )
    {
        SW_LOG_INFO_ID( "TestLog.DrainCheck", "[TestLog] Drain check %#", logIndex );
    }

    SW_EXPECT_EQUAL( kPollCount, capture.getCount() );
}

/**
 * @brief [LogTest] 로깅 진행 중 동시 리스너 등록/해제 동시성 검증
 */
SW_TEST_CASE( LogTest, ConcurrentListenerAttachDetach )
{
    sw::thread emitter( sw::ThreadTestAccess::getKey(), "TestWorker", []
    {
        for ( uint32 index = 0; index < 500; ++index )
        {
            SW_LOG_TRACE_ID( "TestLog.BackgroundEmitterMessage", "[TestLog] Background emitter message %#", index );
        }
    } );

    // 리스너 등록/해제 100회 반복
    for ( uint32 iteration = 0; iteration < 100; ++iteration )
    {
        sw::Subscription subscription = sw::Logger::registerGlobalListener( SW_DELEGATE_LAMBDA(
            sw::LogWrittenDelegate,
            []( const sw::LogEntry& ) {} ) );
        SW_EXPECT_TRUE( subscription.isActive() );
        subscription.reset();
    }

    if ( emitter.joinable() )
        emitter.join();
    SW_EXPECT_FALSE( emitter.joinable() );
}

/**
 * @brief [LogTest] 출력 장치 상한을 넘기면 거절하고 경고한다 (조용히 삼키지 않는다)
 * @details 디스패치는 잠금 안에서 포인터만 고정 배열로 떠 와 락 밖에서 쓴다 — 느린 파일 I/O 가
 *          콘솔을 막지 않게 하는 분리다. 그 배열은 상한에서 잘리므로 `addOutput` 이 상한을 넘는 장치를
 *          받아서 `open` 까지 해 놓으면 한 줄도 주지 못한다. 붙인 자리에서는 보이지 않는 실패라
 *          상한에서 거절한다 — 그래서 "달린 장치는 반드시 받는다" 가 참이 된다.
 */
SW_TEST_CASE( LogTest, OutputsBeyondTheCapAreRejectedNotSilentlyIgnored )
{
    sw::AsyncLogBackend logger( sw::test::TestRunner::makeScratchPath( "backend.log" ) ); // 기본 파일 장치도 케이스 폴더에 쓴다
    logger.initialize();

    // 기본으로 콘솔·파일이 달려 있다. 남은 자리를 테스트용 장치로 채우고, 한 개 더 시도한다.
    sw::vector<CountingLogOutput*> listAttached;
    {
        SW_EXPECT_LOG( "Log.OutputRejected" ); // 상한을 넘은 장치마다 나는 거절 Warning 이 이 테스트가 보려는 것이다
        for ( uint32 attempt = 0; attempt < 16; ++attempt )
        {
            sw::unique_ptr<CountingLogOutput> output = sw::make_unique<CountingLogOutput>();
            CountingLogOutput*                pRaw   = output.get();
            // 거절되면 `output` 은 그 자리에서 파괴된다 — 그래서 받아들여진 것만 들고 있는다.
            // 반환값이 없던 시절에는 이것을 알 방법이 없어, 죽은 포인터를 들고 있게 된다.
            if ( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) )
                listAttached.push_back( pRaw );
        }
    }

    logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", "한 줄", sw::source_location::current() } ); // 지역 백엔드의 콘솔 장치로도 나가므로 오류 줄로 남기지 않는다(레벨은 이 확인과 무관하다)
    logger.shutdown();

    // 거절되지 않고 달린 장치는 전부 그 줄을 받아야 한다.
    uint32 attachedCount = 0;
    uint32 silentCount   = 0;
    for ( CountingLogOutput* pOutput : listAttached )
    {
        if ( pOutput->_writeCount > 0 )
            ++attachedCount;
        else
            ++silentCount;
    }

    SW_EXPECT_TRUE_MSG( attachedCount > 0, "no attached output received the line" );
    SW_EXPECT_TRUE_MSG( silentCount == 0, "an output was accepted but never received a line - one beyond the cap should have been rejected" );
}

/**
 * @brief [LogTest] 초기화한 백엔드를 `shutdown` 없이 파괴해도 쓰기 스레드가 서고 큐에 넣은 줄이 장치에 닿는다
 * @details 쓰기 스레드는 실행 깃발만 보므로, 스레드 소멸자의 합류보다 먼저 세우지 않으면 파괴가 끝나지 않는다.
 */
SW_TEST_CASE( LogTest, DestroyingAnInitializedBackendStopsTheWriter )
{
    sw::atomic<uint32> writeCount{ 0 };
    {
        sw::AsyncLogBackend logger( sw::test::TestRunner::makeScratchPath( "backend.log" ) ); // 기본 파일 장치도 케이스 폴더에 쓴다
        logger.initialize();
        SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, sw::make_unique<OutsideCountLogOutput>( writeCount ) ) );
        logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", "shutdown 없이 남긴 줄", sw::source_location::current() } );
    }
    SW_EXPECT_EQUAL( 1u, writeCount.load() );
}

/**
 * @brief [LogTest] 잘못된 UTF-8 바이트가 섞인 줄은 그 바이트만 백슬래시 + `xNN` 이 되고, 나머지(한글 포함)는 그대로 파일 · 콘솔에 간다
 * @details 한 바이트만 틀려도 줄 전체를 로캘 변환하면, 아무도 `setlocale` 을 부르지 않아 C 로캘이라 Windows 에서는 멀쩡한 한글까지
 *          바이트마다 다른 글자로 깨지고 glibc 에서는 변환이 실패해 줄이 통째로 빈다.
 */
SW_TEST_CASE( LogTest, InvalidUTF8ByteIsEscapedNotTheWholeLine )
{
    sw::AsyncLogBackend logger( sw::test::TestRunner::makeScratchPath( "backend.log" ) ); // 기본 파일 장치도 케이스 폴더에 쓴다
    logger.initialize();
    sw::unique_ptr<sw::test::FormattedLogCapture> output   = sw::make_unique<sw::test::FormattedLogCapture>();
    sw::test::FormattedLogCapture*                pCapture = output.get();
    SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) );

    logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", "\xED\x95\x9C\xEA\xB8\x80 \xFF end", sw::source_location::current() } ); // "한글 <FF> end" - 지역 백엔드의 콘솔 장치로도 나가므로 오류 줄로 남기지 않는다
    logger.shutdown();

    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( pCapture->_listFormatted.size() ) );
    const sw::string& line = pCapture->_listFormatted[0];
    SW_EXPECT_TRUE_MSG( line.find( "\xED\x95\x9C\xEA\xB8\x80 \\xFF end" ) != sw::string::npos, line.c_str() );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( line.c_str() ) );
}

// ------------------------------------------------------------------------------
// 출력 장치 — 실제 파일
// ------------------------------------------------------------------------------

/**
 * @brief [LogTest] FileLogOutput 은 레코드를 그 시각 · 세션의 파일에 쓰고, 시각이 바뀌면 새 파일을 열며, Error 는 닫기 전에 비워 읽힌다
 * @details 열기 전의 쓰기는 버린다(파일을 만들지 않는다).
 */
SW_TEST_CASE_F( FileLogOutputTest, WritesTheFileOfItsHourAndSession )
{
    sw::FileLogOutput output{ sw::FileLogOutput::Folder{ sw::test::TestRunner::makeScratchPath( "Logs" ) } };
    output.write( makeProbeRecord( 3, sw::LogLevel::Info, "dropped before open\n" ) );
    SW_REQUIRE_TRUE( output.open() );

    const sw::AbsolutePath firstPath  = makeProbeLogPath( output, 3 );
    const sw::AbsolutePath secondPath = makeProbeLogPath( output, 4 );
    SW_EXPECT_FALSE_MSG( sw::FileUtil::exists( firstPath ), "a line written before open created the file" );

    output.write( makeProbeRecord( 3, sw::LogLevel::Info, "probe line in hour 3\n" ) );
    output.write( makeProbeRecord( 4, sw::LogLevel::Error, "probe error in hour 4\n" ) );

    // Error 는 줄마다 비운다 — 쓰는 중인 파일을 닫기 전에 다른 쪽이 열어 읽을 수 있어야 한다(크래시 직전의 Error 가 버퍼에 남지 않게,
    // 실행 중인 로그를 편집기 · tail 이 열 수 있게).
    sw::string secondText;
    SW_EXPECT_TRUE_MSG( sw::FileUtil::readTextFile( secondPath, secondText ).has_value(), "could not open the log file being written (opened exclusively?)" );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( secondText, "probe error in hour 4" ), secondText );

    output.close();
    sw::string firstText;
    SW_EXPECT_TRUE( sw::FileUtil::readTextFile( firstPath, firstText ).has_value() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( firstText, "probe line in hour 3" ), firstText );
    SW_EXPECT_FALSE_MSG( sw::StringUtil::contains( firstText, "probe error in hour 4" ), "a line of another hour leaked into the file" );
}

/**
 * @brief [LogTest] 로그 파일을 열지 못하면 줄마다 다시 열지 않는다(디스크 가득 · 권한 거절에 줄마다 시스템 호출 · stderr 가 쏟아졌다). 시각이 바뀌어 새 이름이 되면 바로 열어 본다
 * @details 판정은 사건이다: 막던 폴더를 치운 뒤 같은 시각의 줄은 재시도 간격(5 초) 안이라 파일을 만들지 않고, 다음 시각의 줄은 만든다.
 */
SW_TEST_CASE_F( FileLogOutputTest, FailedOpenIsNotRetriedOnEveryLine )
{
    SW_EXPECT_LOG( "FileLogOutput.OpenFailed" ); // 실패는 한 번 알린다
    sw::FileLogOutput output{ sw::FileLogOutput::Folder{ sw::test::TestRunner::makeScratchPath( "Logs" ) } };
    SW_REQUIRE_TRUE( output.open() );
    const sw::AbsolutePath blockedPath = makeProbeLogPath( output, 5 );
    const sw::AbsolutePath nextPath    = makeProbeLogPath( output, 6 );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( blockedPath ).has_value() ); // 파일 이름 자리를 폴더가 막는다 — 열기가 진다

    output.write( makeProbeRecord( 5, sw::LogLevel::Info, "lost while blocked\n" ) );
    SW_REQUIRE_TRUE( sw::FileUtil::removeFolder( blockedPath ).has_value() );
    output.write( makeProbeRecord( 5, sw::LogLevel::Error, "still within the retry interval\n" ) );
    SW_EXPECT_FALSE_MSG( sw::FileUtil::exists( blockedPath ), "the device reopened the log file on the next line instead of backing off" );

    output.write( makeProbeRecord( 6, sw::LogLevel::Error, "new hour opens at once\n" ) );
    output.close();
    SW_EXPECT_TRUE( sw::FileUtil::exists( nextPath ) );
}

// ------------------------------------------------------------------------------
// 자식 역할 — 교착(같은 프로세스에서 돌면 실행 전체가 멈춘다) · 표준 출력 · 표준 에러 · 전역 백엔드 떼기(프로세스 전역)를 자식 프로세스에서 본다.
// 자식 App 기동이 Debug 에서 몇 초라 부모 케이스의 시한을 넉넉히 둔다.
// ------------------------------------------------------------------------------

/**
 * @brief [LogTest] 자식 역할: 교착 시나리오 하나(인자가 이름)를 돌린다.
 * @details 로거의 락을 쥔 채 로그를 부르면 그 로그가 같은 락으로 되돌아와 같은 스레드가 영구 정지한다 — 그래서 부모가 시한을 걸고 띄운다.
 *          시나리오마다 백엔드를 전역 백엔드로 만들어 `SW_LOG_*` 가 그 백엔드 자신으로 들어오게 한다(전역 백엔드가 따로 있으면 되돌아오는 길이 없다).
 *          그동안 실행기의 로그 감시는 바꾼 백엔드를 보지 않는다 — 시나리오가 일부러 내는 경고는 지역 백엔드에서 센다.
 */
SW_TEST_CHILD_ROLE( LogTest, DeadlockChildRunsAScenario )
{
    const sw::string                       scenario = sw::test::TestRunner::getChildRoleArgument();
    sw::AsyncLogBackend                    logger( sw::test::TestRunner::makeScratchPath( "backend.log" ) );
    const sw::test::ScopedGlobalLogBackend globalBackendSwap{ logger }; // `SW_LOG_*` 가 이 백엔드로 들어가 백엔드가 자기 로그를 받는 길을 만든다

    if ( scenario == "initialize" )
    {
        // 길을 파일이 막은 폴더를 여는 장치 — 열다가 `FileUtil` 이 오류 로그를 남긴다. 장치를 락 안에서 열면 그 로그가 `initialize` 를 멈춘다.
        const sw::AbsolutePath blocker = sw::test::TestRunner::makeScratchPath( "blocker" );
        SW_REQUIRE_TRUE( sw::FileUtil::writeFile( blocker, "a file, not a folder" ).has_value() );

        sw::unique_ptr<BlockedFolderLogOutput> output   = sw::make_unique<BlockedFolderLogOutput>( blocker.join( "Logs" ) );
        BlockedFolderLogOutput*                pBlocked = output.get();
        SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) ); // 아직 초기화 전이라 여기서는 열지 않는다

        logger.initialize();

        SW_EXPECT_FALSE( pBlocked->_bFolderReady );
        uint32 createFailedCount = 0;
        uint32 openFailedCount   = 0;
        for ( const sw::string& line : pBlocked->_listFormatted )
        {
            createFailedCount += sw::StringUtil::contains( line, "File.CreateDirectoryFailed" ) ? 1u : 0u;
            openFailedCount += sw::StringUtil::contains( line, "could not be opened" ) ? 1u : 0u;
        }
        SW_EXPECT_EQUAL( 1u, createFailedCount ); // 열다가 남긴 오류가 장치까지 왔다
        SW_EXPECT_EQUAL( 1u, openFailedCount );   // 열지 못한 장치가 있다고 백엔드가 알렸다
        logger.shutdown();
    }
    else if ( scenario == "addOutput" )
    {
        logger.initialize();
        uint32           limitWarningCount = 0;
        sw::Subscription subscription      = logger.registerLogWrittenListener( SW_DELEGATE_LAMBDA( sw::LogWrittenDelegate, [&limitWarningCount]( const sw::LogEntry& entry )
        {
            if ( entry._pID != nullptr && sw::StringUtil::equals( entry._pID, "Log.OutputRejected" ) )
                ++limitWarningCount;
        } ) );

        // 이미 초기화된 뒤라 `addOutput` 이 장치를 바로 연다 — 열다가 남긴 로그도 락 밖이어야 한다.
        sw::unique_ptr<SelfLoggingLogOutput> logging  = sw::make_unique<SelfLoggingLogOutput>( true, false );
        SelfLoggingLogOutput*                pLogging = logging.get();
        SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( logging ) ) );
        SW_EXPECT_EQUAL( 1u, pLogging->_openCount );

        // 상한을 넘기면 거절 경고가 리스너가 있는 채로 남는다 — 락 안에서 남기면 방송이 같은 락을 잡는다.
        bool bRejected = false;
        for ( uint32 attempt = 0; attempt < 16 && bRejected == false; ++attempt )
        {
            bRejected = sw::AsyncLogBackendTestAccess::addOutput( logger, sw::make_unique<CountingLogOutput>() ) == false;
        }
        SW_EXPECT_TRUE( bRejected );
        SW_EXPECT_EQUAL( 1u, limitWarningCount );

        subscription.reset();
        logger.shutdown();
    }
    else if ( scenario == "writeLogsBack" )
    {
        // 장치가 `write` 안에서 로그를 남기면(자기 락을 쥔 채라고 보면) 그 로그는 장치로 되돌아오지 않고 stderr 로 간다 — 버려지지도, 멈추지도 않는다.
        logger.initialize();
        sw::unique_ptr<SelfLoggingLogOutput> logging  = sw::make_unique<SelfLoggingLogOutput>( false, true );
        SelfLoggingLogOutput*                pLogging = logging.get();
        SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( logging ) ) );

        logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", "한 줄", sw::source_location::current() } );
        logger.shutdown();

        SW_EXPECT_EQUAL( 1u, pLogging->_writeCount );
    }
    else
    {
        sw::fixed_string<sw::constant::buffer::kMax256> message;
        formatstring( message, "unknown deadlock scenario %#", scenario );
        SW_EXPECT_TRUE_MSG( false, message.view() );
    }
}

/**
 * @brief [LogTest] 로그 폴더를 만들 수 없어 장치가 열다가 오류를 남겨도 `initialize` 는 멈추지 않고 오류를 알리고 끝난다
 * @details 전에는 `initialize` 가 `_mutex` 를 쥔 채 장치를 열었고, 그 로그가 같은 `_mutex` 를 다시 잡아 기동이 영구 정지했다.
 */
SW_TEST_CASE( LogTest, InitializeDoesNotDeadlockWhenAnOutputLogsWhileOpening, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = runDeadlockScenario( "initialize" );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() );
}

/**
 * @brief [LogTest] `addOutput` 이 장치를 열다가 남긴 로그와 상한 거절 경고는 리스너가 있어도 교착 없이 방송된다
 */
SW_TEST_CASE( LogTest, AddOutputDoesNotDeadlockWhenItLogs, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = runDeadlockScenario( "addOutput" );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() );
}

/**
 * @brief [LogTest] 장치가 `write` 안에서 남긴 로그는 되돌아와 멈추지 않고 stderr 로 나간다(버려지지 않는다)
 */
SW_TEST_CASE( LogTest, LogFromInsideAnOutputWriteGoesToStderr, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = runDeadlockScenario( "writeLogsBack" );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "a log written from inside write" ), child.getOutputTail() );
}

/**
 * @brief [LogTest] 자식 역할: ConsoleLogOutput 으로 표식 한 줄을 쓴다.
 */
SW_TEST_CHILD_ROLE( LogTest, ConsoleChildWritesAMarker )
{
    sw::ConsoleLogOutput output;
    SW_REQUIRE_TRUE( output.open() );
    output.write( makeProbeRecord( 1, sw::LogLevel::Warning, "SW_CONSOLE_LOG_PROBE warning line\n" ) );
    output.close();
}

/**
 * @brief [LogTest] ConsoleLogOutput 이 쓴 줄은 표준 출력으로 나간다 — 자식 프로세스의 출력을 받아 본다
 */
SW_TEST_CASE( LogTest, ConsoleLogOutputReachesStandardOutput, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "LogTest.ConsoleChildWritesAMarker", {}, kLogChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() ); // 기다리지 못했으면 값이 없어 진다
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "SW_CONSOLE_LOG_PROBE warning line" ), child.getOutputTail() );
}

/** @brief [LogTest] 자식 역할: 문제 줄만 쓰는 ConsoleLogOutput 에 자리가 있는 오류 · 자리가 없는 경고 · 정보 줄을 하나씩 쓴다. */
SW_TEST_CHILD_ROLE( LogTest, ConsoleChildWritesProblemLines )
{
    sw::ConsoleLogOutput output;
    SW_REQUIRE_TRUE( output.open() );
    sw::ConsoleLogOutput::setProblemLinesOnly( true );
    output.write( makeProbeRecord( 1, sw::LogLevel::Error, "[2027-01-01 00:00:00.000] [Parser] [Error] - [id:Probe.At] Source/A.h:3: error: first\n second\n -> Tool.cpp:7\n" ) );
    output.write( makeProbeRecord( 2, sw::LogLevel::Warning, "[2027-01-01 00:00:00.000] [Parser] [Warning] - [id:Probe.NoPlace] no place\n -> Tool.cpp:8\n" ) );
    output.write( makeProbeRecord( 3, sw::LogLevel::Info, "[2027-01-01 00:00:00.000] [Parser] [Info] - [id:Probe.Info] SW_PROBLEM_LINES_INFO\n -> Tool.cpp:9\n" ) );
    sw::ConsoleLogOutput::setProblemLinesOnly( false );
    output.close();
}

/**
 * @brief [LogTest] 문제 줄만 쓰는 콘솔은 Warning · Error 의 본문만 줄 처음부터 쓴다 — 머리 · 출처 줄이 없고, 본문에 심각도가 없으면 붙는다
 */
SW_TEST_CASE( LogTest, ConsoleProblemLinesKeepOnlyTheMessage, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "LogTest.ConsoleChildWritesProblemLines", {}, kLogChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "\nSource/A.h:3: error: first\n second\nwarning: no place\n" ), child.getOutputTail() );
    SW_EXPECT_FALSE_MSG( sw::StringUtil::contains( child._output, "SW_PROBLEM_LINES_INFO" ), child.getOutputTail() );
}

/**
 * @brief [LogTest] 자식 역할: 전역 백엔드를 뗀 채 로그 줄을 남기거나(`nobackend`), `SW_LOG_ASSERT` 를 실패시킨다(`assert`, 가로채서 멈추지 않는다).
 * @details 백엔드를 떼는 동안은 실행기의 로그 감시도 줄을 보지 못한다 — 판정은 부모가 자식의 출력으로 한다. 끝나면 백엔드를 되돌린다(자식의 나머지 종료 길).
 */
SW_TEST_CHILD_ROLE( LogTest, StderrChildWritesMarkers )
{
    const sw::string role = sw::test::TestRunner::getChildRoleArgument();
    if ( role == "nobackend" )
    {
        const sw::Logger::GlobalBackendSuspension suspension = sw::LoggerTestAccess::suspendGlobalBackend();
        SW_EXPECT_NULL( sw::Logger::getGlobalBackend() );
        SW_LOG_ERROR_ID( "Test.LogNoBackendProbe", "SW_NOBACKEND_PROBE error line" );
    }
    else if ( role == "assert" )
    {
        [[maybe_unused]] sw::test::ScopedAssertCapture capture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 실패한 SW_LOG_ASSERT 는 stderr 에 쓰고 Error 로그도 남긴다
        const bool bLogAssertProbeHolds = false;
        SW_LOG_ASSERT( bLogAssertProbeHolds, "SW_ASSERT_PROBE message" );
    }
    else
    {
        sw::fixed_string<sw::constant::buffer::kMax256> message;
        formatstring( message, "unknown stderr role %#", role );
        SW_EXPECT_TRUE_MSG( false, message.view() );
    }
}

/**
 * @brief [LogTest] 백엔드가 없을 때 `SW_LOG_*` 줄은 버려지지 않고 stderr 로 나간다
 */
SW_TEST_CASE( LogTest, LineWithoutABackendReachesStandardError, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "LogTest.StderrChildWritesMarkers", "nobackend", kLogChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() ); // 기다리지 못했으면 값이 없어 진다
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "SW_NOBACKEND_PROBE error line" ), child.getOutputTail() );
}

/**
 * @brief [LogTest] 자식 역할: 전역 백엔드를 뗀 채 한 줄을 남기고(백엔드 앞에 쌓인다), 새 백엔드를 세워 그 줄이 로그 파일에 남는지 본다.
 * @details 쌓인 줄은 백엔드가 전역 칸에 걸릴 때 넘어간다. 파일 장치를 열기 전에 넘기면 장치가 줄을 버린다. 전역 칸을 비우는 일이라 자식에서 한다.
 */
SW_TEST_CHILD_ROLE( LogTest, BacklogChildReachesTheLogFile )
{
    const sw::AbsolutePath logPath = sw::test::TestRunner::makeScratchPath( "backlog.log" );
    {
        const sw::Logger::GlobalBackendSuspension suspension = sw::LoggerTestAccess::suspendGlobalBackend();
        SW_LOG_INFO_ID( "TestLog.BacklogProbe", "SW_BACKLOG_PROBE line before the backend" );
        sw::AsyncLogBackend logger( logPath );
        logger.initialize();
        logger.shutdown();
    } // 백엔드가 먼저 사라지며 전역 칸 등록을 걷고, 그 뒤 떼어 둔 백엔드가 돌아온다
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( logPath, text ).has_value() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( text, "SW_BACKLOG_PROBE line before the backend" ), text );
}

/**
 * @brief [LogTest] 백엔드가 서기 전에 남긴 줄이 로그 파일에 남는다(쌓인 줄은 장치를 연 뒤에 넘어간다)
 */
SW_TEST_CASE( LogTest, LineBeforeTheBackendReachesTheLogFile, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "LogTest.BacklogChildReachesTheLogFile", {}, kLogChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() );
}

/**
 * @brief [LogTest] 자식 역할: 구조화 칸이 빈 레코드(JSON 장치를 달기 전에 큐에 든 줄)를 JSON 장치로 쓴다.
 */
SW_TEST_CHILD_ROLE( LogTest, JSONChildWritesARecordWithoutStructuredText )
{
    sw::JSONLinesLogOutput output;
    SW_REQUIRE_TRUE( output.open() );
    output.write( makeProbeRecord( 1, sw::LogLevel::Warning, "SW_JSON_FALLBACK_PROBE line\n" ) );
    output.close();
}

/**
 * @brief [LogTest] JSON 장치는 구조화 칸 없이 온 줄도 버리지 않고 완성된 줄을 `msg` 로 싣는다 — 콘솔이 꺼진 뒤라 버리면 표준 출력 어디에도 남지 않는다
 */
SW_TEST_CASE( LogTest, JSONLinesOutputKeepsALineQueuedBeforeItWasAttached, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "LogTest.JSONChildWritesARecordWithoutStructuredText", {}, kLogChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "{\"level\":\"warning\",\"msg\":\"SW_JSON_FALLBACK_PROBE line\"}" ), child.getOutputTail() );
}

#if defined( SW_DO_CHECKS )
/**
 * @brief [LogTest] 실패한 `SW_LOG_ASSERT` 는 식 · 메시지 · 자리를 stderr 에 먼저 남긴다(멈추는 단언은 검사 구성(SW_DO_CHECKS)에만 있다)
 */
SW_TEST_CASE( LogTest, FailedLogAssertWritesStandardErrorBeforeStopping, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "LogTest.StderrChildWritesMarkers", "assert", kLogChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() ); // 기다리지 못했으면 값이 없어 진다
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "[SW_LOG_ASSERT] bLogAssertProbeHolds" ), child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "SW_ASSERT_PROBE message" ), child.getOutputTail() );
}
#endif

/**
 * @brief [LogTest] 자식 역할: 백엔드가 없을 때 리스너를 붙이면 순서 위반으로 보고하고 빈 구독을 돌려준다(조용히 무시하지 않는다).
 * @details 전역 백엔드를 떼는 일이라 자식에서 한다 — 같은 프로세스면 그동안 다른 스레드의 로그가 실행기의 감시를 비켜 간다.
 */
SW_TEST_CHILD_ROLE( LogTest, ListenerWithoutABackendChild )
{
    sw::test::ScopedAssertCapture capture;
    sw::Subscription              subscription;
    {
        const sw::Logger::GlobalBackendSuspension suspension = sw::LoggerTestAccess::suspendGlobalBackend(); // 백엔드 자체를 비운다 — 단언의 Error 로그는 stderr 로 간다(실행기가 보지 못한다)
        subscription                                         = sw::Logger::registerGlobalListener( SW_DELEGATE_LAMBDA( sw::LogWrittenDelegate, []( const sw::LogEntry& ) {} ) );
    }
    SW_EXPECT_FALSE( subscription.isActive() );
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
}

/**
 * @brief [LogTest] 백엔드가 없을 때 리스너를 붙이면 순서 위반으로 보고된다 — 자식이 판정하고 stderr 에 단언 줄이 남는다
 */
SW_TEST_CASE( LogTest, RegisteringAListenerWithoutABackendIsReported, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "LogTest.ListenerWithoutABackendChild", {}, kLogChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode == 0, child.getOutputTail() ); // 기다리지 못했으면 값이 없어 진다
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "needs a global log backend" ), child.getOutputTail() );
}

/**
 * @brief [LogTest] 크래시 flush 는 장치 락에서 기다리지 않는다 — 락을 쥔 채 멈춘 장치의 줄은 버리고 돌아온다
 * @details 예전에는 큐에 남은 줄을 `write` 로 넘겨, 장치 락을 쥔 채 죽은 스레드가 있으면 크래시 보고가 멈춤이 됐다.
 */
SW_TEST_CASE( LogTest, CrashFlushDoesNotWaitOnAHeldOutputLock )
{
    sw::AsyncLogBackend               logger( sw::test::TestRunner::makeScratchPath( "crash.log" ) );
    sw::unique_ptr<BlockingLogOutput> output    = sw::make_unique<BlockingLogOutput>();
    BlockingLogOutput* const          pBlocking = output.get();
    SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) );
    logger.initialize();

    logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", "TestLog.BlockHere", sw::source_location::current() } );
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [pBlocking]()
    { return pBlocking->_bHeld.load(); } ) ); // 작업 스레드가 장치 락을 쥔 채 멈췄다
    logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", "left in the queue", sw::source_location::current() } );

    logger.flushForCrash();
    const bool bReturnedWhileHeld = pBlocking->_bOpen.load() == false; // 문이 시한으로 열리기 전에 돌아왔다
    pBlocking->_bOpen.store( true );
    logger.shutdown();
    SW_EXPECT_TRUE( bReturnedWhileHeld );
    SW_EXPECT_TRUE( pBlocking->_skippedCount.load() >= 1u ); // 남은 줄(다른 스레드의 줄이 섞일 수 있다)을 기다리지 않고 버렸다
}

/**
 * @brief [LogTest] 큐가 차도 줄은 남긴 순서대로 장치에 닿는다 — 찬 큐의 줄이 큐에 먼저 들어간 줄을 앞지르지 않는다
 * @details 예전에는 큐가 차면 그 줄을 부른 스레드에서 바로 써, 큐에 남은 앞 줄들보다 먼저 나갔다(크래시 직전 줄의 원인 · 결과가 뒤집힌다).
 *          작업 스레드를 장치 안에 붙잡아 큐를 채운 뒤 문을 연다. 옳은 구현은 시간과 무관하게 이기고, 결함은 문이 열린 직후의 락 경쟁에서 드러난다.
 */
SW_TEST_CASE( LogTest, FullQueueKeepsLineOrder )
{
    sw::ConsoleLogOutput::setMuted( true ); // 5000 줄을 테스트 출력에 쏟지 않는다
    sw::AsyncLogBackend               logger( sw::test::TestRunner::makeScratchPath( "order.log" ) );
    sw::unique_ptr<BlockingLogOutput> output    = sw::make_unique<BlockingLogOutput>();
    BlockingLogOutput* const          pBlocking = output.get();
    SW_REQUIRE_TRUE( sw::AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) );
    logger.initialize();

    logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", "TestLog.BlockHere", sw::source_location::current() } );
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [pBlocking]()
    { return pBlocking->_bHeld.load(); } ) );

    constexpr uint32   kQueueCapacity = 4096; // `AsyncLogBackend` 의 큐 칸 수
    constexpr uint32   kLineCount     = 5000; // 큐보다 많다
    sw::atomic<uint32> startedCount{ 0 };
    sw::thread         writer( sw::ThreadTestAccess::getKey(), "TestWorker", [&logger, &startedCount]()
    {
        utf8 arrLine[64]{};
        for ( uint32 index = 0; index < kLineCount; ++index )
        {
            sw::formatstring( arrLine, static_cast<uint32>( sizeof( arrLine ) ), "TestLog.LineOrder %#", index );
            startedCount.fetch_add( 1 );
            logger.writeEvent( sw::LogEvent{ sw::LogLevel::Info, "Test", arrLine, sw::source_location::current() } );
        }
    } );
    // 큐가 찬 뒤의 줄을 쓰기 시작할 때까지 문을 닫아 둔다. 작업 스레드가 장치 안에 붙잡혀 꺼내지 않으니 그 줄은 찬 큐를 만난다.
    SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&startedCount]()
    { return startedCount.load() > kQueueCapacity; } ) );
    pBlocking->_bOpen.store( true );
    writer.join();
    logger.shutdown();
    sw::ConsoleLogOutput::setMuted( false );

    const sw::vector<uint32> listOrder = pBlocking->takeOrder();
    SW_REQUIRE_EQUAL( size_t( kLineCount ), listOrder.size() );
    for ( uint32 index = 0; index < kLineCount; ++index )
    {
        SW_REQUIRE_EQUAL( index, listOrder[index] );
    }
}

/**
 * @brief [LogTest] 레코드의 완성된 줄은 고정 칸에 들어가면 할당하지 않고, 칸을 넘는 긴 줄만 힙 글에 둔다(크래시 처리기가 큐를 비울 때 짧은 줄은 힙을 부르지 않는다)
 */
SW_TEST_CASE( LogTest, RecordLineTextKeepsShortLinesInline )
{
    sw::LogRecord record{};
    {
        const sw::test::ScopedAllocationCount counter;
        record._formatted = sw::string_view{ "[Info][Engine] short line" };
        if ( sw::test::ScopedAllocationCount::kCountsAreActive )
            SW_EXPECT_EQUAL( uint64( 0 ), counter.getCount() );
    }
    SW_EXPECT_TRUE( sw::LogRecordLineTextTestAccess::isInline( record._formatted ) );
    SW_EXPECT_EQUAL( sw::string_view{ "[Info][Engine] short line" }, record._formatted.view() );

    const sw::string longLine( sw::LogRecord::LineText::kInlineCapacity + 10, 'x' );
    record._formatted = sw::string_view{ longLine };
    SW_EXPECT_FALSE( sw::LogRecordLineTextTestAccess::isInline( record._formatted ) );
    SW_EXPECT_EQUAL( longLine.size(), record._formatted.size() );
    SW_EXPECT_EQUAL( sw::string_view{ longLine }, sw::string_view{ record._formatted.c_str() } );

    // 다시 짧은 줄 — 칸으로 돌아오고 널로 끝난다
    record._formatted = sw::string_view{ "ok" };
    SW_EXPECT_TRUE( sw::LogRecordLineTextTestAccess::isInline( record._formatted ) );
    SW_EXPECT_EQUAL( sw::string_view{ "ok" }, sw::string_view{ record._formatted.c_str() } );
}

/**
 * @brief [LogTest] `FatalFormat::reportFatalError` 의 서식은 부른 자리(파일 · 줄)를 함께 든다 — 매크로 없이도 멈춤 줄이 부른 줄을 가리킨다
 */
SW_TEST_CASE( LogTest, FatalFormatCarriesTheCallSite )
{
    const auto readFormat = []( sw::FatalFormat format )
    { return format; };
    const sw::source_location here   = sw::source_location::current();
    const sw::FatalFormat     format = readFormat( "value %#" );
    SW_EXPECT_EQUAL( here.line() + 1, format._location.line() );
    SW_EXPECT_EQUAL( sw::string( here.file_name() ), sw::string( format._location.file_name() ) );
    SW_EXPECT_EQUAL( sw::string( "value %#" ), sw::string( format._format ) );
}

SW_TEST_FILE_END()
