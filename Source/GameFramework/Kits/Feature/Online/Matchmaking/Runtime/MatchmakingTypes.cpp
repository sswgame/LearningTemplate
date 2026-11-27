#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"

#include "Core/Algorithm/VectorUtil.h"

#include "GameFramework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    bool isValidMatchModeID( string_view modeID )
    {
        return ServiceKeyUtil::isTokenText( modeID, MatchmakingLimit::kMaxIDSize, "_" );
    }

    bool PartySnapshot::hasMember( AccountID accountID ) const
    {
        return VectorUtil::contains( _listMemberID, accountID );
    }

    bool LobbySnapshot::hasMember( AccountID accountID ) const
    {
        return VectorUtil::containsBy<&LobbyMember::_accountID>( _listMember, accountID );
    }

    bool LobbySnapshot::isEveryoneReady() const
    {
        if ( _listMember.size() < 2 )
            return false;
        for ( size_t index = 1; index < _listMember.size(); ++index )
        {
            if ( _listMember[index]._bReady == SW_FALSE )
                return false;
        }
        return true;
    }

    int32 MatchTicket::computeAverageRating() const
    {
        if ( _listMember.empty() )
            return 0;
        int64 ratingSum = 0;
        for ( const MatchMember& member : _listMember )
        {
            ratingSum += member._rating;
        }
        return static_cast<int32>( ratingSum / static_cast<int64>( _listMember.size() ) );
    }
} // namespace sw
