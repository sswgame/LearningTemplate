#include "pch.h"

#include "Dev/Engine/Network/Session/NetSimulationGameRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Network/Session/NetSimulationHarness.h"

namespace sw
{
    SW_DEFINE_REGISTRY( NetSimulationGameEntry::getEntries, RegistrationList<const NetSimulationGameEntry>, RegistrationOrder::ByOrderThenName )
} // namespace sw
