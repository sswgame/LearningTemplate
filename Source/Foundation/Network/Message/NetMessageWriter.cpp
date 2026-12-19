#include "pch.h"

#include "Foundation/Network/Message/NetMessageWriter.h"

namespace sw
{
    namespace
    {
        struct NetMessageWriterInternal
        {
            /** @brief 오류 글에 실을 종류 바이트입니다. 아직 쓴 것이 없으면 무효 값이다. */
            static int32 findKindForLog( const BitWriter& writer ) { return writer.getByteCount() > 0 ? static_cast<int32>( writer.getBytes()[0] ) : constant::invalid_index::kInt32; }
        };
    } // namespace
} // namespace sw

namespace sw
{
    NetMessageWriter::NetMessageWriter()
        : _writer{ BitWriter::makeSecret() }
        , _messageChannel{ NetChannelKind::ReliableOrdered }
        , _state{ State::Raw }
        , _bWorldScoped{ SW_FALSE }
    {
        _writer.reserve( NetConnection::kMaxSingleMessageSize );
    }

    BitWriter& NetMessageWriter::begin( uint8 kind )
    {
        _writer.clear();
        _writer.writeBits( kind, 8 );
        _state        = State::Raw;
        _bWorldScoped = SW_FALSE;
        return _writer;
    }

    BitWriter& NetMessageWriter::beginDescribed( uint8 kind, NetChannelKind channel, bool bWorldScoped )
    {
        BitWriter& writer = begin( kind );
        if ( bWorldScoped )
        {
            _bWorldScoped = SW_TRUE;
            writer.writeBits( 0, 8 ); // 보낼 때 적는다 — 쓰는 쪽이 월드를 고르지 않는다
        }
        _messageChannel = channel;
        _state          = State::Typed;
        return writer;
    }

    bool NetMessageWriter::allowsCallerChannel() const
    {
        if ( _state == State::Raw )
            return true;
        // 서술자가 있는 메시지를 다른 채널로 보내려 했다(또는 쓰다 만 바이트) — 호출부 결함이다.
        SW_LOG_ERROR_ID( "Net.MessageChannelChosenByCaller", "NetMessageWriter: message kind 0x%02x has a descriptor channel - send it with send, not with a caller-chosen channel",
                         NetMessageWriterInternal::findKindForLog( _writer ) );
        return false;
    }

    bool NetMessageWriter::allowsDescriptorChannel() const
    {
        if ( _state == State::Typed )
            return true;
        SW_LOG_ERROR_ID( "Net.MessageNotTyped", "NetMessageWriter: message kind 0x%02x was not written by writeMessage (hand body or failed write) - it is not sent",
                         NetMessageWriterInternal::findKindForLog( _writer ) );
        return false;
    }

    bool NetMessageWriter::prepareDescribed( const INetPeers& peers )
    {
        if ( allowsDescriptorChannel() == false )
            return false;
        if ( _bWorldScoped == SW_TRUE )
            _writer.overwriteByte( 1, peers.getWorldGeneration() );
        return true;
    }

    int32 NetMessageWriter::sendRaw( INetPeers& peers, NetSendTarget target, NetChannelKind channel ) const
    {
        return allowsCallerChannel() ? peers.send( target, channel, _writer.getBytes().data(), _writer.getByteCount() ) : 0;
    }

    int32 NetMessageWriter::send( INetPeers& peers, NetSendTarget target, NetSendMode mode )
    {
        if ( prepareDescribed( peers ) == false )
            return 0;
        const uint8* pData = _writer.getBytes().data();
        const int32  size  = _writer.getByteCount();
        target             = peers.resolveTarget( target );
        if ( _bWorldScoped == SW_FALSE )
            return peers.send( target, _messageChannel, pData, size, mode );
        // 월드 범위 메시지는 같은 월드의 연결에만 나간다 — 아니면 조용히 0 이다(들어오면 처리기가 상태를 처음부터 보낸다).
        if ( target._kind == NetSendTarget::Kind::Connection )
            return peers.isInWorld( target._connectionID ) ? peers.send( target, _messageChannel, pData, size, mode ) : 0;
        vector<int32> listConnection;
        peers.collectInWorld( listConnection );
        int32 sentCount = 0;
        for ( const int32 connectionID : listConnection )
        {
            if ( connectionID != target._connectionID )
                sentCount += peers.send( NetSendTarget::connection( connectionID ), _messageChannel, pData, size, mode );
        }
        return sentCount;
    }

    optional<NetQueuedMessage> NetMessageWriter::makeQueuedMessage() const
    {
        if ( allowsDescriptorChannel() == false )
            return nullopt;
        if ( _bWorldScoped == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "Net.MessageWorldScopedQueued", "NetMessageWriter: message kind 0x%02x belongs to a world and cannot be queued for later - it is not sent", static_cast<int32>( _writer.getBytes()[0] ) );
            return nullopt;
        }
        optional<NetQueuedMessage> queued{ NetQueuedMessage{} };
        queued->_bytes.assign( _writer.getBytes().data(), static_cast<size_t>( _writer.getByteCount() ) );
        queued->_channel = _messageChannel;
        return queued;
    }

    optional<NetChannelKind> NetMessageWriter::getMessageChannel() const
    {
        if ( _state == State::Typed )
            return _messageChannel;
        return nullopt;
    }
} // namespace sw
