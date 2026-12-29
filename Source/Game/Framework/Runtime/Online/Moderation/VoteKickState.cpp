#include "pch.h"

#include "Game/Framework/Runtime/Online/Moderation/VoteKickState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    bool VoteKickState::cast( AccountID voterID, AccountID targetID, int32 eligibleCount, int32 minVoteCount )
    {
        VectorUtil::removeIf( _listVote, [voterID]( const KickVote& vote )
        { return vote._voterID == voterID; } );
        _listVote.push_back( KickVote{ voterID, targetID } );
        int32 voteCount = 0;
        for ( const KickVote& vote : _listVote )
        {
            voteCount += vote._targetID == targetID ? 1 : 0;
        }
        return voteCount >= MathUtil::max( eligibleCount / 2 + 1, MathUtil::max( minVoteCount, kMinVoteFloor ) );
    }

    void VoteKickState::removeVote( AccountID accountID )
    {
        VectorUtil::removeIf( _listVote, [accountID]( const KickVote& vote )
        { return vote._voterID == accountID || vote._targetID == accountID; } );
    }

    void VoteKickState::ban( AccountID accountID, int32 maxCount )
    {
        if ( isBanned( accountID ) )
            return;
        VectorUtil::pushKeepingLast( _listBannedID, accountID, maxCount );
    }

    bool VoteKickState::isBanned( AccountID accountID ) const
    {
        return VectorUtil::contains( _listBannedID, accountID );
    }
} // namespace sw
