#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    bool isValidMatchModeID( string_view modeID )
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
        return VectorUtil::contains( _listBannedID, accountID );
    }

    bool LobbySnapshot::removeMember( AccountID accountID )
    {
        if ( VectorUtil::removeSingleBy<&LobbyMember::_accountID>( _listMember, accountID ) == 0 )
            return false;
        VectorUtil::removeIf( _listKickVote, [accountID]( const LobbyKickVote& vote )
        { return vote._voterID == accountID || vote._targetID == accountID; } );
        return true;
    }

    bool LobbySnapshot::kickMember( AccountID accountID )
    {
        if ( removeMember( accountID ) == false )
            return false;
        if ( static_cast<int32>( _listBannedID.size() ) >= PartyLobbyLimit::kMaxLobbyBan )
            _listBannedID.erase( _listBannedID.begin() );
        _listBannedID.push_back( accountID );
        return true;
    }

    bool LobbySnapshot::castKickVote( AccountID voterID, AccountID targetID )
    {
        VectorUtil::removeIf( _listKickVote, [voterID]( const LobbyKickVote& vote )
        { return vote._voterID == voterID; } );
        _listKickVote.push_back( LobbyKickVote{ voterID, targetID } );
        int32 voteCount = 0;
        for ( const LobbyKickVote& vote : _listKickVote )
        {
            voteCount += vote._targetID == targetID ? 1 : 0;
        }
        const int32 majority = static_cast<int32>( _listMember.size() - 1 ) / 2 + 1;
        return voteCount >= MathUtil::max( majority, PartyLobbyLimit::kMinKickVote );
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
