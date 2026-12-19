#include "pch.h"

#include "Foundation/Network/Message/StreamFrameDecoder.h"

#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

namespace sw
{
    void StreamFrameView::writeHeader( uint8 ( &arrOutHeader )[kHeaderSize], StreamFrameKind kind, uint8 flags, int32 bodySize )
    {
        ByteOrderCodec::writeUint32( arrOutHeader, static_cast<uint32>( bodySize ) + 2 );
        arrOutHeader[sizeof( uint32 )]     = static_cast<uint8>( kind );
        arrOutHeader[sizeof( uint32 ) + 1] = flags;
    }

    StreamFrameDecoder::StreamFrameDecoder( int32 maxBodySize )
        : _bytes{}
        , _maxBodySize{ maxBodySize }
    {
    }

    void StreamFrameDecoder::append( const uint8* pData, int32 size )
    {
        _bytes.append( pData, static_cast<size_t>( size ) );
    }

    FrameDecodeResult StreamFrameDecoder::next( StreamFrameView& outFrame )
    {
        const int32 available = static_cast<int32>( _bytes.getUnreadSize() );
        if ( available < 4 )
            return FrameDecodeResult::NeedMore;
        const uint8* pHeader = _bytes.getUnreadData();
        const uint32 length  = ByteReader( pHeader, static_cast<size_t>( available ) ).readUint32();
        // 길이는 종류 · 깃발 2 바이트 + 몸 — 몸이 오기 전에 상한을 본다.
        if ( length < 2 || static_cast<uint64>( length ) - 2 > static_cast<uint64>( _maxBodySize ) )
            return FrameDecodeResult::Malformed;
        if ( available < 4 + static_cast<int32>( length ) )
            return FrameDecodeResult::NeedMore;
        const uint8 kind  = pHeader[4];
        const uint8 flags = pHeader[5];
        if ( kind >= static_cast<uint8>( StreamFrameKind::Count ) || ( flags & static_cast<uint8>( ~StreamFrameView::kKnownFlagMask ) ) != 0 )
            return FrameDecodeResult::Malformed;
        outFrame._pBody    = pHeader + StreamFrameView::kHeaderSize;
        outFrame._bodySize = static_cast<int32>( length ) - 2;
        outFrame._kind     = static_cast<StreamFrameKind>( kind );
        outFrame._flags    = flags;
        _bytes.markRead( 4 + static_cast<size_t>( length ) );
        return FrameDecodeResult::Frame;
    }

    int32 StreamFrameDecoder::getBufferedBytes() const
    {
        return static_cast<int32>( _bytes.getUnreadSize() );
    }
} // namespace sw
