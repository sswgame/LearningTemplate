#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardTypes.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    bool LeaderboardNameRule::isValidID( string_view id )
    {
        return StringUtil::isTokenText( id, LeaderboardLimit::kMaxIDSize, "_" );
    }
} // namespace sw
