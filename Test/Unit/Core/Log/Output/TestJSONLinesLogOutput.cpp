#include "pch.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Output/ILogOutput.h"
#include "Core/Log/Output/JSONLinesLogOutput.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestJSONLinesLogOutput )

// JSON lines 로그 — 칸과 이스케이프, 문맥의 추적 id, 장치가 달렸을 때만 백엔드가 줄마다 JSON 을 만든다.

using namespace sw;

namespace
{
    /** @brief 구조화 칸을 읽는 장치입니다 — 달리면 백엔드가 줄마다 `_json` 을 채웁니다. */
    class JSONCaptureOutput final : public ILogOutput
    {
    public:
        vector<string>     _listJSON{};
        mutex              _mutex{};
        [[nodiscard]] bool open() override { return true; }
        void               close() override {}
        bool               needsStructuredProperties() const override { return true; }
        void               write( const LogRecord& record ) override
        {
            ScopedLock<mutex> lock{ _mutex };
            _listJSON.push_back( record._json );
        }
    };

    /** @brief 구조화 칸을 읽지 않는 장치입니다 — 달려도 백엔드가 JSON 을 만들지 않습니다. */
    class PlainCaptureOutput final : public ILogOutput
    {
    public:
        vector<string>     _listJSON{};
        mutex              _mutex{};
        [[nodiscard]] bool open() override { return true; }
        void               close() override {}
        void               write( const LogRecord& record ) override
        {
            ScopedLock<mutex> lock{ _mutex };
            _listJSON.push_back( record._json );
        }
    };
} // namespace

SW_TEST_CASE( JSONLinesLogOutputTest, EscapesQuotesBackslashesAndControlCharacters )
{
    string escaped;
    StringUtil::appendJSONEscaped( escaped, "a\"b\\c\nd\te\x01" );
    SW_EXPECT_TRUE_MSG( escaped == "a\\\"b\\\\c\\nd\\te\\u0001", escaped.c_str() );
    string korean;
    StringUtil::appendJSONEscaped( korean, "서버" );
    SW_EXPECT_TRUE( korean == "서버" ); // UTF-8 이어짐 바이트는 그대로
    string invalid;
    StringUtil::appendJSONEscaped( invalid, "a\xFF"
                                            "b\b" );
    SW_EXPECT_TRUE_MSG( invalid == "a\\ufffdb\\b", invalid.c_str() ); // 줄이 늘 올바른 JSON 이다 — 예전 백엔드는 잘못된 바이트를 그대로 흘렸다
}

SW_TEST_CASE( JSONLinesLogOutputTest, LineHasThePropertiesThatArePresent )
{
    JSONLogFields params;
    params._time               = "2026-10-28 9:5:3";
    params._metadata._time     = UnixMilliseconds{ 1234 };
    params._metadata._sequence = 5;
    params._metadata._threadID = 2;
    params._level              = LogLevel::Warning;
    params._tag                = "Server";
    params._message            = "hello \"world\"";
    params._file               = "A.cpp";
    params._line               = 7;
    string line;
    JSONLinesLogOutput::appendLine( line, params );
    SW_EXPECT_TRUE_MSG( line == "{\"time\":\"2026-10-28 9:5:3\",\"ts\":1234,\"seq\":5,\"thread\":2,\"level\":\"warning\",\"tag\":\"Server\",\"msg\":\"hello \\\"world\\\"\",\"file\":\"A.cpp\",\"line\":7}\n",
                        line.c_str() ); // 틱 · 추적 id · 계정 · id 칸은 없는 값이라 빠진다

    params._id                             = "Audit.Login";
    params._metadata._bHasClock            = true;
    params._metadata._clock                = LogClock::Tick;
    params._metadata._clockNumber          = 42;
    params._metadata._context._traceID     = LogTraceID{ 0x0123456789abcdefull, 0x1 };
    params._metadata._context._principalID = 0x42;
    line.clear();
    JSONLinesLogOutput::appendLine( line, params );
    SW_EXPECT_TRUE_MSG( line.find( "\"tick\":42,\"trace\":\"0123456789abcdef0000000000000001\",\"acct\":\"0000000000000042\",\"id\":\"Audit.Login\",\"msg\"" ) != string::npos,
                        line.c_str() );
    SW_EXPECT_TRUE( line.back() == '\n' );
}

SW_TEST_CASE( JSONLinesLogOutputTest, BackendBuildsJSONOnlyWhenAStructuredOutputIsAttached )
{
    AsyncLogBackend logger( test::makeScratchPath( "backend.log" ) ); // 기본 파일 장치도 케이스 폴더에 쓴다
    logger.initialize();
    unique_ptr<PlainCaptureOutput> plain  = make_unique<PlainCaptureOutput>();
    PlainCaptureOutput*            pPlain = plain.get();
    SW_REQUIRE_TRUE( logger.addOutput( std::move( plain ) ) );
    logger.writeEvent( LogEvent{ LogLevel::Info, "Test", "before", __FILE__, __LINE__ } );

    unique_ptr<JSONCaptureOutput> json  = make_unique<JSONCaptureOutput>();
    JSONCaptureOutput*            pJSON = json.get();
    SW_REQUIRE_TRUE( logger.addOutput( std::move( json ) ) );
    LogContext context;
    context._traceID = LogTraceID{ 0, 9 };
    {
        ScopedLogContext scope( context );
        logger.writeEvent( LogEvent{ LogLevel::Info, "Test", "after", __FILE__, __LINE__, "Test.Json" } );
    }
    logger.shutdown();

    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( pPlain->_listJSON.size() ) );
    SW_EXPECT_TRUE( pPlain->_listJSON[0].empty() ); // 장치가 달리기 전의 줄은 JSON 을 만들지 않았다
    // 비동기 백엔드라 "before" 가 JSON 장치를 붙인 뒤에 나갈 수 있다 — 그래도 그 줄은 JSON 없이 쓴 줄이다(만드는 때는 쓰기 때다)
    SW_REQUIRE_TRUE( pJSON->_listJSON.empty() == false && pJSON->_listJSON.size() <= 2 );
    if ( pJSON->_listJSON.size() == 2 )
        SW_EXPECT_TRUE( pJSON->_listJSON[0].empty() );
    const string& line = pJSON->_listJSON.back();
    SW_EXPECT_TRUE_MSG( line.find( "\"level\":\"info\"" ) != string::npos, line.c_str() );
    SW_EXPECT_TRUE_MSG( line.find( "\"trace\":\"00000000000000000000000000000009\"" ) != string::npos, line.c_str() );
    SW_EXPECT_TRUE_MSG( line.find( "\"id\":\"Test.Json\",\"msg\":\"after\"" ) != string::npos, line.c_str() );
}

SW_TEST_FILE_END()
