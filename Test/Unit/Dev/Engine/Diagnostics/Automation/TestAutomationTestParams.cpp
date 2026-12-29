// AutomationTestParamsTest — 시나리오 선언에서 나오는 글: `<Launch>` 변수의 명령줄 인자, 시나리오 경로의 이름 줄기(nogpu).
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Engine/Diagnostics/Automation/AutomationTestParamsTestAccess.h"

SW_TEST_FILE_BEGIN( TestAutomationTestParams )

using namespace sw;

/**
 * @brief [AutomationTestParamsTest] `<Launch>` 변수는 선언 순서대로 `-이름=값` 을 빈칸으로 이어 붙인 명령줄이 되고, 선언이 없으면 빈 글이다
 */
SW_TEST_CASE( AutomationTestParamsTest, LaunchVariablesBecomeCommandLineArguments )
{
    AutomationTestParams params;
    SW_EXPECT_TRUE( AutomationTestParamsTestAccess::makeLaunchArguments( params ).empty() );

    params._listLaunchVariable.push_back( NamedText{ "gv_a", "1" } );
    SW_EXPECT_EQUAL( string( "-gv_a=1" ), AutomationTestParamsTestAccess::makeLaunchArguments( params ) );
    params._listLaunchVariable.push_back( NamedText{ "gv_b", "x" } );
    SW_EXPECT_EQUAL( string( "-gv_a=1 -gv_b=x" ), AutomationTestParamsTestAccess::makeLaunchArguments( params ) );
}

/**
 * @brief [AutomationTestParamsTest] 이름 줄기는 마지막 `/` 뒤 파일 이름의 첫 `.` 앞이다 — 폴더의 점은 보지 않고, 확장자가 없으면 파일 이름 그대로다
 */
SW_TEST_CASE( AutomationTestParamsTest, ScenarioStemIsTheFileNameBeforeItsFirstDot )
{
    SW_EXPECT_EQUAL( string( "fog" ), AutomationScenario::getScenarioStem( "dev/game/automation/outdoor/fog.scenario.xml" ) );
    SW_EXPECT_EQUAL( string( "fog" ), AutomationScenario::getScenarioStem( "fog.scenario.xml" ) );
    SW_EXPECT_EQUAL( string( "fog" ), AutomationScenario::getScenarioStem( "game/v1.2/fog" ) );
    SW_EXPECT_TRUE( AutomationScenario::getScenarioStem( "" ).empty() );
}

SW_TEST_FILE_END()
