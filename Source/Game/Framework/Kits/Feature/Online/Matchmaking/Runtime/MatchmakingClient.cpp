#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    MatchmakingClient::MatchmakingClient()
        : _partyBuffer{}
        , _inviteBuffer{}
        , _lobbyBuffer{}
        , _matchBuffer{}
    {
    }

    void MatchmakingClient::onPush( NetMessageKey<MatchmakingPartyPush>, const PartySnapshot& body )
    {
        _partyBuffer.push( body );
    }

    void MatchmakingClient::onPush( NetMessageKey<MatchmakingPartyInvitePush>, const PartyInvite& body )
    {
        _inviteBuffer.push( body );
    }

    void MatchmakingClient::onPush( NetMessageKey<MatchmakingLobbyPush>, const LobbySnapshot& body )
    {
        _lobbyBuffer.push( body );
    }

    void MatchmakingClient::onPush( NetMessageKey<MatchmakingMatchPush>, const MatchAssignment& body )
    {
        _matchBuffer.push( body );
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( MatchmakingClient );
} // namespace sw
