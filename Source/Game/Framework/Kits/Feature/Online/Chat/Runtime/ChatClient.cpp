#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatClient.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    ChatClient::ChatClient()
        : _messageConsumerLock{}
        , _messageBuffer{}
    {
    }

    void ChatClient::onPush( ChatMethod::Message, const ChatMessage& body )
    {
        ChatMessage message = body;
        _messageBuffer.push( std::move( message ) );
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( ChatClient );
} // namespace sw
