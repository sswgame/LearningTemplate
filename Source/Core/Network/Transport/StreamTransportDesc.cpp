#include "pch.h"

#include "Core/Network/Transport/StreamTransportDesc.h"

namespace sw
{
    const utf8* toString( StreamCloseReason reason )
    {
        // 열거자 이름 그대로다(표 `StreamCloseReasonList.xxx` 한 벌). 범위 밖 값은 "Unknown" 이다.
        static constexpr const utf8* kArrName[] = {
#define SW_STREAM_CLOSE_REASON( Name ) #Name,
#include "Core/Network/Transport/StreamCloseReasonList.xxx"
#undef SW_STREAM_CLOSE_REASON
        };
        const size_t index = static_cast<size_t>( reason );
        return index < SW_COUNT_OF( kArrName ) ? kArrName[index] : "Unknown";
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
