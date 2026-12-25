#include "pch.h"

#include "Foundation/Network/Transport/StreamTransportDesc.h"

#include "Core/Container/SecretBuffer.h"

namespace sw
{
    void StreamLimit::releaseScratch( SecretBuffer& scratch )
    {
        if ( scratch.capacity() > static_cast<size_t>( kMaxRetainedScratchBytes ) )
            scratch = SecretBuffer{}; // 지운 뒤 블록을 놓는다(연결 수 × 가장 큰 메시지가 되지 않게)
        else
            scratch.secureZero(); // 다음 보내기까지 토큰을 들고 있지 않게. 용량은 다시 쓴다
    }

    void StreamLimit::releaseScratch( vector<uint8>& scratch )
    {
        scratch.clear();
        if ( scratch.capacity() > static_cast<size_t>( kMaxRetainedScratchBytes ) )
            scratch.shrink_to_fit(); // 빈 벡터는 블록을 놓는다
    }

    bool StreamTransportDesc::validate() const
    {
        const bool bReadCountsValid = _receiveChunkBytes >= 1 && _maxReadsPerEvent >= 1;
        if ( bReadCountsValid == false || _maxReadBytesPerEvent < _receiveChunkBytes )
        {
            SW_LOG_ERROR_ID( "StreamTransportDesc.InvalidReadBudget", "Stream transport read budget is invalid (_receiveChunkBytes %#, _maxReadsPerEvent %#, _maxReadBytesPerEvent %#) - _maxReadsPerEvent must be at least 1 and _maxReadBytesPerEvent at least _receiveChunkBytes",
                             _receiveChunkBytes, _maxReadsPerEvent, _maxReadBytesPerEvent );
            return false;
        }
        if ( _maxConnectionsPerRemote < 0 || _handshakeTimeout < Duration::zero() )
        {
            SW_LOG_ERROR_ID( "StreamTransportDesc.InvalidAcceptLimit", "Stream transport accept limits are negative (_maxConnectionsPerRemote %#, _handshakeTimeout %#) - 0 turns a limit off", _maxConnectionsPerRemote,
                             _handshakeTimeout.toMilliseconds() );
            return false;
        }
        // 나머지 칸도 본다 — 0 · 음수 상한은 수락 · 보내기 · 들고 있기를 조용히 막거나(0) 검사를 뒤집는다(음수). 0 이 "끈다" 인 칸(쉼 시한)만 0 을 받는다.
        const bool bCountsValid = _ioThreadCount >= 0 && _maxConnections >= 1 && _listenBacklog >= 1 && _maxHeldReceiveBytes >= 1;
        if ( bCountsValid == false )
        {
            SW_LOG_ERROR_ID( "StreamTransportDesc.InvalidCounts", "스트림 전송 설정의 수가 틀렸다(_ioThreadCount %#, _maxConnections %#, _listenBacklog %#, _maxHeldReceiveBytes %#) - 스레드 수는 0 이상, 나머지는 1 이상이어야 한다",
                             _ioThreadCount, _maxConnections, _listenBacklog, _maxHeldReceiveBytes );
            return false;
        }
        const bool bWatermarkOrdered = 0 <= _sendLowWatermarkBytes && _sendLowWatermarkBytes <= _sendHighWatermarkBytes;
        if ( bWatermarkOrdered == false || _sendHighWatermarkBytes > _maxQueuedSendBytes )
        {
            SW_LOG_ERROR_ID( "StreamTransportDesc.InvalidSendQueue", "스트림 전송 설정의 보낼 줄이 틀렸다(낮은 물금 %#, 높은 물금 %#, 상한 %#) - 0 <= 낮은 물금 <= 높은 물금 <= 상한이어야 한다",
                             _sendLowWatermarkBytes, _sendHighWatermarkBytes, _maxQueuedSendBytes );
            return false;
        }
        const bool bTimesValid = _idleTimeout >= Duration::zero() && _connectTimeout > Duration::zero() && _closeLinger >= Duration::zero() && _sendStallTimeout >= Duration::zero();
        if ( bTimesValid == false )
        {
            SW_LOG_ERROR_ID( "StreamTransportDesc.InvalidTimes", "스트림 전송 설정의 시간이 틀렸다(_idleTimeout %# ms, _connectTimeout %# ms, _closeLinger %# ms, _sendStallTimeout %# ms) - 연결 시한은 0 보다 커야 하고 나머지는 음수가 아니어야 한다",
                             _idleTimeout.toMilliseconds(), _connectTimeout.toMilliseconds(), _closeLinger.toMilliseconds(), _sendStallTimeout.toMilliseconds() );
            return false;
        }
        return true;
    }
} // namespace sw
