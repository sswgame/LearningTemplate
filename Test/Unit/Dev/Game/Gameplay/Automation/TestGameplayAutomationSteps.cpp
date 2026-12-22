// 영역을 넘는 게임 로직 단계의 속성 검사(nogpu). 시계를 감는 실행은 시나리오(meadow_village_day 등)가 본다.
#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Engine/Diagnostics/Automation/AutomationStepTestUtil.h"

SW_TEST_FILE_BEGIN( TestGameplayAutomationSteps )

using namespace sw;

/**
 * @brief [GameplayAutomationStepsTest] AdvanceGameTime 은 한 해(366 일)까지만 감는다
 * @details 결함: minutes · hours 에 상한이 없어 `hours="1e9"` 가 검사를 지났고, 시계가 시 경계마다 한 번 돌며 알림을 쌓아 단계가 끝나지 않았다.
 */
SW_TEST_CASE( GameplayAutomationStepsTest, AdvanceGameTimeRejectsMoreThanAYear )
{
    using Util = AutomationStepTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<AdvanceGameTime hours=\"24\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<AdvanceGameTime hours=\"8784\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<AdvanceGameTime toHour=\"10\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<AdvanceGameTime hours=\"1e9\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<AdvanceGameTime minutes=\"600000\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<AdvanceGameTime hours=\"1\" minutes=\"1\"/>" ).has_value() ); // 정확히 하나
}

SW_TEST_FILE_END()
