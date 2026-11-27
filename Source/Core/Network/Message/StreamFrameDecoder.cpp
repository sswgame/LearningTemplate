#include "pch.h"

#include "Core/Network/Message/StreamFrameDecoder.h"

#include "Core/Serialization/ByteReader.h"

namespace sw
{
    StreamFrameDecoder::StreamFrameDecoder( int32 maxBodySize )
        : _bytes{}
        , _readOffset{ 0 }
        , _maxBodySize{ maxBodySize }
    {
    }

    void StreamFrameDecoder::append( const uint8* pData, int32 size )
    {
        // 읽은 앞부분은 절반을 넘을 때만 덜어 낸다 — 작은 조각마다 앞으로 당기면 O(n²) 다. 덜 때 밀려 빈 꼬리는 형식이 지운다.
        if ( _readOffset > 0 && _readOffset * 2 >= static_cast<int32>( _bytes.size() ) )
        {
            _bytes.consumeFront( static_cast<size_t>( _readOffset ) );
            _readOffset = 0;
        }
        _bytes.append( pData, static_cast<size_t>( size ) );
    }

    StreamFrameDecodeResult StreamFrameDecoder::next( StreamFrameView& outFrame )
    {
        const int32 available = static_cast<int32>( _bytes.size() ) - _readOffset;
        if ( available < 4 )
            return StreamFrameDecodeResult::NeedMore;
        const uint8* pHeader = _bytes.data() + _readOffset;
        const uint32 length  = ByteReader( pHeader, static_cast<size_t>( available ) ).readUint32();
        // 길이는 종류 · 깃발 2 바이트 + 몸 — 몸이 오기 전에 상한을 본다.
        if ( length < 2 || static_cast<uint64>( length ) - 2 > static_cast<uint64>( _maxBodySize ) )
            return StreamFrameDecodeResult::Malformed;
        if ( available < 4 + static_cast<int32>( length ) )
            return StreamFrameDecodeResult::NeedMore;
        const uint8 kind  = pHeader[4];
        const uint8 flags = pHeader[5];
        if ( kind >= static_cast<uint8>( StreamFrameKind::Count ) || ( flags & static_cast<uint8>( ~StreamFrameFlag::kKnownMask ) ) != 0 )
            return StreamFrameDecodeResult::Malformed;
        outFrame._pBody    = pHeader + StreamFrameConstant::kHeaderSize;
        outFrame._bodySize = static_cast<int32>( length ) - 2;
        outFrame._kind     = static_cast<StreamFrameKind>( kind );
        outFrame._flags    = flags;
        _readOffset += 4 + static_cast<int32>( length );
        return StreamFrameDecodeResult::Frame;
    }

    int32 StreamFrameDecoder::getBufferedBytes() const
    {
        return static_cast<int32>( _bytes.size() ) - _readOffset;
    }
} // namespace sw
