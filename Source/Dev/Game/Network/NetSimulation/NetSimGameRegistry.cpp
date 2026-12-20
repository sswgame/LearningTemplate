#include "pch.h"

#include "Dev/Game/Network/NetSimulation/NetSimGameRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Game/Network/NetSimulation/NetSimHarness.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( NetSimGameEntry::getEntries, const NetSimGameEntry, "NetSimGameRegistry", RegistrationOrder::ByOrderThenName )
} // namespace sw
