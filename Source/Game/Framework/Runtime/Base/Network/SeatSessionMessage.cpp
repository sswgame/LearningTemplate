#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    SeatSessionServer::SeatSessionServer()
        : _peerTable{}
        , _listAction{}
        , _listVoice{}
        , _listRecord{}
        , _stateQueue{}
        , _recordQueue{}
        , _writer{}
        , _pPeers{ nullptr }
        , _lastVoiceEpoch{ 0 }
    {
    }

    void SeatSessionServer::initialize( INetPeers* pPeers, int32 seatCount, int32 firstRemoteSeat )
    {
        _pPeers = pPeers;
        _peerTable.initialize( firstRemoteSeat, MathUtil::clamp( seatCount, 0, SeatSessionMessage::kMaxSeatCount ) );
        _listAction.clear();
        _listVoice.clear();
        _listRecord.clear();
        _stateQueue.clear();
        _recordQueue.clear();
    }

    void SeatSessionServer::onPeerEnteredWorld( int32 connectionID )
    {
        onPeerLeftWorld( connectionID ); // 다시 들어온 연결은 새 흐름이다
        _peerTable.assign( connectionID )._voiceEpoch = ++_lastVoiceEpoch;
    }

    void SeatSessionServer::onPeerLeftWorld( int32 connectionID )
    {
        _peerTable.release( connectionID );
        _stateQueue.remove( connectionID );
        _recordQueue.remove( connectionID );
    }

    void SeatSessionServer::flush( float32 deltaSeconds )
    {
        if ( _pPeers == nullptr )
            return;
        for ( Peer& peer : _peerTable.getMutableAll() )
        {
            const float32 refilled = peer._voiceBudget + deltaSeconds * SeatSessionMessage::kVoiceBlocksPerSec;
            peer._voiceBudget      = MathUtil::min( refilled, SeatSessionMessage::kVoiceBurstBlocks );
            if ( peer._bNeedsWelcome == SW_FALSE )
                continue;
            peer._bNeedsWelcome = SW_FALSE;
            if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionWelcomeMessage>( SeatWelcomeBody{ peer._seat } ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( peer._connection ) );
            for ( const Record& record : _listRecord )
            {
                (void)_recordQueue.tryPush( peer._connection, record._key, record._pBytes ); // 넘는 것은 줄이 알렸다
            }
        }
        flushPieces();
    }

    void SeatSessionServer::flushPieces()
    {
        _stateQueue.flush( [this]( int32 connectionID, uint64 /*key*/, NetStatePiece&& piece )
        {
            return sendStatePiece( connectionID, std::move( piece ), NetChannelType::ReliableOrdered );
        } );
        _recordQueue.flush( [this]( int32 connectionID, uint64 key, NetStatePiece&& piece )
        {
            return _writer.writeMessage<SeatSessionMessage::Table, SeatSessionRecordMessage>( SeatRecordBody{ static_cast<uint32>( key ), std::move( piece ) } ) &&
                   _writer.send( *_pPeers, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) > 0;
        } );
    }

    bool SeatSessionServer::sendStatePiece( int32 connectionID, NetStatePiece&& piece, NetChannelType channel )
    {
        Peer* pPeer = _peerTable.find( connectionID );
        if ( pPeer == nullptr )
            return false;
        if ( piece._offset == 0 )
            ++pPeer->_stateSequence; // 새 상태의 첫 조각이다 — 넣지 못해 다시 보내면 번호를 건너뛸 뿐이다
        return _writer.writeMessage<SeatSessionMessage::Table, SeatSessionStateMessage>( SeatStateBody{ pPeer->_stateSequence, std::move( piece ) }, channel ) &&
               _writer.send( *_pPeers, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) > 0;
    }

    NetHandleResult SeatSessionServer::receive( NetMessageKey<SeatSessionInputMessage>, const NetMessageContext& context, const SeatInput& body )
    {
        SeatInput input = body;
        // 걸음은 규칙이 방향으로 곱하므로 서버가 길이 1 로 자른다(빠르게 걷는 조작을 막는다)
        input._move._x = MathUtil::clamp( input._move._x, -1.0f, 1.0f );
        input._move._y = MathUtil::clamp( input._move._y, -1.0f, 1.0f );
        input._move    = input._move.clampedToLength( 1.0f );
        Peer* pPeer    = _peerTable.find( context._connectionID );
        // 비신뢰 채널은 순서를 바꾼다 — 낡은 입력이 새 것을 덮지 않고, 적용 확인(`_sequence`)이 되돌아가지 않는다
        if ( pPeer != nullptr && input._sequence > pPeer->_input._sequence )
            pPeer->_input = input;
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionServer::receive( NetMessageKey<SeatSessionActionMessage>, const NetMessageContext& context, const SeatActionBody& body )
    {
        const Peer* pPeer   = _peerTable.find( context._connectionID );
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
        Peer* pPeer = _peerTable.find( context._connectionID );
        if ( pPeer == nullptr || pPeer->_seat == SeatSessionMessage::kNoSeat )
            return NetHandleResult::Handled;
        if ( body._sequence <= pPeer->_voiceSequence )
            return NetHandleResult::Handled; // 중복 · 뒤바뀐 낡은 패킷
        const bool bRoom = pPeer->_voiceBudget >= 1.0f && _listVoice.size() < SeatSessionMessage::kMaxQueuedVoice;
        if ( bRoom == false )
            return NetHandleResult::Handled;
        pPeer->_voiceBudget -= 1.0f;
        pPeer->_voiceSequence = body._sequence;
        _listVoice.push_back( SeatHeardBody{ pPeer->_seat, pPeer->_voiceEpoch, body._sequence, 1.0f, body._bytes } );
        return NetHandleResult::Handled;
    }

    uint32 SeatSessionServer::getRemoteMask() const
    {
        uint32 mask = 0;
        for ( const Peer& peer : _peerTable.getAll() )
        {
            if ( peer._seat != SeatSessionMessage::kNoSeat )
                mask |= 1u << peer._seat;
        }
        return mask;
    }

    optional<int32> SeatSessionServer::findConnection( int32 seat ) const
    {
        const Peer* pPeer = _peerTable.findBySeat( seat );
        if ( pPeer == nullptr )
            return nullopt;
        return pPeer->_connection;
    }

    const SeatInput* SeatSessionServer::findInput( int32 seat ) const
    {
        const Peer* pPeer = _peerTable.findBySeat( seat );
        return pPeer != nullptr ? &pPeer->_input : nullptr;
    }

    vector<SeatAction> SeatSessionServer::takeActions()
    {
        vector<SeatAction> listAction = std::move( _listAction );
        _listAction.clear();
        return listAction;
    }

    vector<SeatHeardBody> SeatSessionServer::takeVoice()
    {
        vector<SeatHeardBody> listVoice = std::move( _listVoice );
        _listVoice.clear();
        return listVoice;
    }

    void SeatSessionServer::sendState( int32 seat, const vector<uint8>& bytes )
    {
        const Peer* pPeer = _peerTable.findBySeat( seat );
        if ( _pPeers == nullptr || pPeer == nullptr )
            return;
        const int32 connectionID = pPeer->_connection;
        const bool  bInline      = bytes.size() <= static_cast<size_t>( SeatSessionMessage::kMaxUnreliableState );
        if ( bInline && _stateQueue.isPending( connectionID ) == false )
        {
            (void)sendStatePiece( connectionID, NetStatePiece::make( bytes, 0 ), NetChannelType::Unreliable ); // 비신뢰 최신 값 — 못 나가면 다음 것이 덮는다
            return;
        }
        (void)_stateQueue.tryPush( connectionID, 0, sw::make_shared<vector<uint8>>( bytes ) ); // 나누어 가는 중인 큰 상태가 있으면 그 뒤를 잇는다
        flushPieces();
    }

    void SeatSessionServer::sendHeard( int32 listenerSeat, const SeatHeardBody& block )
    {
        const Peer* pPeer = _peerTable.findBySeat( listenerSeat );
        if ( _pPeers == nullptr || pPeer == nullptr )
            return;
        if ( _writer.writeMessage<SeatSessionMessage::Table, SeatSessionHeardMessage>( block ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( pPeer->_connection ) );
    }

    void SeatSessionServer::publishRecord( uint32 key, const vector<uint8>& bytes )
    {
        if ( _pPeers == nullptr )
            return;
        Record* pRecord = VectorUtil::findBy<&Record::_key>( _listRecord, key );
        if ( pRecord == nullptr )
        {
            _listRecord.push_back( Record{ {}, key } );
            pRecord = &_listRecord.back();
        }
        else if ( *pRecord->_pBytes == bytes )
        {
            return;
        }
        pRecord->_pBytes = sw::make_shared<vector<uint8>>( bytes );
        for ( const Peer& peer : _peerTable.getAll() )
        {
            if ( peer._bNeedsWelcome == SW_FALSE )
                (void)_recordQueue.tryPush( peer._connection, key, pRecord->_pBytes ); // 아직 인사 전인 연결은 `flush` 가 전부 보낸다
        }
        flushPieces();
    }

    SeatSessionClient::SeatSessionClient()
        : _state{}
        , _listRecord{}
        , _listHeard{}
        , _stateAssembly{}
        , _recordAssembly{}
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
        _stateAssembly.reset();
        _recordAssembly.reset();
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
        // 통째로 온 상태는 비신뢰 채널이라 나누어 오는 상태 사이에 끼어든다 — 모으는 중인 것을 건드리지 않는다
        vector<uint8> bytes;
        if ( body._piece.isWhole() )
            bytes = body._piece._bytes;
        else if ( _stateAssembly.tryAppend( body._piece ) == false )
            return NetHandleResult::Malformed;
        else if ( _stateAssembly.tryTake( bytes ) == false )
            return NetHandleResult::Handled; // 나머지 조각이 온다
        if ( body._sequence <= _stateSequence )
            return NetHandleResult::Handled; // 순서가 뒤바뀐 낡은 스냅샷
        _stateSequence = body._sequence;
        _state         = std::move( bytes );
        _bHasState     = SW_TRUE;
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( NetMessageKey<SeatSessionRecordMessage>, const NetMessageContext& /*context*/, const SeatRecordBody& body )
    {
        if ( _recordAssembly.tryAppend( body._piece ) == false )
            return NetHandleResult::Malformed;
        SeatRecord record{ {}, body._key };
        if ( _recordAssembly.tryTake( record._bytes ) == false )
            return NetHandleResult::Handled; // 나머지 조각이 온다
        size_t keptBytes = record._bytes.size();
        for ( const SeatRecord& kept : _listRecord )
        {
            if ( kept._key != record._key )
                keptBytes += kept._bytes.size() + sizeof( SeatRecord );
        }
        if ( keptBytes > static_cast<size_t>( NetStateDelta::getMaxSplitStateBytes() ) )
            return NetHandleResult::Malformed; // 게임이 꺼내기 전에 종류를 바꿔 가며 쌓은 것이다 — 받는 메모리를 묶는다
        SeatRecord* pKept = VectorUtil::findBy<&SeatRecord::_key>( _listRecord, record._key );
        if ( pKept != nullptr )
            *pKept = std::move( record ); // 처음 온 차례를 지킨다 — 게임이 번호를 순서대로 늘리는 레코드가 있다
        else
            _listRecord.push_back( std::move( record ) );
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( NetMessageKey<SeatSessionHeardMessage>, const NetMessageContext& /*context*/, const SeatHeardBody& body )
    {
        if ( body._bytes.empty() )
            return NetHandleResult::Malformed;
        if ( _listHeard.size() < SeatSessionMessage::kMaxQueuedVoice )
            _listHeard.push_back( body );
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

    vector<SeatHeardBody> SeatSessionClient::takeHeard()
    {
        vector<SeatHeardBody> listHeard = std::move( _listHeard );
        _listHeard.clear();
        return listHeard;
    }
} // namespace sw
