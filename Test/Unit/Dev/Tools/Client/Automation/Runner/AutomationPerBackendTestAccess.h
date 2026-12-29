/**
 * @file AutomationPerBackendTestAccess.h
 * @brief 테스트가 `AutomationPerBackend` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/Duration.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationPerBackend.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AutomationPerBackendTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AutomationPerBackendTestAccess @brief `AutomationPerBackend` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationPerBackendTestAccess
    {
        static constexpr const utf8* kAssignScenarios = "assignScenarios";
        static constexpr const utf8* kLoadScenarios = "loadScenarios";
        static constexpr const utf8* kMakeLaunchArguments = "makeLaunchArguments";
        static constexpr const utf8* kComputeProcessKillTimeout = "computeProcessKillTimeout";
        static constexpr const utf8* kFoldFailures = "foldFailures";
        static constexpr const utf8* kMakeResultLine = "makeResultLine";

        static vector<string>          assignScenarios( const AutomationPerBackendParams& params, const AutomationScenarioTable& table ) { return test::ReflectedMethod<vector<string>( const AutomationPerBackendParams&, const AutomationScenarioTable& )>::callStatic<AutomationPerBackend>( kAssignScenarios, params, table ); }
        static AutomationScenarioTable loadScenarios( string_view scenarioList, const AutomationLoadRequest& loadRequest = {} ) { return test::ReflectedMethod<AutomationScenarioTable( string_view, const AutomationLoadRequest& )>::callStatic<AutomationPerBackend>( kLoadScenarios, scenarioList, loadRequest ); }
        static vector<string>          makeLaunchArguments( string_view scenarioList, const AutomationScenarioTable& table, const vector<string>& listGivenArgument ) { return test::ReflectedMethod<vector<string>( string_view, const AutomationScenarioTable&, const vector<string>& )>::callStatic<AutomationPerBackend>( kMakeLaunchArguments, scenarioList, table, listGivenArgument ); }
        static Duration                computeProcessKillTimeout( string_view scenarioList, const AutomationScenarioTable& table ) { return test::ReflectedMethod<Duration( string_view, const AutomationScenarioTable& )>::callStatic<AutomationPerBackend>( kComputeProcessKillTimeout, scenarioList, table ); }
        static vector<string>          foldFailures( const vector<AutomationStageFailure>& listStageFailure ) { return test::ReflectedMethod<vector<string>( const vector<AutomationStageFailure>& )>::callStatic<AutomationPerBackend>( kFoldFailures, listStageFailure ); }
        static string                  makeResultLine( int32 exitCode, uint32 stageCount, uint32 failedCount, uint32 notRunCount ) { return test::ReflectedMethod<string( int32, uint32, uint32, uint32 )>::callStatic<AutomationPerBackend>( kMakeResultLine, exitCode, stageCount, failedCount, notRunCount ); }
    };
} // namespace sw
