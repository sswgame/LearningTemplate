#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( OnlineClientFactory::getEntries, const OnlineClientFactory, "Online client", RegistrationOrder::ByOrderThenName, true )
} // namespace sw
