// 조종 단계(Intent · Possess)의 속성 검사(nogpu). 폰을 모는 실행은 시나리오(vehicles · boat 등)가 본다.
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Engine/Diagnostics/Automation/AutomationStepTestUtil.h"

SW_TEST_FILE_BEGIN( TestControlAutomationSteps )

using namespace sw;

/**
 * @brief [ControlAutomationStepsTest] Intent 의 frames 는 36000(60 Hz 로 10 분)까지다
 * @details 결함: frames 에 상한이 없어 `frames="4000000000"` 이 검사를 지났고, 실행이 의도 목록을 그 수만큼 한 번에 할당했다.
 */
SW_TEST_CASE( ControlAutomationStepsTest, IntentFramesHaveAnUpperBound )
{
    using Util = AutomationStepTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Intent pawn=\"Car\" move=\"0,1\" frames=\"900\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Intent pawn=\"Car\" frames=\"36000\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<Intent pawn=\"Car\" frames=\"36001\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<Intent pawn=\"Car\" frames=\"4000000000\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<Intent pawn=\"Car\" frames=\"0\"/>" ).has_value() );
}

// 같은 폰의 연달은 `<Intent>` 는 앞 것이 끝난 프레임에 돈다 - 한 프레임에 겹치면 마지막 것만 남았다(medieval 의 진흙 · 막기 버튼).
SW_TEST_CASE( ControlAutomationStepsTest, ConsecutiveIntentsOfOnePawnRunOnSeparateFrames )
{
    AutomationScenario scenario;
    SW_REQUIRE_TRUE( scenario.parse( "<Scenario name=\"test.intent\"><Intent pawn=\"Player\" frames=\"2\"/><Intent pawn=\"Player\"/><Intent pawn=\"Foe\"/><Pass/></Scenario>", "test.scenario.xml" )
                         .has_value() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, scenario.getSteps().size() );
    SW_EXPECT_EQUAL( scenario.getSteps()[0]._frameIndex + 2u, scenario.getSteps()[1]._frameIndex );
    SW_EXPECT_EQUAL( scenario.getSteps()[1]._frameIndex, scenario.getSteps()[2]._frameIndex ); // 다른 폰은 함께 든다
}

SW_TEST_FILE_END()
