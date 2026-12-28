#include "pch.h"

#include "Dev/Game/Base/Network/NetSimulationGameRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Game/Base/Network/NetSimulationHarness.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( NetSimulationGameEntry::getEntries, const NetSimulationGameEntry, "NetSimulationGameRegistry", RegistrationOrder::ByOrderThenName )
} // namespace sw
