#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Engine/Diagnostics/Automation/AutomationStepTestUtil.h"

SW_TEST_FILE_BEGIN( TestAutomationRunnerSteps )

using namespace sw;

// 값이 하나도 없는 sequence 는 거칠 값이 없어 실행에서 늘 통과했다. 읽기에서 져야 한다.
SW_TEST_CASE( AutomationRunnerStepsTest, ExpectVisitedRejectsAnEmptySequence )
{
    using Util = AutomationStepTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\"a, b\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" is=\"a\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\"\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\" , \"/>" ).has_value() );
}

// 어느 시나리오도 쓰지 않는 단계 다섯 — 등록이 살아 있고 적어 둔 속성으로 읽히는지 본다(시나리오가 없어 이름이 바뀌거나 등록이 빠져도 드러나지 않았다).
SW_TEST_CASE( AutomationRunnerStepsTest, StepsWithoutAScenarioStillValidate )
{
    using Util = AutomationStepTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Wheel y=\"1\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Wheel x=\"0.5\" y=\"-1\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<CloseWindow within=\"2\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<CloseWindow/>" ).has_value() ); // 시한은 기본값이 있다
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Fail reason=\"not reached\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Fail/>" ).has_value() ); // 까닭은 적지 않아도 된다
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Skip reason=\"no device\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<UILayoutDump file=\"layout.txt\"/>" ).has_value() );
}

SW_TEST_FILE_END()
