#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/StashRequestTracker.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

namespace sw
{
    StashRequestTracker::StashRequestTracker()
        : _doneCount{ 0 }
        , _refusedCount{ 0 }
    {
    }

    void StashRequestTracker::requestStash( OnlineSessionSubsystem& session )
    {
        (void)session.get<EconomyClient>().call<EconomyGetStashMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &StashRequestTracker::onReply, this ) );
    }

    void StashRequestTracker::requestMove( OnlineSessionSubsystem& session, const LedgerAssetAmount& asset, bool bDeposit )
    {
        const EconomyStashMoveRequest request{ asset._assetID, asset._amount };
        if ( bDeposit )
            (void)session.get<EconomyClient>().call<EconomyStashDepositMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &StashRequestTracker::onReply, this ) );
        else
            (void)session.get<EconomyClient>().call<EconomyStashWithdrawMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &StashRequestTracker::onReply, this ) );
    }

    void StashRequestTracker::requestExpand( OnlineSessionSubsystem& session )
    {
        (void)session.get<EconomyClient>().call<EconomyStashExpandMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &StashRequestTracker::onReply, this ) );
    }

    void StashRequestTracker::onReply( const OnlineResult<EconomyStashReply>& result )
    {
        if ( result.isOk() )
        {
            ++_doneCount;
            return;
        }
        ++_refusedCount;
        SW_LOG_INFO_ID( "StashRequestTracker.Refused", "stash request refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }
} // namespace sw
