#include "pch.h"

#include "Game/Samples/Hub/MatchNet/HubMatchNetSession.h"

#include "Core/Log/Logger.h"

namespace sw
{
    void HubMatchNetMessage::reportPeerLeft( int32 connectionID )
    {
        SW_LOG_INFO_ID( "HubMatchNet.PeerLeft", "[HubMatchNet] connection %# left the match world", connectionID );
    }

    int32 HubRemoteSeatTable::assign( int32 connectionID, int32 seatCount )
    {
        const int32 assigned = getSeat( connectionID );
        if ( assigned != constant::invalid_index::kInt32 )
            return assigned;
        for ( int32 seat = 1; seat < seatCount; ++seat )
        {
            if ( isSeated( seat ) )
                continue;
            _listSeat.push_back( RemoteSeat{ connectionID, seat } );
            SW_LOG_INFO_ID( "HubMatchNet.Seated", "[HubMatchNet] connection %# takes seat %#", connectionID, seat );
            return seat;
        }
        return constant::invalid_index::kInt32;
    }

    int32 HubRemoteSeatTable::getSeat( int32 connectionID ) const
    {
        const RemoteSeat* const pSeat = VectorUtil::findBy<&RemoteSeat::_connection>( _listSeat, connectionID );
        return pSeat != nullptr ? pSeat->_seat : constant::invalid_index::kInt32;
    }
} // namespace sw
