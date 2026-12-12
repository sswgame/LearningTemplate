#include "pch.h"

#include "Foundation/Network/Transport/StreamTransportDesc.h"

namespace sw
{
    bool StreamTransportDesc::validate() const
    {
        const bool bReadCountsValid = _receiveChunkBytes >= 1 && _maxReadsPerEvent >= 1;
        if ( bReadCountsValid == false || _maxReadBytesPerEvent < _receiveChunkBytes )
        {
            SW_LOG_ERROR_ID( "StreamTransportDesc.InvalidReadBudget", "Stream transport read budget is invalid (_receiveChunkBytes %#, _maxReadsPerEvent %#, _maxReadBytesPerEvent %#) - _maxReadsPerEvent must be at least 1 and _maxReadBytesPerEvent at least _receiveChunkBytes",
                             _receiveChunkBytes, _maxReadsPerEvent, _maxReadBytesPerEvent );
            return false;
        }
        if ( _maxConnectionsPerRemote < 0 || _handshakeTimeoutSeconds < Duration::zero() )
        {
            SW_LOG_ERROR_ID( "StreamTransportDesc.InvalidAcceptLimit", "Stream transport accept limits are negative (_maxConnectionsPerRemote %#, _handshakeTimeoutSeconds %#) - 0 turns a limit off", _maxConnectionsPerRemote,
                             _handshakeTimeoutSeconds.toMilliseconds() );
            return false;
        }
        return true;
    }
} // namespace sw
