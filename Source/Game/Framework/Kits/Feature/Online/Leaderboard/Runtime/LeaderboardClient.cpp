#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    LeaderboardClient::LeaderboardClient()
        : _unlockBuffer{}
    {
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( LeaderboardClient );
} // namespace sw
