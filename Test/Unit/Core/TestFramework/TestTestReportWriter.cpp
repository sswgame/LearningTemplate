// 테스트 보고 공통 형식 — 머리(판 · 종류 · run) 뒤에 항목마다 공통 칸이 먼저, 종류별 칸이 그 뒤에 온다. 고정 버퍼(행 감시)에도 같은 모양으로 쓴다.
#include "pch.h"

#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestReportWriter.h"

SW_TEST_FILE_BEGIN( TestTestReportWriter )

using namespace sw;

SW_TEST_CASE( TestReportWriterTest, WritesHeadRunAndItemsWithCommonKeysFirst )
{
    string               text;
    JSONWriter           writer{ text };
    const vector<string> listFailure{ "a.cpp(3): error: broke" };
    {
        TestReportWriter report{ writer, &TestReportTypes::_pUnitTest };
        writer.key( "seed" );
        writer.valueUint( 7 );
        report.beginItems();
        report.beginItem( TestReportWriter::Item{ "Suite.Case", "Failed", "Assertion", "", 12, &listFailure } );
        writer.key( "line" );
        writer.valueInt( 3 );
        report.endItem();
        report.finish();
    }
    SW_REQUIRE_TRUE( writer.isComplete() );
    SW_EXPECT_EQUAL( string( "{\"schemaVersion\":0,\"type\":\"UnitTest\",\"run\":{\"seed\":7},\"items\":[{\"name\":\"Suite.Case\",\"result\":\"Failed\",\"failureType\":\"Assertion\","
                             "\"reason\":\"\",\"milliseconds\":12,\"failures\":[\"a.cpp(3): error: broke\"],\"line\":3}]}" ),
                     text );
}

SW_TEST_CASE( TestReportWriterTest, FixedBufferReportHasTheSameShape )
{
    utf8       arrBuffer[512]{};
    JSONWriter writer{ arrBuffer, static_cast<uint32>( sizeof( arrBuffer ) ) };
    {
        TestReportWriter report{ writer, &TestReportTypes::_pScenario };
        report.beginItems();
        report.beginItem( TestReportWriter::Item{ "hang", "TimedOut", "Hang", "stopped", 0, nullptr } );
        report.endItem();
        report.finish();
    }
    SW_REQUIRE_TRUE( writer.isComplete() );
    SW_EXPECT_TRUE( StringUtil::contains( arrBuffer, "\"type\":\"Scenario\",\"run\":{},\"items\":[{\"name\":\"hang\"" ) );
    SW_EXPECT_TRUE( StringUtil::contains( arrBuffer, "\"failures\":[]" ) );
}

SW_TEST_FILE_END()
