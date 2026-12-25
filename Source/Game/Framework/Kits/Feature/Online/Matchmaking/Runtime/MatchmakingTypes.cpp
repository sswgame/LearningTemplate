#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    bool MatchmakingLimit::isValidMatchModeID( string_view modeID )
    {
        return StringUtil::isTokenText( modeID, MatchmakingLimit::kMaxIDSize, "_" );
    }

    bool PartySnapshot::hasMember( AccountID accountID ) const
    {
        return VectorUtil::contains( _listMemberID, accountID );
    }

    bool LobbySnapshot::hasMember( AccountID accountID ) const
    {
        return VectorUtil::containsBy<&LobbyMember::_accountID>( _listMember, accountID );
    }

    bool LobbySnapshot::isBanned( AccountID accountID ) const
    {
        return _voteKickState.isBanned( accountID );
    }

    bool LobbySnapshot::removeMember( AccountID accountID )
    {
        if ( VectorUtil::removeSingleBy<&LobbyMember::_accountID>( _listMember, accountID ) == 0 )
            return false;
        _voteKickState.removeVote( accountID );
        return true;
    }

    bool LobbySnapshot::kickMember( AccountID accountID, int32 maxBanCount )
    {
        if ( removeMember( accountID ) == false )
            return false;
        _voteKickState.ban( accountID, maxBanCount );
        return true;
    }

    bool LobbySnapshot::castKickVote( AccountID voterID, AccountID targetID, int32 minVoteCount )
    {
        return _voteKickState.cast( voterID, targetID, static_cast<int32>( _listMember.size() ) - 1, minVoteCount );
    }

    bool LobbySnapshot::isEveryoneReady() const
    {
        if ( static_cast<int32>( _listMember.size() ) < _minStartMemberCount )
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
