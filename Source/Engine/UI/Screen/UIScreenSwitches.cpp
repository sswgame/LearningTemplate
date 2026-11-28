#include "pch.h"

#include "Engine/UI/Screen/UIScreenSwitches.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( UIScreenSwitchRegistration::getEntries, const UIScreenSwitchRegistration, "UIScreenSwitchRegistry", RegistrationOrder::ByOrderThenName, true )
} // namespace sw
