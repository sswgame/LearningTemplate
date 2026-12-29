/**
 * @file AutomationTestParamsTestAccess.h
 * @brief 테스트가 `AutomationTestParams` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"

#if defined( SW_SHIPPING )
    #error "AutomationTestParamsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AutomationTestParamsTestAccess @brief `AutomationTestParams` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationTestParamsTestAccess
    {
        static string makeLaunchArguments( const AutomationTestParams& self )
        {
            StringBuilder<constant::buffer::kMax256> arguments;
            for ( const NamedText& variable : self._listLaunchVariable )
            {
                arguments.appendFormat( "%#%#=%#", arguments.size() == 0 ? "-" : " -", variable._name, variable._value );
            }
            return arguments.toString();
        }
    };
} // namespace sw
