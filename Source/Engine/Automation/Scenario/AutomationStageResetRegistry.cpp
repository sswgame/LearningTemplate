#include "pch.h"

#include "Engine/Automation/Scenario/AutomationStageResetRegistry.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AutomationStageResetRegistration::getEntries, const AutomationStageResetRegistration, "AutomationStageResetRegistry", RegistrationOrder::Insertion, true )

    uint32 AutomationStageResetRegistry::resetAll()
    {
        const RegistrationList<const AutomationStageResetRegistration>& registrations = AutomationStageResetRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            const AutomationStageResetRegistration* pRegistration = registrations.getAt( index );
            SW_LOG_INFO_ID( "AutomationStageReset.StageReset", "[Scenario] stage reset: %#", pRegistration->_pName );
            pRegistration->_pFunction();
        }
        return registrations.getCount();
    }
} // namespace sw
