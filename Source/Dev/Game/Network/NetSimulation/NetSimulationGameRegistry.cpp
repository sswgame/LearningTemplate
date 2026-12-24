#include "pch.h"

#include "Dev/Game/Network/NetSimulation/NetSimulationGameRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Game/Network/NetSimulation/NetSimulationHarness.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( NetSimulationGameEntry::getEntries, const NetSimulationGameEntry, "NetSimulationGameRegistry", RegistrationOrder::ByOrderThenName )
} // namespace sw
