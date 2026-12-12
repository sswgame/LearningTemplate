#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    struct AutomationRunnerStepsTestUtil
    {
        /** @brief 단계 하나뿐인 시나리오 글을 읽어 그 단계를 등록된 검사 함수에 넣습니다(실행기의 시작 검사와 같은 길). */
        static expected<void> validateSingleStep( string_view stepXML )
        {
            AutomationScenario                        scenario;
            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( "<Scenario name=\"test.runnersteps\">%#<Pass/></Scenario>", stepXML );
            const auto parsed = scenario.parse( text.view(), "test.scenario.xml" );
            if ( parsed.has_value() == false )
                return parsed;
            const AutomationStep&                   step          = scenario.getSteps().front();
            const AutomationStepRegistration* const pRegistration = AutomationStepRegistry::find( step._kind );
            if ( pRegistration == nullptr || pRegistration->_pValidate == nullptr )
                return sw::unexpected( Error{ ErrorKind::NotFound, "no registered step validator", step._kind } );
            return pRegistration->_pValidate( step );
        }
    };
} // namespace

// 값이 하나도 없는 sequence 는 거칠 값이 없어 실행에서 늘 통과했다. 읽기에서 져야 한다.
SW_TEST_CASE( AutomationRunnerStepsTest, ExpectVisitedRejectsAnEmptySequence )
{
    using Util = AutomationRunnerStepsTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\"a, b\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" is=\"a\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\"\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\" , \"/>" ).has_value() );
}
