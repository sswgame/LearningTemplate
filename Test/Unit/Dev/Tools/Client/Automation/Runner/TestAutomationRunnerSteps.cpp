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

SW_TEST_FILE_END()
