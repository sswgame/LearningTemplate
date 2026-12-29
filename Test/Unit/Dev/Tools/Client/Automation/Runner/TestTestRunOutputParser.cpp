#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Client/Automation/Runner/TestRunOutputParser.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestRunner.h"

SW_TEST_FILE_BEGIN( TestTestRunOutputParser )

using namespace sw;

SW_TEST_CASE( TestRunOutputParserTest, EditorScenariosTurnTheEditorOn )
{
    const vector<string> listEditor = TestRunOutputParser::makeScenarioArguments( "dev/editor/automation/engine/editor/x.scenario.xml", "dx12" );
    SW_EXPECT_TRUE( listEditor[0] == "-dx12" );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( listEditor.size() ) );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( TestRunOutputParser::makeScenarioArguments( "dev/game/automation/hub/desktop/editor/x.scenario.xml", {} ).size() ) );
    const vector<string> listGame = TestRunOutputParser::makeScenarioArguments( "dev/game/automation/a/x.scenario.xml", {} );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listGame.size() ) );
}

// 결함: 인자를 `--test_filter` 로 만들고 `:` 로 이었다 — 실행기의 인자는 `--test-filter` 이고 거르개는 쉼표로 가른다(`TestRunner::matchesFilter`).
SW_TEST_CASE( TestRunOutputParserTest, UnitTestArgumentsMatchTheRunner )
{
    const vector<string> listArgument = TestRunOutputParser::makeUnitTestArguments( "A.b,C.d" );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listArgument.size() ) );
    SW_EXPECT_TRUE( listArgument[0] == "-test" );
    SW_EXPECT_TRUE( listArgument[1] == "-test-filter=A.b,C.d" );
    SW_EXPECT_TRUE( test::TestRunner::matchesFilter( "A.b,C.d", "C.d", {} ) ); // 패널이 만드는 모양을 실행기가 받는다
    SW_EXPECT_FALSE( test::TestRunner::matchesFilter( "A.b,C.d", "C.e", {} ) );
}

// 패널은 종료 코드 옆에 실행기의 끝 줄을 낸다 — 마지막 끝 줄을 고르고, 없으면 빈 글이다.
SW_TEST_CASE( TestRunOutputParserTest, FindsTheLastResultLine )
{
    SW_EXPECT_TRUE( TestRunOutputParser::findResultLine( { "[ RUN      ] A.b", "TEST_RESULT=FAILED run=1 failed=1 skipped=0", "trailing log" } ) == "TEST_RESULT=FAILED run=1 failed=1 skipped=0" );
    SW_EXPECT_TRUE( TestRunOutputParser::findResultLine( { "SCENARIO_RESULT=PASSED stages=2 failed=0 notRun=0" } ) == "SCENARIO_RESULT=PASSED stages=2 failed=0 notRun=0" );
    SW_EXPECT_TRUE( TestRunOutputParser::findResultLine( { "[ RUN      ] A.b" } ).empty() );
    // 로그 머리가 붙은 줄도 읽는다(파이썬 `app_run.read_last_result_line` 과 같은 규칙)
    SW_EXPECT_TRUE( TestRunOutputParser::findResultLine( { "[Info] [Scenario] SCENARIO_RESULT=FAILED stages=4 failed=1 notRun=2\r" } ) == "SCENARIO_RESULT=FAILED stages=4 failed=1 notRun=2" );
    // 에디터 자체 테스트의 끝 줄은 통째로 읽는다 — 안의 `TEST_RESULT=` 에서 자르지 않는다.
    SW_EXPECT_TRUE( TestRunOutputParser::findResultLine( { "[Info] [Editor] EDITOR_TEST_RESULT=PASSED run=2 failed=0 skipped=0" } ) ==
                    "EDITOR_TEST_RESULT=PASSED run=2 failed=0 skipped=0" );
}

SW_TEST_CASE( TestRunOutputParserTest, CollectsResultStates )
{
    const vector<string>      listLine{ "[==========] 3 of 3 registered case(s), seed 1", "[ RUN      ] A.pass", "[       OK ] A.pass (1.5 ms)", "[ RUN      ] A.fail",
                                   "[  FAILED  ] A.fail (2 ms)", "[ RUN      ] A.crash", "[  FAILED  ] 1 tests, listed below:" };
    vector<TestRunOutputParser::CaseResult> listResult;
    TestRunOutputParser::collectResults( listLine, listResult );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listResult.size() ) );
    SW_EXPECT_TRUE( listResult[0]._name == "A.pass" );
    SW_EXPECT_TRUE( listResult[0].isPassed() );
    SW_EXPECT_NEAR( 1.5f, listResult[0]._milliseconds, 0.001f );
    SW_EXPECT_FALSE( listResult[1].isPassed() );
    SW_EXPECT_TRUE( string_view( listResult[1].getStateText() ) == "FAILED" );
    SW_EXPECT_FALSE( listResult[2].isPassed() ); // 끝 줄 없이 끝났다
    SW_EXPECT_TRUE( string_view( listResult[2].getStateText() ) == "DID NOT FINISH" );
}

// 결함: 케이스 이름 검사가 `/` 를 몰라 매개변수 케이스(`Suite.Case/3`)의 결과를 버렸다.
SW_TEST_CASE( TestRunOutputParserTest, ParameterizedCaseKeepsItsResult )
{
    const vector<string>      listLine{ "[ RUN      ] A.param/3", "[  FAILED  ] A.param/3 (2 ms)" };
    vector<TestRunOutputParser::CaseResult> listResult;
    TestRunOutputParser::collectResults( listLine, listResult );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listResult.size() ) );
    SW_EXPECT_TRUE( listResult[0]._name == "A.param/3" );
    SW_EXPECT_TRUE( listResult[0]._state == TestRunCaseState::Failed );
}

SW_TEST_CASE( TestRunOutputParserTest, CountsOnlyErrorLogLines )
{
    const vector<string> listLine{ "12:00:00 [Error] Core - boom", "12:00:00 [Warning] Core - careful", "12:00:00 [Info] Core - [Error] quoted", "[  FAILED  ] A.b (1 ms)",
                                   "12:00:01 [Error] Core - again" };
    SW_EXPECT_EQUAL( 2u, TestRunOutputParser::countUndeclaredErrorLines( listLine ) );
}

// 단위 테스트 실행의 끝 줄이 알린 선언된 Error 줄 수(`SW_EXPECT_LOG`)는 오류 줄 수에서 뺀다 — 거절 경로 테스트가 일부러 낸 줄이 오류로 보이지 않게.
SW_TEST_CASE( TestRunOutputParserTest, DeclaredErrorLinesAreNotCounted )
{
    StringBuilder<constant::buffer::kMax128> declaredLine;
    declaredLine.appendFormat( "%#2 error log line(s) declared with SW_EXPECT_LOG", sw::test::kDeclaredErrorLinesPrefix );
    const vector<string> listLine{ "12:00:00 [Error] Core - declared one", "12:00:00 [Error] Core - declared two", "12:00:01 [Error] Core - real", declaredLine.toString() };
    SW_EXPECT_EQUAL( 1u, TestRunOutputParser::countUndeclaredErrorLines( listLine ) );
}

SW_TEST_FILE_END()
