#include "pch.h"

#include "DevTools/Client/Automation/Runner/AutomationRunPolicy.h"

#include "Engine/Automation/Scenario/AutomationStepRegistry.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Reflection/TypeInfo.h"

namespace sw
{
    expected<AutomationRunPolicy> AutomationRunPolicy::load()
    {
        expected<AutomationRunPolicy> policy = ConfigSubsystem::readConfig( kConfigFile );
        if ( policy.has_value() == false )
            return policy;
        expected<void> configured = AutomationBlocker::configureConditions( policy->_mapConditionThreshold );
        if ( configured.has_value() == false )
            return unexpected( configured.error() );
        return policy;
    }
} // namespace sw
