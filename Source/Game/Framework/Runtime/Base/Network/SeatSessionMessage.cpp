#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    SeatSessionServer::SeatSessionServer()
        : _listPeer{}
        , _listAction{}
        , _listVoice{}
        , _listRecord{}
        , _writer{}
        , _pPeers{ nullptr }
        , _seatCount{ 0 }
        , _firstRemoteSeat{ 0 }
        , _lastVoiceEpoch{ 0 }
    {
    }

    void SeatSessionServer::initialize( INetPeers* pPeers, int32 seatCount, int32 firstRemoteSeat )
    {
        _pPeers          = pPeers;
        _seatCount       = MathUtil::clamp( seatCount, 0, SeatSessionMessage::kMaxSeatCount );
        _firstRemoteSeat = firstRemoteSeat;
        _listPeer.clear();
        _listAction.clear();
        _listVoice.clear();
        _listRecord.clear();
    }

    SeatSessionServer::Peer* SeatSessionServer::findPeerByConnection( int32 connectionID )
    {
        return VectorUtil::findBy<&Peer::_connectionID>( _listPeer, connectionID );
    }

    const SeatSessionServer::Peer* SeatSessionServer::findPeerBySeat( int32 seat ) const
    {
        for ( const Peer& peer : _listPeer )
        {
            if ( peer._seat == seat && seat != SeatSessionMessage::kNoSeat )
                return &peer;
        }
        return nullptr;
    }

    void SeatSessionServer::onPeerEnteredWorld( int32 connectionID )
    {
        onPeerLeftWorld( connectionID );
        Peer peer;
        peer._connectionID = connectionID;
        peer._voiceEpoch   = ++_lastVoiceEpoch;
        for ( int32 seat = _firstRemoteSeat; seat < _seatCount; ++seat )
        {
            if ( findPeerBySeat( seat ) != nullptr )
                continue;
            peer._seat = seat;
            break;
        }
        _listPeer.push_back( peer );
    }

    void SeatSessionServer::onPeerLeftWorld( int32 connectionID )
    {
        for ( size_t index = 0; index < _listPeer.size(); ++index )
        {
            if ( _listPeer[index]._connectionID != connectionID )
                continue;
            _listPeer.erase( _listPeer.begin() + static_cast<ptrdiff_t>( index ) );
            return;
        }
    }

    void SeatSessionServer::flush( float32 deltaSeconds )
    {
        if ( _pPeers == nullptr )
            return;
        for ( Peer& peer : _listPeer )
        {
            const float32 refilled = peer._voiceBudget + deltaSeconds * SeatSessionMessage::kVoiceBlocksPerSec;
            peer._voiceBudget      = MathUtil::min( refilled, SeatSessionMessage::kVoiceBurstBlocks );
            if ( peer._bNeedsWelcome == SW_FALSE )
                continue;
            peer._bNeedsWelcome = SW_FALSE;
            if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionWelcomeMessage>( SeatWelcomeBody{ peer._seat } ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( peer._connectionID ) );
            for ( const SeatRecord& record : _listRecord )
            {
                sendRecord( peer._connectionID, record );
            }
        }
    }

    NetHandleResult SeatSessionServer::receive( NetMessageKey<SeatSessionInputMessage>, const NetMessageContext& context, const SeatInput& body )
    {
        SeatInput input = body;
        // 걸음은 규칙이 방향으로 곱하므로 서버가 길이 1 로 자른다(빠르게 걷는 조작을 막는다)
        input._move._x = MathUtil::clamp( input._move._x, -1.0f, 1.0f );
        input._move._y = MathUtil::clamp( input._move._y, -1.0f, 1.0f );
        input._move    = input._move.clampedToLength( 1.0f );
        Peer* pPeer    = findPeerByConnection( context._connectionID );
        // 비신뢰 채널은 순서를 바꾼다 — 낡은 입력이 새 것을 덮지 않고, 적용 확인(`_sequence`)이 되돌아가지 않는다
        if ( pPeer != nullptr && input._sequence > pPeer->_input._sequence )
            pPeer->_input = input;
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionServer::receive( NetMessageKey<SeatSessionActionMessage>, const NetMessageContext& context, const SeatActionBody& body )
    {
        const Peer* pPeer   = findPeerByConnection( context._connectionID );
        const bool  bRoom   = _listAction.size() < SeatSessionMessage::kMaxQueuedActions;
        const bool  bSeated = pPeer != nullptr && pPeer->_seat != SeatSessionMessage::kNoSeat;
        if ( bSeated == false || bRoom == false )
            return NetHandleResult::Handled;
        _listAction.push_back( SeatAction{ pPeer->_seat, body._argument, body._action } );
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionServer::receive( NetMessageKey<SeatSessionVoiceMessage>, const NetMessageContext& context, const SeatVoiceBody& body )
    {
        if ( body._bytes.empty() )
            return NetHandleResult::Malformed;
        Peer* pPeer = findPeerByConnection( context._connectionID );
        if ( pPeer == nullptr || pPeer->_seat == SeatSessionMessage::kNoSeat )
            return NetHandleResult::Handled;
        if ( body._sequence <= pPeer->_voiceSequence )
            return NetHandleResult::Handled; // 중복 · 뒤바뀐 낡은 패킷
        const bool bRoom = pPeer->_voiceBudget >= 1.0f && _listVoice.size() < SeatSessionMessage::kMaxQueuedVoice;
        if ( bRoom == false )
            return NetHandleResult::Handled;
        pPeer->_voiceBudget -= 1.0f;
        pPeer->_voiceSequence = body._sequence;
        _listVoice.push_back( SeatVoiceBlock{ body._bytes, 1.0f, pPeer->_seat, pPeer->_voiceEpoch, body._sequence } );
        return NetHandleResult::Handled;
    }

    uint32 SeatSessionServer::getRemoteMask() const
    {
        uint32 mask = 0;
        for ( const Peer& peer : _listPeer )
        {
            if ( peer._seat != SeatSessionMessage::kNoSeat )
                mask |= 1u << peer._seat;
        }
        return mask;
    }

    optional<int32> SeatSessionServer::findConnection( int32 seat ) const
    {
        const Peer* pPeer = findPeerBySeat( seat );
        if ( pPeer == nullptr )
            return nullopt;
        return pPeer->_connectionID;
    }

    const SeatInput* SeatSessionServer::findInput( int32 seat ) const
    {
        const Peer* pPeer = findPeerBySeat( seat );
        return pPeer != nullptr ? &pPeer->_input : nullptr;
    }

    vector<SeatAction> SeatSessionServer::takeActions()
    {
        vector<SeatAction> listAction = std::move( _listAction );
        _listAction.clear();
        return listAction;
    }

    vector<SeatVoiceBlock> SeatSessionServer::takeVoice()
    {
        vector<SeatVoiceBlock> listVoice = std::move( _listVoice );
        _listVoice.clear();
        return listVoice;
    }

    bool SeatSessionServer::sendState( int32 seat, const vector<uint8>& bytes )
    {
        const int32 size = static_cast<int32>( bytes.size() );
        if ( _pPeers == nullptr || size > SeatSessionMessage::kMaxStateBytes )
            return false;
        const NetChannelType channel = size > SeatSessionMessage::kMaxUnreliableState ? NetChannelType::ReliableOrdered : NetChannelType::Unreliable;
        SeatStateBody        body{ 0, bytes };
        for ( Peer& peer : _listPeer )
        {
            if ( peer._seat != seat )
                continue;
            body._sequence = ++peer._stateSequence;
            if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionStateMessage>( body, channel ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( peer._connectionID ) );
        }
        return true;
    }

    void SeatSessionServer::sendHeard( int32 listenerSeat, const SeatVoiceBlock& block )
    {
        const Peer* pPeer = findPeerBySeat( listenerSeat );
        if ( _pPeers == nullptr || pPeer == nullptr )
            return;
        const SeatHeardBody body{ block._seat, block._epoch, block._sequence, block._gain, block._bytes };
        if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionHeardMessage>( body ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( pPeer->_connectionID ) );
    }

    void SeatSessionServer::sendRecord( int32 connectionID, const SeatRecord& record )
    {
        if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionRecordMessage>( record ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
    }

    void SeatSessionServer::publishRecord( uint32 key, const vector<uint8>& bytes )
    {
        if ( _pPeers == nullptr )
            return;
        // 부르는 쪽은 프레임마다 내므로 한 번만 알린다
        if ( bytes.size() > static_cast<size_t>( SeatSessionMessage::kMaxRecordBytes ) )
        {
            SW_LOG_ERROR_ONCE_ID( "SeatSession.RecordTooLarge", "[SeatSession] 레코드 %# 의 %# 바이트가 상한 %# 를 넘어 보내지 않는다 - 클라이언트는 앞 값을 본다", key, bytes.size(),
                                  SeatSessionMessage::kMaxRecordBytes );
            return;
        }
        SeatRecord* pRecord = VectorUtil::findBy<&SeatRecord::_key>( _listRecord, key );
        if ( pRecord == nullptr )
        {
            if ( _listRecord.size() >= SeatSessionMessage::kMaxRecordKeys )
            {
                SW_LOG_ERROR_ONCE_ID( "SeatSession.TooManyRecords", "[SeatSession] 레코드 종류가 상한 %# 개라 레코드 %# 를 보내지 않는다", SeatSessionMessage::kMaxRecordKeys, key );
                return;
            }
            _listRecord.push_back( SeatRecord{ {}, key } );
            pRecord = &_listRecord.back();
        }
        else if ( pRecord->_bytes == bytes )
        {
            return;
        }
        pRecord->_bytes = bytes;
        for ( const Peer& peer : _listPeer )
        {
            if ( peer._bNeedsWelcome == SW_FALSE )
                sendRecord( peer._connectionID, *pRecord ); // 아직 인사 전인 연결은 `flush` 가 전부 보낸다
        }
    }

    SeatSessionClient::SeatSessionClient()
        : _state{}
        , _listRecord{}
        , _listHeard{}
        , _writer{}
        , _pPeers{ nullptr }
        , _seat{ SeatSessionMessage::kNoSeat }
        , _stateSequence{ 0 }
        , _inputSequence{ 0 }
        , _voiceSequence{ 0 }
        , _bHasState{ SW_FALSE }
    {
    }

    void SeatSessionClient::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        reset();
    }

    void SeatSessionClient::reset()
    {
        _state.clear();
        _listRecord.clear();
        _listHeard.clear();
        _seat          = SeatSessionMessage::kNoSeat;
        _stateSequence = 0;
        _inputSequence = 0;
        _voiceSequence = 0;
        _bHasState     = SW_FALSE;
    }

    void SeatSessionClient::onWorldOpened( uint32 /*generation*/ )
    {
        reset();
    }

    NetHandleResult SeatSessionClient::receive( NetMessageKey<SeatSessionWelcomeMessage>, const NetMessageContext& /*context*/, const SeatWelcomeBody& body )
    {
        _seat = body._seat;
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( NetMessageKey<SeatSessionStateMessage>, const NetMessageContext& /*context*/, const SeatStateBody& body )
    {
        if ( body._sequence <= _stateSequence )
            return NetHandleResult::Handled; // 순서가 뒤바뀐 낡은 스냅샷
        _stateSequence = body._sequence;
        _state         = body._bytes;
        _bHasState     = SW_TRUE;
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( NetMessageKey<SeatSessionRecordMessage>, const NetMessageContext& /*context*/, const SeatRecord& body )
    {
        SeatRecord* pRecord = VectorUtil::findBy<&SeatRecord::_key>( _listRecord, body._key );
        if ( pRecord != nullptr )
            *pRecord = body;
        else if ( _listRecord.size() < SeatSessionMessage::kMaxRecordKeys )
            _listRecord.push_back( body );
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( NetMessageKey<SeatSessionHeardMessage>, const NetMessageContext& /*context*/, const SeatHeardBody& body )
    {
        if ( body._bytes.empty() )
            return NetHandleResult::Malformed;
        if ( _listHeard.size() < SeatSessionMessage::kMaxQueuedVoice )
            _listHeard.push_back( SeatVoiceBlock{ body._bytes, body._gain, body._seat, body._epoch, body._sequence } );
        return NetHandleResult::Handled;
    }

    uint32 SeatSessionClient::sendInput( const SeatInput& input )
    {
        if ( _pPeers == nullptr || _seat == SeatSessionMessage::kNoSeat )
            return 0;
        SeatInput body = input;
        body._sequence = ++_inputSequence;
        if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionInputMessage>( body ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 비신뢰 최신 값 — 못 나가면 다음 틱 것이 덮는다
        return _inputSequence;
    }

    void SeatSessionClient::sendAction( uint32 action, int32 argument )
    {
        if ( _pPeers == nullptr || _seat == SeatSessionMessage::kNoSeat )
            return;
        if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionActionMessage>( SeatActionBody{ action, argument } ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 끊겼으면 보낼 곳이 없다
    }

    void SeatSessionClient::sendVoice( const vector<uint8>& bytes )
    {
        const bool bSeated = _pPeers != nullptr && _seat != SeatSessionMessage::kNoSeat;
        const bool bSized  = bytes.empty() == false && bytes.size() <= VoiceChatFormat::kMaxPacketBytes;
        if ( bSeated == false || bSized == false )
            return;
        if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionVoiceMessage>( SeatVoiceBody{ ++_voiceSequence, bytes } ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 늦은 음성은 버리는 편이 낫다
    }

    bool SeatSessionClient::takeState( vector<uint8>& outBytes )
    {
        if ( _bHasState == SW_FALSE )
            return false;
        _bHasState = SW_FALSE;
        outBytes   = std::move( _state );
        _state.clear();
        return true;
    }

    vector<SeatRecord> SeatSessionClient::takeRecords()
    {
        vector<SeatRecord> listRecord = std::move( _listRecord );
        _listRecord.clear();
        return listRecord;
    }

    vector<SeatVoiceBlock> SeatSessionClient::takeHeard()
    {
        vector<SeatVoiceBlock> listHeard = std::move( _listHeard );
        _listHeard.clear();
        return listHeard;
    }
} // namespace sw
