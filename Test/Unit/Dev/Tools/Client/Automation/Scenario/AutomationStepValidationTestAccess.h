/**
 * @file AutomationStepValidationTestAccess.h
 * @brief 테스트가 `AutomationStepValidation` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationStepValidation.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AutomationStepValidationTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AutomationStepValidationTestAccess @brief `AutomationStepValidation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationStepValidationTestAccess
    {
        static constexpr const utf8* kFindUnresolvedDependency = "findUnresolvedDependency";

        static AutomationStepDependency findUnresolvedDependency( const AutomationStep& step, string& outName ) { return test::ReflectedMethod<AutomationStepDependency( const AutomationStep&, string& )>::callStatic<AutomationStepValidation>( kFindUnresolvedDependency, step, outName ); }

        static const utf8* getDependencyLabel( AutomationStepDependency dependency )
        {
            return AutomationStepDependencies{}.*dependency; // 멤버 기본값은 글 상수라 임시 값에서 읽어도 주소가 산다
        }
    };
} // namespace sw
