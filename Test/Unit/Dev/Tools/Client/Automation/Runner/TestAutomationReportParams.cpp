// AutomationReportTest — 단계 보고의 쓰기(`AutomationReportParams::write`)와 부모의 읽기(`AutomationStageReport::load`)가 같은 키를 쓰는지 본다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationReportParams.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationReportParams )

using namespace sw;

/**
 * @brief [AutomationReportTest] 쓴 보고를 부모가 읽으면 이름 · 실패 종류 · 까닭 · 종료 코드 · 기록이 같다. 통과한 실행의 실패 종류는 빈 글이다
 * @details 읽는 칸 이름은 반사 구조체, 쓰는 키는 생성 상수(`AutomationReportKey`)라 한쪽만 바뀌면 여기서 진다.
 */
SW_TEST_CASE( AutomationReportTest, WrittenReportReadsBack )
{
    const AutomationRunResult      failed = AutomationRunResult::failed( AutomationFailureType::Assertion, "frame 3: got 2", "<Expect> #1" );
    const vector<string>           listFailure{ "frame 3: got 2" };
    const vector<AutomationRecord> listRecord{
        {3, "Object.X(Player)", "1.5", false},
        {4,       "Frame.Time",    "",  true}
    };
    AutomationReportParams params;
    params._scenarioName = "game.probe";
    params._pResultName  = "Failed";
    params._exitCode     = 7;
    params._pRunResult   = &failed;
    params._pListFailure = &listFailure;
    params._pListRecord  = &listRecord;
    params._backendName  = "dx12";
    params._outputFolder = "probe-output-folder-41";

    const AbsolutePath reportPath = test::TestRunner::makeScratchPath( "stage.report.json" );
    params.write( reportPath );
    // 산출물 폴더는 스크립트(결정성 판정 · golden-review)가 읽는 칸이다 — 빠지면 그쪽이 폴더를 시각 · 개수로 짐작하던 때로 돌아간다.
    string reportText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( reportPath, reportText ).has_value() );
    SW_EXPECT_TRUE( reportText.find( "\"outputFolder\"" ) != string::npos );
    SW_EXPECT_TRUE( reportText.find( "probe-output-folder-41" ) != string::npos );
    const expected<AutomationStageReport> read = AutomationStageReport::load( reportPath );
    SW_REQUIRE_TRUE( read.has_value() );
    SW_EXPECT_EQUAL( string( "game.probe" ), read->_name );
    SW_EXPECT_EQUAL( string( "Assertion" ), read->_type );
    SW_EXPECT_EQUAL( string( "frame 3: got 2" ), read->_reason );
    SW_EXPECT_EQUAL( 7, read->_exitCode );
    SW_EXPECT_TRUE( read->_listRecord == listRecord );

    const AutomationRunResult passed = AutomationRunResult::passed();
    params._pResultName              = "Passed";
    params._exitCode                 = 0;
    params._pRunResult               = &passed;
    params._pListFailure             = nullptr;
    params._pListRecord              = nullptr;
    params.write( reportPath );
    const expected<AutomationStageReport> readPassed = AutomationStageReport::load( reportPath );
    SW_REQUIRE_TRUE( readPassed.has_value() );
    SW_EXPECT_TRUE( readPassed->_type.empty() );
    SW_EXPECT_TRUE( readPassed->_listRecord.empty() );
}

/** @brief [AutomationReportTest] 없는 파일 · JSON 이 아닌 글 · 다른 종류나 칸이 빠진 옛 보고는 까닭과 함께 진다 — 통과로 읽지 않는다 */
SW_TEST_CASE( AutomationReportTest, UnreadableReportsAreErrors )
{
    const AbsolutePath reportPath = test::TestRunner::makeScratchPath( "broken.report.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( reportPath, string_view{ R"({ "type": "Scenario", "run": {}, "items": [] })" } ).has_value() );
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( AutomationStageReport::load( reportPath ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( reportPath, string_view{ R"({ "type": "Scenario", "run": { "exitCode": 0 }, "items": [] })" } ).has_value() );
    SW_EXPECT_FALSE( AutomationStageReport::load( reportPath ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( reportPath, string_view{ R"({ "type": "Unit", "run": { "exitCode": 0 }, "items": [ { "name": "x", "records": [] } ] })" } ).has_value() );
    SW_EXPECT_FALSE( AutomationStageReport::load( reportPath ).has_value() );
}

SW_TEST_FILE_END()
