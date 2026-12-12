#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/HTTP2FrameHeader.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

namespace sw
{
    namespace
    {
        void appendUint32( uint32 value, SecretBuffer& outBytes )
        {
            uint8 arrByte[sizeof( uint32 )]{};
            ByteOrderCodec::writeUint32<ByteOrder::Big>( arrByte, value );
            outBytes.append( arrByte, sizeof( arrByte ) );
        }

        /** @brief 머리를 쓰기 전에 길이 · 스트림 id 가 범위 안인지 보고 쓰는 공통 길입니다. */
        bool beginFrame( HTTP2FrameType type, uint8 flags, uint32 streamID, size_t bodySize, SecretBuffer& outBytes )
        {
            HTTP2FrameHeader header;
            header._length   = static_cast<uint32>( bodySize );
            header._type     = static_cast<uint8>( type );
            header._flags    = flags;
            header._streamID = streamID;
            return bodySize <= HTTP2FrameHeader::kMaxFrameLength && HTTP2FrameHeader::writeHeader( header, outBytes );
        }
    } // namespace

    bool HTTP2FrameHeader::writeHeader( const HTTP2FrameHeader& header, SecretBuffer& outBytes )
    {
        if ( header._length > kMaxFrameLength || header._streamID > kMaxStreamID )
            return false;
        const uint8 arrByte[5] = { static_cast<uint8>( header._length >> 16 ), static_cast<uint8>( header._length >> 8 ), static_cast<uint8>( header._length ), header._type, header._flags };
        outBytes.append( arrByte, sizeof( arrByte ) );
        appendUint32( header._streamID, outBytes );
        return true;
    }

    bool HTTP2FrameHeader::readHeader( const uint8* pBytes, size_t size, HTTP2FrameHeader& outHeader )
    {
        if ( size < kHeaderSize )
            return false;
        ByteReader   reader( pBytes, kHeaderSize );
        const uint32 lengthHigh = reader.readUint8(); // 길이는 24 비트다
        outHeader._length       = ( lengthHigh << 16 ) | reader.readUint16<ByteOrder::Big>();
        outHeader._type         = reader.readUint8();
        outHeader._flags        = reader.readUint8();
        outHeader._streamID     = reader.readUint32<ByteOrder::Big>() & kMaxStreamID;
        return reader.hasFailed() == false;
    }

    bool HTTP2FrameHeader::writeSettings( const vector<HTTP2Setting>& listSetting, bool bAck, SecretBuffer& outBytes )
    {
        if ( bAck && listSetting.empty() == false )
            return false; // 확인 프레임은 본문이 없다
        if ( beginFrame( HTTP2FrameType::Settings, bAck ? kFlagAck : 0, 0, listSetting.size() * 6, outBytes ) == false )
            return false;
        for ( const HTTP2Setting& setting : listSetting )
        {
            uint8 arrID[sizeof( uint16 )]{};
            ByteOrderCodec::writeUint16<ByteOrder::Big>( arrID, setting._id );
            outBytes.append( arrID, sizeof( arrID ) );
            appendUint32( setting._value, outBytes );
        }
        return true;
    }

    bool HTTP2FrameHeader::readSettings( const uint8* pBody, size_t size, vector<HTTP2Setting>& outListSetting )
    {
        outListSetting.clear();
        if ( size % 6 != 0 )
            return false;
        ByteReader reader( pBody, size );
        while ( reader.getRemainingByteCount() > 0 && reader.hasFailed() == false )
        {
            HTTP2Setting setting;
            setting._id    = reader.readUint16<ByteOrder::Big>();
            setting._value = reader.readUint32<ByteOrder::Big>();
            outListSetting.push_back( setting );
        }
        return reader.hasFailed() == false;
    }

    bool HTTP2FrameHeader::writeWindowUpdate( uint32 streamID, uint32 increment, SecretBuffer& outBytes )
    {
        if ( increment == 0 || increment > kMaxStreamID )
            return false;
        if ( beginFrame( HTTP2FrameType::WindowUpdate, 0, streamID, 4, outBytes ) == false )
            return false;
        appendUint32( increment, outBytes );
        return true;
    }

    bool HTTP2FrameHeader::writePing( const uint8 ( &arrOpaque )[8], bool bAck, SecretBuffer& outBytes )
    {
        if ( beginFrame( HTTP2FrameType::Ping, bAck ? kFlagAck : 0, 0, 8, outBytes ) == false )
            return false;
        outBytes.append( arrOpaque, sizeof( arrOpaque ) );
        return true;
    }

    bool HTTP2FrameHeader::writeHeaders( uint32 streamID, const SecretBuffer& listHeaderBlock, bool bEndStream, uint32 maxFrameSize, SecretBuffer& outBytes )
    {
        if ( streamID == 0 || listHeaderBlock.size() > maxFrameSize )
            return false;
        const uint8 flags = static_cast<uint8>( kFlagEndHeaders | ( bEndStream ? kFlagEndStream : 0 ) );
        if ( beginFrame( HTTP2FrameType::Headers, flags, streamID, listHeaderBlock.size(), outBytes ) == false )
            return false;
        outBytes.append( listHeaderBlock.data(), listHeaderBlock.size() );
        return true;
    }

    bool HTTP2FrameHeader::writeData( uint32 streamID, const uint8* pData, size_t size, bool bEndStream, uint32 maxFrameSize, SecretBuffer& outBytes )
    {
        if ( streamID == 0 || size > maxFrameSize )
            return false;
        if ( beginFrame( HTTP2FrameType::Data, bEndStream ? kFlagEndStream : 0, streamID, size, outBytes ) == false )
            return false;
        outBytes.append( pData, size );
        return true;
    }

    bool HTTP2FrameHeader::writeRstStream( uint32 streamID, uint32 errorCode, SecretBuffer& outBytes )
    {
        if ( streamID == 0 || beginFrame( HTTP2FrameType::RstStream, 0, streamID, 4, outBytes ) == false )
            return false;
        appendUint32( errorCode, outBytes );
        return true;
    }

    bool HTTP2FrameHeader::readGoAway( const uint8* pBody, size_t size, HTTP2GoAway& outGoAway )
    {
        if ( size < 8 )
            return false;
        ByteReader reader( pBody, size );
        outGoAway._lastStreamID = reader.readUint32<ByteOrder::Big>() & kMaxStreamID;
        outGoAway._errorCode    = reader.readUint32<ByteOrder::Big>();
        return reader.hasFailed() == false;
    }
} // namespace sw
