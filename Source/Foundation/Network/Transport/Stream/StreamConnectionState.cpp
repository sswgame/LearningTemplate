#include "pch.h"

#include "Foundation/Network/Transport/Stream/StreamConnectionState.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct StreamConnectionStateInternal
        {
            static constexpr size_t kMaxFreeBuffers = 4;
        };
    } // namespace

    StreamSendQueue::StreamSendQueue()
        : _listChunk{}
        , _listFreeBuffer{}
        , _lastProgress{}
        , _stallTimeout{ Duration::zero() }
        , _queuedBytes{ 0 }
        , _highWatermarkBytes{ 256 * 1024 }
        , _lowWatermarkBytes{ 64 * 1024 }
        , _maxQueuedBytes{ StreamLimit::kDefaultMaxQueuedSendBytes }
        , _bAboveHighWatermark{ SW_FALSE }
        , _bIdleSinceSweep{ SW_FALSE }
    {
    }

    void StreamSendQueue::configure( int32 highWatermarkBytes, int32 lowWatermarkBytes, int32 maxQueuedBytes, Duration stallTimeout )
    {
        _highWatermarkBytes = highWatermarkBytes;
        _lowWatermarkBytes  = lowWatermarkBytes < highWatermarkBytes ? lowWatermarkBytes : highWatermarkBytes / 2;
        _maxQueuedBytes     = MathUtil::max( maxQueuedBytes, highWatermarkBytes );
        _stallTimeout       = stallTimeout;
    }

    StreamSendResult StreamSendQueue::append( const uint8* pData, int32 size )
    {
        if ( size <= 0 )
            return _bAboveHighWatermark == SW_TRUE ? StreamSendResult::QueuedAboveHighWatermark : StreamSendResult::Queued;
        if ( static_cast<int64>( _queuedBytes ) + size > _maxQueuedBytes )
            return StreamSendResult::QueueFull;
        if ( _queuedBytes == 0 )
            _lastProgress = MonotonicClock::now(); // 멈춤은 빈 줄에 처음 쌓은 때부터 잰다
        _bIdleSinceSweep = SW_FALSE;
        int32 remaining  = size;
        while ( remaining > 0 )
        {
            if ( _listChunk.empty() || static_cast<int32>( _listChunk.back()._bytes.size() ) >= kChunkBytes )
            {
                Chunk chunk;
                if ( _listFreeBuffer.empty() == false )
                {
                    chunk._bytes = std::move( _listFreeBuffer.back() ); // 돌려놓을 때 지웠다
                    _listFreeBuffer.pop_back();
                }
                else
                {
                    chunk._bytes.reserve( static_cast<size_t>( kChunkBytes ) );
                }
                _listChunk.push_back( std::move( chunk ) );
            }
            SecretBuffer& bytes = _listChunk.back()._bytes;
            const int32   room  = kChunkBytes - static_cast<int32>( bytes.size() );
            const int32   take  = MathUtil::min( remaining, room );
            bytes.append( pData + ( size - remaining ), static_cast<size_t>( take ) );
            remaining -= take;
        }
        _queuedBytes += size;
        if ( _queuedBytes > _highWatermarkBytes )
            _bAboveHighWatermark = SW_TRUE;
        return _bAboveHighWatermark == SW_TRUE ? StreamSendResult::QueuedAboveHighWatermark : StreamSendResult::Queued;
    }

    int32 StreamSendQueue::collectSpans( StreamSendSpan* pOutSpan, int32 maxSpanCount, int32 maxBytes ) const
    {
        int32 spanCount = 0;
        int32 byteCount = 0;
        for ( const Chunk& chunk : _listChunk )
        {
            if ( spanCount >= maxSpanCount || byteCount >= maxBytes )
                break;
            const int32 available = static_cast<int32>( chunk._bytes.size() ) - chunk._readOffset;
            if ( available <= 0 )
                continue;
            const int32 take      = MathUtil::min<int32>( available, maxBytes - byteCount );
            pOutSpan[spanCount++] = StreamSendSpan{ chunk._bytes.data() + chunk._readOffset, take };
            byteCount += take;
        }
        return spanCount;
    }

    bool StreamSendQueue::consume( int32 byteCount )
    {
        int32 remaining = MathUtil::min<int32>( byteCount, _queuedBytes );
        if ( remaining > 0 )
            _lastProgress = MonotonicClock::now(); // 바이트가 나갔다 — 멈춤을 다시 잰다
        _queuedBytes -= remaining;
        while ( remaining > 0 && _listChunk.empty() == false )
        {
            Chunk&      front     = _listChunk.front();
            const int32 available = static_cast<int32>( front._bytes.size() ) - front._readOffset;
            const int32 take      = MathUtil::min( remaining, available );
            front._readOffset += take;
            remaining -= take;
            if ( front._readOffset >= static_cast<int32>( front._bytes.size() ) )
            {
                if ( _listFreeBuffer.size() < StreamConnectionStateInternal::kMaxFreeBuffers )
                {
                    front._bytes.secureZero(); // 쓴 바이트만 지우고 용량은 다음 덩이가 쓴다
                    _listFreeBuffer.push_back( std::move( front._bytes ) );
                }
                _listChunk.pop_front(); // 돌려놓지 못한 덩이는 사라지며 지운다
            }
        }
        if ( _bAboveHighWatermark == SW_TRUE && _queuedBytes <= _lowWatermarkBytes )
        {
            _bAboveHighWatermark = SW_FALSE;
            return true;
        }
        return false;
    }

    void StreamSendQueue::clear()
    {
        _listChunk.clear();
        _queuedBytes         = 0;
        _bAboveHighWatermark = SW_FALSE;
    }

    bool StreamSendQueue::isStalled( MonotonicNanoseconds now ) const
    {
        const bool bTimed = _stallTimeout > Duration::zero() && _queuedBytes > 0;
        return bTimed && now - _lastProgress > _stallTimeout;
    }

    void StreamSendQueue::releaseIdleBuffers()
    {
        if ( _queuedBytes > 0 )
            return; // 줄이 돈다 — 쌓는 길(`append`)이 깃발을 내렸다
        if ( _bIdleSinceSweep == SW_TRUE )
            _listFreeBuffer.clear(); // 돌려놓을 때 지웠다. 블록만 놓는다
        _bIdleSinceSweep = SW_TRUE;
    }
} // namespace sw
