// LoadBotMetricsTest — 부하 봇 지표의 조회: 동작마다의 오류 수, 종류마다의 푸시 수, 연결 열림 · 실패 · 끊김 수가 기록한 대로 나온다(nogpu).
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Programs/OnlineLoadBot/LoadBotMetrics.h"
#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Programs/OnlineLoadBot/LoadBotMetricsTestAccess.h"

SW_TEST_FILE_BEGIN( TestLoadBotMetrics )

using namespace sw;

/**
 * @brief [LoadBotMetricsTest] 오류는 그 동작에만 세고 성공은 세지 않는다 — 합은 `getTotalErrorCount` 와 같다
 */
SW_TEST_CASE( LoadBotMetricsTest, ErrorsAreCountedPerAction )
{
    LoadBotMetrics metrics;
    metrics.recordLatency( LoadBotAction::Login, Duration::fromMicroseconds( 100 ), "" );
    metrics.recordLatency( LoadBotAction::Login, Duration::fromMicroseconds( 200 ), "timeout" );
    metrics.recordLatency( LoadBotAction::ChatSend, Duration::fromMicroseconds( 300 ), "timeout" );
    metrics.recordLatency( LoadBotAction::ChatSend, Duration::fromMicroseconds( 400 ), "refused" );

    vector<LoadBotActionSummary> listSummary;
    LoadBotMetricsTestAccess::summarize( metrics, listSummary );
    SW_REQUIRE_EQUAL( size_t( 2 ), listSummary.size() ); // 끝난 동작이 없는 Logout 은 요약에 없다
    SW_EXPECT_EQUAL( string( "login" ), listSummary[0]._actionName );
    SW_EXPECT_EQUAL( int64( 1 ), listSummary[0]._errorCount );
    SW_EXPECT_EQUAL( int64( 2 ), listSummary[0]._count ); // 오류로 끝난 동작도 끝난 동작이다
    SW_EXPECT_EQUAL( string( "chat_send" ), listSummary[1]._actionName );
    SW_EXPECT_EQUAL( int64( 2 ), listSummary[1]._errorCount );
    SW_EXPECT_EQUAL( int64( 3 ), metrics.getTotalErrorCount() );
}

/**
 * @brief [LoadBotMetricsTest] 푸시는 종류마다, 연결은 열림 · 실패 · 끊김으로 따로 센다 — 받은 적 없는 푸시 종류는 0 이다
 */
SW_TEST_CASE( LoadBotMetricsTest, PushesAndConnectionsAreCountedSeparately )
{
    LoadBotMetrics metrics;
    metrics.recordPush( 7 );
    metrics.recordPush( 7 );
    metrics.recordPush( 9 );
    metrics.recordConnection( true );
    metrics.recordConnection( true );
    metrics.recordConnection( false );
    metrics.recordDisconnect();
    const string table = metrics.formatTable( Duration::zero() ); // 값은 보고서 표로만 읽는다(운영 코드가 부르는 길)
    SW_EXPECT_TRUE_MSG( StringUtil::contains( table, "push 7 x2\n" ), table );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( table, "push 9 x1\n" ), table );
    SW_EXPECT_FALSE_MSG( StringUtil::contains( table, "push 8 " ), table ); // 받은 적 없는 푸시 종류는 줄이 없다
    SW_EXPECT_TRUE_MSG( StringUtil::contains( table, "connections opened 2 failed 1 closed 1" ), table );
}

/**
 * @brief [LoadBotMetricsTest] 보고서 JSON 은 규모(봇 수) · 버린 도착 · 연결 실패와 서버의 상주 메모리 처음 · 끝을 싣는다 — 부하 예산 비교기가 이 칸으로 규모를 가른다
 */
SW_TEST_CASE( LoadBotMetricsTest, ReportCarriesScaleAndResidentMemory )
{
    LoadBotMetrics metrics;
    metrics.recordDroppedArrival();
    metrics.recordConnection( false );
    LoadBotServerStats serverStats;
    serverStats._residentStartBytes = 1000;
    serverStats._residentEndBytes   = 2500;
    metrics.setServerStats( serverStats );
    LoadBotScenario scenario;
    scenario._botCount           = 400;
    const expected<string> report = metrics.formatJSON( scenario, Duration::zero() );
    SW_REQUIRE_TRUE( report.has_value() );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( *report, "<report>" ) );
    const JSONValue root   = document.getRoot();
    const JSONValue server = root.get( "_server" );
    int64           value  = 0;
    SW_EXPECT_TRUE( root.readMember( "_botCount", Requirement::Required, value ) );
    SW_EXPECT_EQUAL( int64( 400 ), value );
    SW_EXPECT_TRUE( root.readMember( "_droppedArrivalCount", Requirement::Required, value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value );
    SW_EXPECT_TRUE( root.get( "_connection" ).readMember( "_failed", Requirement::Required, value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value );
    SW_EXPECT_TRUE( server.readMember( "_residentStartBytes", Requirement::Required, value ) );
    SW_EXPECT_EQUAL( int64( 1000 ), value );
    SW_EXPECT_TRUE( server.readMember( "_residentEndBytes", Requirement::Required, value ) );
    SW_EXPECT_EQUAL( int64( 2500 ), value );
}

SW_TEST_FILE_END()
