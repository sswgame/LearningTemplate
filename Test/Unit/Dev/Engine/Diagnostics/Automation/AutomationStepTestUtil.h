/**
 * @file AutomationStepTestUtil.h
 * @brief 단계 속성 검사 테스트가 같이 쓰는 도우미입니다. 단계 하나뿐인 시나리오 글을 읽어 그 단계를 등록된 검사 함수에 넣는다(실행기의 시작 검사와 같은 길).
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Registry/RegistrationList.h" // `AutomationStepRegistry::find` 를 인라인으로 부른다 — 목록 본문은 부르는 쪽이 읽는다(NamedEntryRegistry.h)
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"

namespace sw
{
    /** @struct AutomationStepTestUtil @brief 파일 머리말 참고. */
    struct AutomationStepTestUtil
    {
        /** @brief @p stepXML 한 줄을 시나리오로 읽어 등록된 검사 함수의 결과를 냅니다. 검사 함수가 없는 단계는 `NotFound` 입니다. */
        [[nodiscard]] static expected<void> validateSingleStep( string_view stepXML )
        {
            AutomationScenario                        scenario;
            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( "<Scenario name=\"test.steps\">%#<Pass/></Scenario>", stepXML );
            const expected<void> parsed = scenario.parse( text.view(), "test.scenario.xml" );
            if ( parsed.has_value() == false )
                return parsed;
            const AutomationStep&                   step          = scenario.getSteps().front();
            const AutomationStepRegistration* const pRegistration = AutomationStepRegistry::find( step._kind );
            if ( pRegistration == nullptr || pRegistration->_pValidate == nullptr )
                return unexpected( Error{ ErrorKind::NotFound, "no registered step validator", step._kind } );
            return pRegistration->_pValidate( step );
        }
    };
} // namespace sw
