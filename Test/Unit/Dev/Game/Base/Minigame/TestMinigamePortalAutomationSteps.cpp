// 허브 입구를 도는 단계의 속성 검사(nogpu). 드나드는 실행은 시나리오 hub/hub_portals 가 본다.
#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Engine/Diagnostics/Automation/AutomationStepTestUtil.h"

SW_TEST_FILE_BEGIN( TestMinigamePortalAutomationSteps )

using namespace sw;

/**
 * @brief [MinigamePortalAutomationStepsTest] VisitMinigamePortals 는 입구 자리의 식을 모두 적어야 한다
 * @details 기본값이 있으면 틀린 자리의 입구가 시나리오가 적지 않은 식으로 통과한다. 열 수 0 은 자리 계산을 0 으로 나눈다.
 */
SW_TEST_CASE( MinigamePortalAutomationStepsTest, VisitNeedsTheWholeSlotLayout )
{
    using Util = AutomationStepTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<VisitMinigamePortals startX=\"-24\" startZ=\"32\" spacing=\"7\" columns=\"8\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<VisitMinigamePortals startX=\"-24\" startZ=\"32\" spacing=\"7\" columns=\"8\" except=\"a,b\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<VisitMinigamePortals startX=\"-24\" startZ=\"32\" spacing=\"7\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<VisitMinigamePortals startX=\"-24\" startZ=\"32\" spacing=\"7\" columns=\"0\"/>" ).has_value() );
}

SW_TEST_FILE_END()
