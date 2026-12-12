// 영역을 넘는 게임 로직 단계의 속성 검사(nogpu). 시계를 감는 실행은 시나리오(meadowvillage_day 등)가 본다.
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    /** @brief 단계 하나뿐인 시나리오 글을 읽어 그 단계를 등록된 검사 함수에 넣습니다(실행기의 시작 검사와 같은 길). */
    expected<void> validateSingleStep( string_view stepXML )
    {
        AutomationScenario                        scenario;
        StringBuilder<constant::buffer::kMax1024> text;
        text.appendFormat( "<Scenario name=\"test.gameplaysteps\">%#<Pass/></Scenario>", stepXML );
        const auto parsed = scenario.parse( text.view(), "test.scenario.xml" );
        if ( parsed.has_value() == false )
            return parsed;
        const AutomationStep&                   step          = scenario.getSteps().front();
        const AutomationStepRegistration* const pRegistration = AutomationStepRegistry::find( step._kind );
        if ( pRegistration == nullptr || pRegistration->_pValidate == nullptr )
            return sw::unexpected( Error{ ErrorKind::NotFound, "no registered step validator", step._kind } );
        return pRegistration->_pValidate( step );
    }
} // namespace

/**
 * @brief [GameplayAutomationStepsTest] AdvanceGameTime 은 한 해(366 일)까지만 감는다
 * @details 결함: minutes · hours 에 상한이 없어 `hours="1e9"` 가 검사를 지났고, 시계가 시 경계마다 한 번 돌며 알림을 쌓아 단계가 끝나지 않았다.
 */
SW_TEST_CASE( GameplayAutomationStepsTest, AdvanceGameTimeRejectsMoreThanAYear )
{
    SW_EXPECT_TRUE( validateSingleStep( "<AdvanceGameTime hours=\"24\"/>" ).has_value() );
    SW_EXPECT_TRUE( validateSingleStep( "<AdvanceGameTime hours=\"8784\"/>" ).has_value() );
    SW_EXPECT_TRUE( validateSingleStep( "<AdvanceGameTime toHour=\"10\"/>" ).has_value() );
    SW_EXPECT_FALSE( validateSingleStep( "<AdvanceGameTime hours=\"1e9\"/>" ).has_value() );
    SW_EXPECT_FALSE( validateSingleStep( "<AdvanceGameTime minutes=\"600000\"/>" ).has_value() );
    SW_EXPECT_FALSE( validateSingleStep( "<AdvanceGameTime hours=\"1\" minutes=\"1\"/>" ).has_value() ); // 정확히 하나
}
