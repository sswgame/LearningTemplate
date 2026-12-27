#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchSanctionSource.h"

#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"

namespace sw
{
    void MatchSanctionSource::shutdown()
    {
        _store.flushUntilIdle();
        _store.linkStore( nullptr );
    }

    void MatchSanctionSource::requestMatchBan( uint64 checkTag, const vector<AccountID>& listAccount, UnixMilliseconds now, const ReadDelegate& onRead )
    {
        if ( _store.hasStore() == false )
        {
            onRead( checkTag, MatchmakingServiceResult::fail( OnlineError::kUnavailable ) );
            return;
        }
        _store.submit( [listAccount, now]( IServiceStoreConnection& connection ) -> MatchmakingServiceResult
        {
            for ( const AccountID accountID : listAccount )
            {
                ServiceSanctionState state;
                if ( ServiceSanctionStore::readState( connection, accountID, state ) != ServiceStoreResult::Ok )
                    return MatchmakingServiceResult::fail( OnlineError::kUnavailable );
                if ( ServiceSanctionStore::isActive( state, ServiceSanctionType::MatchBan, now ) )
                    return MatchmakingResult::MatchBanned;
            }
            return MatchmakingResult::Ok;
        }, [checkTag, onRead]( const MatchmakingServiceResult& result )
        { onRead( checkTag, result ); } );
    }
} // namespace sw
