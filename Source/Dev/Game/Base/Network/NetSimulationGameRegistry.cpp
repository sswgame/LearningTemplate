#include "pch.h"

#include "Dev/Game/Base/Network/NetSimulationGameRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Game/Base/Network/NetSimulationHarness.h"

namespace sw
{
    SW_DEFINE_REGISTRY( NetSimulationGameEntry::getEntries, RegistrationList<const NetSimulationGameEntry>, RegistrationOrder::ByOrderThenName )
} // namespace sw
