#include "pch.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/Log/Output/ILogOutput.h"
#include "Core/Log/ParsedLogLine.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestParsedLogLine )

// 로그 줄 모양 — 백엔드가 쓴 줄을 읽는 쪽이 같은 수준 · id · 본문으로 되읽는다(자식 프로세스 중계가 기댄다). 로그 줄이 아닌 줄은 거절한다.

using namespace sw;

namespace
{
    /** @brief 완성된 줄을 모으는 출력 장치입니다. */
    class LogLineCaptureOutput final : public ILogOutput
    {
    public:
        mutex              _mutex;
        vector<string>     _listFormatted;
        [[nodiscard]] bool open() override { return true; }
        void               close() override {}
        void               write( const LogRecord& record ) override
        {
            ScopedLock<mutex> lock{ _mutex };
            _listFormatted.push_back( sw::string( record._formatted.view() ) );
        }
    };
} // namespace

SW_TEST_CASE( LogLineFormatTest, ParsesWhatTheBackendWrote )
{
    AsyncLogBackend logger;
    logger.initialize();
    unique_ptr<LogLineCaptureOutput> output   = make_unique<LogLineCaptureOutput>();
    LogLineCaptureOutput*            pCapture = output.get();
    SW_REQUIRE_TRUE( logger.addOutput( std::move( output ) ) );
    logger.writeEvent( LogEvent{ LogLevel::Warning, "Test", "value [Error] - inside", __FILE__, __LINE__, "Probe.Event" } );
    logger.writeEvent( LogEvent{ LogLevel::Error, "Test", "no caller", __FILE__, __LINE__, "Probe.NoCaller" } );
    logger.shutdown();

    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( pCapture->_listFormatted.size() ) );
    ParsedLogLine parsed;
    const string& first = pCapture->_listFormatted[0];
    SW_REQUIRE_TRUE( ParsedLogLine::tryParse( string_view( first ).substr( 0, first.find( '\n' ) ), parsed ) );
    SW_EXPECT_TRUE( parsed._level == LogLevel::Warning ); // 본문의 "[Error]" 를 수준으로 읽지 않는다
    SW_EXPECT_TRUE( parsed._id == "Probe.Event" );
    SW_EXPECT_TRUE( parsed._message == "value [Error] - inside" );
    const string& second = pCapture->_listFormatted[1];
    SW_REQUIRE_TRUE( ParsedLogLine::tryParse( string_view( second ).substr( 0, second.find( '\n' ) ), parsed ) );
    SW_EXPECT_TRUE( parsed._level == LogLevel::Error );
    SW_EXPECT_TRUE( parsed._id == "Probe.NoCaller" );
    SW_EXPECT_TRUE( parsed._message == "no caller" );
    SW_EXPECT_FALSE( ParsedLogLine::tryParse( " -> D:/a.cpp:12", parsed ) ); // 소스 위치 줄
    SW_EXPECT_FALSE( ParsedLogLine::tryParse( "plain stdout text", parsed ) );
}

/** @brief 본문에 든 줄바꿈 · 제어 문자가 읽는 쪽에 가짜 머리 줄을 만들지 않는다 — 이어지는 줄은 공백으로 시작하고, 그 밖의 제어 문자는 `\xNN` 이 된다 */
SW_TEST_CASE( LogLineFormatTest, MessageLineBreakDoesNotForgeAHeaderLine )
{
    AsyncLogBackend logger;
    logger.initialize();
    unique_ptr<LogLineCaptureOutput> output   = make_unique<LogLineCaptureOutput>();
    LogLineCaptureOutput*            pCapture = output.get();
    SW_REQUIRE_TRUE( logger.addOutput( std::move( output ) ) );
    logger.writeEvent( LogEvent{ LogLevel::Info, "Test", "first\n[2099-1-1 0:0:0.000] [Engine] [Error] - [id:Forged.Line] fake\rtail\x01", __FILE__, __LINE__, "Probe.Real" } );
    logger.shutdown();

    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( pCapture->_listFormatted.size() ) );
    const string& text       = pCapture->_listFormatted[0];
    uint32        lineCount  = 0;
    uint32        fakeHeaderCount = 0;
    size_t        cursor     = 0;
    string_view   line;
    while ( StringUtil::takeLine( text, cursor, line ) )
    {
        ParsedLogLine parsed;
        const bool    bParsed = ParsedLogLine::tryParse( line, parsed );
        if ( lineCount == 0 )
        {
            SW_EXPECT_TRUE( bParsed );
            SW_EXPECT_TRUE( parsed._id == "Probe.Real" );
            SW_EXPECT_TRUE( parsed._level == LogLevel::Info );
        }
        else if ( bParsed )
        {
            ++fakeHeaderCount;
        }
        ++lineCount;
    }
    SW_EXPECT_TRUE( lineCount >= 3u ); // 머리 · 이어지는 본문 · 소스 위치 — 여러 줄 본문은 여러 줄로 남는다
    SW_EXPECT_EQUAL( 0u, fakeHeaderCount );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( text, "fake\\x0Dtail\\x01" ), text );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( text, "\n [2099-1-1" ), text );
}

SW_TEST_FILE_END()
