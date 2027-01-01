#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialCounts.h"

namespace sw
{
    namespace
    {
        struct SocialCountsInternal
        {
            static SocialLinkDecision makeResult( SocialServiceResult result )
            {
                SocialLinkDecision decision;
                decision._result = result;
                return decision;
            }

            /** @brief 받은 신청을 받아 친구가 되는 결정입니다. 수락과 서로 신청이 해당하며 친구 상한을 확인합니다. */
            static SocialLinkDecision makeFriends( const SocialLinkSettings& policy, const SocialCounts& selfCounts, const SocialCounts& otherCounts )
            {
                if ( selfCounts._friendCount >= policy._maxFriend || otherCounts._friendCount >= policy._maxFriend )
                    return makeResult( SocialResult::FriendLimit );
                SocialLinkDecision decision;
                decision._bWrite                    = SW_TRUE;
                decision._newSelfState              = SocialLinkState::Friend;
                decision._newOtherState             = SocialLinkState::Friend;
                decision._selfDelta._friendCount    = 1;
                decision._selfDelta._incomingCount  = -1;
                decision._otherDelta._friendCount   = 1;
                decision._otherDelta._outgoingCount = -1;
                decision._bNotifyBothAdded          = SW_TRUE;
                return decision;
            }

            /** @brief 지금 두 줄을 지울 때의 개수 변화를 더합니다. */
            static void subtractExisting( SocialLinkState selfState, SocialLinkDecision& inoutDecision )
            {
                if ( selfState == SocialLinkState::Friend )
                {
                    inoutDecision._selfDelta._friendCount -= 1;
                    inoutDecision._otherDelta._friendCount -= 1;
                }
                else if ( selfState == SocialLinkState::Outgoing )
                {
                    inoutDecision._selfDelta._outgoingCount -= 1;
                    inoutDecision._otherDelta._incomingCount -= 1;
                }
                else if ( selfState == SocialLinkState::Incoming )
                {
                    inoutDecision._selfDelta._incomingCount -= 1;
                    inoutDecision._otherDelta._outgoingCount -= 1;
                }
            }

            static SocialLinkDecision decideRequest( const SocialLinkSettings& policy, SocialLinkState selfState, SocialLinkState otherState, const SocialCounts& selfCounts,
                                                     const SocialCounts& otherCounts )
            {
                const AccountContactState contact = AccountContact::decide( SocialCounts::toBlockState( selfState ), SocialCounts::toBlockState( otherState ) );
                if ( contact == AccountContactState::BlockedBySelf )
                    return makeResult( SocialResult::YouBlocked );
                if ( contact == AccountContactState::BlockedByPeer )
                    return makeResult( SocialResult::Ok ); // 나를 막은 사람이다. 아무것도 하지 않고 성공한 것처럼 처리한다
                if ( selfState == SocialLinkState::Friend )
                    return makeResult( SocialResult::AlreadyFriend );
                if ( selfState == SocialLinkState::Outgoing )
                    return makeResult( SocialResult::AlreadyRequested );
                if ( selfState == SocialLinkState::Incoming )
                    return makeFriends( policy, selfCounts, otherCounts ); // 서로 신청했으므로 바로 친구가 된다
                const bool bPendingFull = selfCounts._outgoingCount >= policy._maxOutgoing || otherCounts._incomingCount >= policy._maxIncoming;
                if ( bPendingFull )
                    return makeResult( SocialResult::PendingLimit );
                SocialLinkDecision decision;
                decision._bWrite                    = SW_TRUE;
                decision._newSelfState              = SocialLinkState::Outgoing;
                decision._newOtherState             = SocialLinkState::Incoming;
                decision._selfDelta._outgoingCount  = 1;
                decision._otherDelta._incomingCount = 1;
                decision._bNotifyOtherRequested     = SW_TRUE;
                return decision;
            }

            static SocialLinkDecision decideRemove( SocialLinkOperation operation, SocialLinkState selfState )
            {
                const bool bDeclinable = selfState == SocialLinkState::Incoming;
                const bool bRemovable  = selfState == SocialLinkState::Friend || selfState == SocialLinkState::Outgoing || selfState == SocialLinkState::Incoming;
                if ( ( operation == SocialLinkOperation::Decline ? bDeclinable : bRemovable ) == false )
                    return makeResult( SocialServiceResult::fail( OnlineError::kNotFound ) );
                SocialLinkDecision decision;
                decision._bWrite              = SW_TRUE;
                decision._bNotifyOtherRemoved = selfState == SocialLinkState::Friend ? SW_TRUE : SW_FALSE;
                subtractExisting( selfState, decision );
                return decision;
            }

            static SocialLinkDecision decideBlock( const SocialLinkSettings& policy, SocialLinkState selfState, SocialLinkState otherState, const SocialCounts& selfCounts )
            {
                if ( selfState == SocialLinkState::Blocked )
                    return makeResult( SocialResult::Ok );
                if ( selfCounts._blockedCount >= policy._maxBlocked )
                    return makeResult( SocialResult::BlockLimit );
                SocialLinkDecision decision;
                decision._bWrite                  = SW_TRUE;
                decision._newSelfState            = SocialLinkState::Blocked;
                decision._newOtherState           = otherState == SocialLinkState::Blocked ? SocialLinkState::Blocked : SocialLinkState::None; // 서로 막은 상태는 그대로 둔다
                decision._selfDelta._blockedCount = 1;
                decision._bNotifyOtherRemoved     = selfState == SocialLinkState::Friend ? SW_TRUE : SW_FALSE;
                subtractExisting( selfState, decision );
                return decision;
            }

            static SocialLinkDecision decideUnblock( SocialLinkState selfState, SocialLinkState otherState )
            {
                if ( selfState != SocialLinkState::Blocked )
                    return makeResult( SocialServiceResult::fail( OnlineError::kNotFound ) );
                SocialLinkDecision decision;
                decision._bWrite                  = SW_TRUE;
                decision._newSelfState            = SocialLinkState::None;
                decision._newOtherState           = otherState; // 상대 줄은 손대지 않는다. 상대가 나를 막았으면 그대로 둔다
                decision._selfDelta._blockedCount = -1;
                return decision;
            }
        };
    } // namespace

    SocialLinkDecision SocialCounts::decide( const SocialLinkSettings& policy, SocialLinkOperation operation, SocialLinkState selfState, SocialLinkState otherState,
                                             const SocialCounts& selfCounts, const SocialCounts& otherCounts )
    {
        using Internal = SocialCountsInternal;
        switch ( operation )
        {
            case SocialLinkOperation::Request:
                return Internal::decideRequest( policy, selfState, otherState, selfCounts, otherCounts );
            case SocialLinkOperation::Accept:
                return selfState == SocialLinkState::Incoming ? Internal::makeFriends( policy, selfCounts, otherCounts ) : Internal::makeResult( SocialServiceResult::fail( OnlineError::kNotFound ) );
            case SocialLinkOperation::Decline:
            case SocialLinkOperation::Remove:
                return Internal::decideRemove( operation, selfState );
            case SocialLinkOperation::Block:
                return Internal::decideBlock( policy, selfState, otherState, selfCounts );
            case SocialLinkOperation::Unblock:
                return Internal::decideUnblock( selfState, otherState );
        }
        return Internal::makeResult( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
    }
} // namespace sw
