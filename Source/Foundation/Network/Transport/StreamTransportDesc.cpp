#include "pch.h"

#include "Foundation/Network/Transport/StreamTransportDesc.h"

namespace sw
{
    const utf8* toString( StreamCloseReason reason )
    {
        // 로그 철자는 열거자 이름 그대로다. default 가 없어 빠진 열거자는 -Werror=switch 가 잡는다. 범위 밖 값은 "Unknown" 이다.
        switch ( reason )
        {
            case StreamCloseReason::None:
                return "None";
            case StreamCloseReason::LocalClose:
                return "LocalClose";
            case StreamCloseReason::RemoteClose:
                return "RemoteClose";
            case StreamCloseReason::Reset:
                return "Reset";
            case StreamCloseReason::IdleTimeout:
                return "IdleTimeout";
            case StreamCloseReason::ConnectFailed:
                return "ConnectFailed";
            case StreamCloseReason::ProtocolError:
                return "ProtocolError";
            case StreamCloseReason::SendQueueOverflow:
                return "SendQueueOverflow";
            case StreamCloseReason::SecurityFailure:
                return "SecurityFailure";
            case StreamCloseReason::Shutdown:
                return "Shutdown";
            case StreamCloseReason::HandshakeTimeout:
                return "HandshakeTimeout";
        }
        return "Unknown";
    }

    bool StreamTransportDesc::validate() const
    {
        if ( _receiveChunkBytes < 1 || _maxReadsPerEvent < 1 || _maxReadBytesPerEvent < _receiveChunkBytes )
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
