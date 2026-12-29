/**
 * @file AutomationPerBackendTestAccess.h
 * @brief 테스트가 `AutomationPerBackend` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/Duration.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationPerBackend.h"

#if defined( SW_SHIPPING )
    #error "AutomationPerBackendTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AutomationPerBackendTestAccess @brief `AutomationPerBackend` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationPerBackendTestAccess
    {
        static vector<string>          assignScenarios( const AutomationPerBackendParams& params, const AutomationScenarioTable& table ) { return AutomationPerBackend::assignScenarios( params, table ); }
        static AutomationScenarioTable loadScenarios( string_view scenarioList, const AutomationLoadRequest& loadRequest = {} ) { return AutomationPerBackend::loadScenarios( scenarioList, loadRequest ); }
        static vector<string>          makeLaunchArguments( string_view scenarioList, const AutomationScenarioTable& table, const vector<string>& listGivenArgument ) { return AutomationPerBackend::makeLaunchArguments( scenarioList, table, listGivenArgument ); }
        static Duration                computeProcessKillTimeout( string_view scenarioList, const AutomationScenarioTable& table ) { return AutomationPerBackend::computeProcessKillTimeout( scenarioList, table ); }
        static vector<string>          foldFailures( const vector<AutomationStageFailure>& listStageFailure ) { return AutomationPerBackend::foldFailures( listStageFailure ); }
        static string                  makeResultLine( int32 exitCode, uint32 stageCount, uint32 failedCount, uint32 notRunCount ) { return AutomationPerBackend::makeResultLine( exitCode, stageCount, failedCount, notRunCount ); }
    };
} // namespace sw
