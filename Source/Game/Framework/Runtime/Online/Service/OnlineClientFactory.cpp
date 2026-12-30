#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( OnlineClientFactory::getEntries, RegistrationList<const OnlineClientFactory>, RegistrationOrder::ByOrderThenName )
} // namespace sw
