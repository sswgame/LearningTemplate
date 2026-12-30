#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeRequestTracker.h"

#include "Core/Log/Logger.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    TradeRequestTracker::TradeRequestTracker()
        : _listReply{}
        , _listUpdate{}
        , _lastRefusal{ TradeResult::Ok }
        , _refusedCount{ 0 }
        , _settledCount{ 0 }
    {
    }

    void TradeRequestTracker::update( TradeClient& client )
    {
        _listReply.clear();
        _listUpdate.clear();
        (void)client.pollReplies( _listReply );
        (void)client.pollUpdates( _listUpdate );
        for ( const TradeClientReply& reply : _listReply )
        {
            if ( reply._errorCode == OnlineError::kOk && reply._result == TradeResult::Ok )
                continue;
            ++_refusedCount;
            _lastRefusal = TradeServiceResult::fromReply( reply._errorCode, reply._result );
            SW_LOG_INFO_ID( "TradeRequestTracker.Refused", "trade call refused (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._result ) );
        }
        for ( const TradeClientUpdate& update : _listUpdate )
        {
            SW_LOG_INFO_ID( "TradeRequestTracker.Changed", "trade %# is %#", update._snapshot._tradeID, EnumNameCache::getEnumName( update._snapshot._state ) );
            if ( update._snapshot._state == TradeState::Settled )
                ++_settledCount;
        }
    }
} // namespace sw
