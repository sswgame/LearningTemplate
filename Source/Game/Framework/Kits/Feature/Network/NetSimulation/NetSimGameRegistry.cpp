#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetSimulation/NetSimGameRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Network/NetSimulation/NetSimHarness.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( NetSimGameEntry::getEntries, const NetSimGameEntry, "NetSimGameRegistry", RegistrationOrder::ByOrderThenName, true )
} // namespace sw
