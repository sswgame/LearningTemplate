#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardTypes.h"

#include "GameFramework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    bool LeaderboardNameRule::isValidID( string_view id )
    {
        return ServiceKeyUtil::isTokenText( id, LeaderboardLimit::kMaxIDSize, "_" );
    }
} // namespace sw
