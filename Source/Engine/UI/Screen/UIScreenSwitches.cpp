#include "pch.h"

#include "Engine/UI/Screen/UIScreenSwitches.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( UIScreenSwitchRegistration::getEntries, build::PresentInDev<const UIScreenSwitchRegistration>, "UIScreenSwitchRegistry", RegistrationOrder::ByOrderThenName )

    UIScreenHandle UIScreenSwitches::syncBoolSwitch( UISubsystem& uiSystem, UIScreenHandle current, bool bWanted, UIScreenHandle ( *pOpen )( UISubsystem& uiSystem ) )
    {
        UIScreen* const pCurrent = uiSystem.getScreenStack().findScreen( current );
        const bool      bOpen    = pCurrent != nullptr;
        if ( bWanted == bOpen )
            return current;
        if ( bOpen )
        {
            pCurrent->close();
            return kInvalidUIScreenHandle;
        }
        const UIScreenHandle screen = pOpen( uiSystem );
        if ( screen != kInvalidUIScreenHandle )
            uiSystem.setInputMode( UIInputMode::Navigation );
        return screen;
    }
} // namespace sw
