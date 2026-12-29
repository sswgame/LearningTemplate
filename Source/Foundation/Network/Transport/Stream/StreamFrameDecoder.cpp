#include "pch.h"

#include "Foundation/Network/Transport/Stream/StreamFrameDecoder.h"

#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Foundation/Network/Transport/Stream/StreamParseResult.h"

namespace sw
{
    void StreamFrameView::writeHeader( uint8 ( &arrOutHeader )[kHeaderSize], StreamFrameType type, uint8 flags, int32 bodySize )
    {
        ByteOrderCodec::writeUint32( arrOutHeader, static_cast<uint32>( bodySize ) + 2 );
        arrOutHeader[sizeof( uint32 )]     = static_cast<uint8>( type );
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

    StreamParseResult StreamFrameDecoder::next( StreamFrameView& outFrame )
    {
        const int32 available = static_cast<int32>( _bytes.getUnreadSize() );
        if ( available < 4 )
            return StreamParseResult::NeedMore;
        const uint8* pHeader = _bytes.getUnreadData();
        const uint32 length  = ByteReader( pHeader, static_cast<size_t>( available ) ).readUint32();
        // 길이는 종류 · 깃발 2 바이트 + 몸 — 몸이 오기 전에 상한을 본다.
        if ( length < 2 || static_cast<uint64>( length ) - 2 > static_cast<uint64>( _maxBodySize ) )
            return StreamParseResult::Failed;
        if ( available < 4 + static_cast<int32>( length ) )
            return StreamParseResult::NeedMore;
        const uint8 type  = pHeader[4];
        const uint8 flags = pHeader[5];
        if ( type >= static_cast<uint8>( StreamFrameType::Count ) || ( flags & static_cast<uint8>( ~StreamFrameView::kKnownFlagMask ) ) != 0 )
            return StreamParseResult::Failed;
        outFrame._pBody    = pHeader + StreamFrameView::kHeaderSize;
        outFrame._bodySize = static_cast<int32>( length ) - 2;
        outFrame._type     = static_cast<StreamFrameType>( type );
        outFrame._flags    = flags;
        _bytes.consume( 4 + static_cast<size_t>( length ) );
        return StreamParseResult::Complete;
    }
} // namespace sw
