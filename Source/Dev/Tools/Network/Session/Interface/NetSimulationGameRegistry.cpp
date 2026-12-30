#include "pch.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

namespace sw
{
    SW_DEFINE_REGISTRY( NetSimulationGameEntry::getEntries, RegistrationList<const NetSimulationGameEntry>, RegistrationOrder::ByOrderThenName )
} // namespace sw
