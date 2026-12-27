#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatClient.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    ChatClient::ChatClient()
        : _messageBuffer{}
    {
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( ChatClient );
} // namespace sw
