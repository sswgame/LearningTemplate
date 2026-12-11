#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( OnlineClientFactory::getEntries, const OnlineClientFactory, "Online client", RegistrationOrder::ByOrderThenName, true )
} // namespace sw
