#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatProtocol.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    string ChatProtocol::makeChannelTopic( string_view channelID )
    {
        return ChatBus::kChannelTopic.makeTopic( channelID );
    }

} // namespace sw

namespace sw
{
    const OnlineProtocolEntry ChatProtocol::kOnlineEntry{ "Chat", ChatProtocol::Table{} };
} // namespace sw
