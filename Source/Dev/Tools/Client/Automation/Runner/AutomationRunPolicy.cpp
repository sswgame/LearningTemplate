#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationRunPolicy.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"

#include "Engine/System/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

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
