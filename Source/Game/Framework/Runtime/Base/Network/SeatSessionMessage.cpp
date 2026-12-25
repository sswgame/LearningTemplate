#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Compression/VoiceChatFormat.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    namespace
    {
        struct SeatSessionMessageInternal
        {
            static void writeBytes( BitWriter& writer, const vector<uint8>& bytes ) { writer.writeBlob( bytes.data(), static_cast<int32>( bytes.size() ) ); }
        };
    } // namespace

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
            BitWriter& writer   = _writer.beginMessage<SeatSessionMessage::Table, SeatSessionMessage::Welcome>();
            writer.writeVarUint( static_cast<uint32>( peer._seat - SeatSessionMessage::kNoSeat ) );
            (void)_writer.send( *_pPeers, NetSendTarget::connection( peer._connectionID ) );
            for ( const SeatRecord& record : _listRecord )
            {
                sendRecord( peer._connectionID, record );
            }
        }
    }

    NetHandleResult SeatSessionServer::receive( SeatSessionMessage::Input, const NetMessageContext& context, BitReader& body )
    {
        SeatInput input;
        input._move._x    = body.readFiniteFloat();
        input._move._y    = body.readFiniteFloat();
        input._yaw        = body.readFiniteFloat();
        input._pitch      = body.readFiniteFloat();
        input._buttonMask = body.readVarUint<uint32>();
        input._sequence   = body.readVarUint<uint32>();
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        const bool bSaneAim = MathUtil::abs( input._yaw ) <= SeatSessionMessage::kMaxAimAngle && MathUtil::abs( input._pitch ) <= SeatSessionMessage::kMaxAimAngle;
        if ( bSaneAim == false )
            return NetHandleResult::Malformed;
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

    NetHandleResult SeatSessionServer::receive( SeatSessionMessage::Action, const NetMessageContext& context, BitReader& body )
    {
        const uint32 action   = body.readVarUint<uint32>();
        const uint32 argument = body.readVarUint<uint32>();
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        const Peer* pPeer   = findPeerByConnection( context._connectionID );
        const bool  bRoom   = _listAction.size() < SeatSessionMessage::kMaxQueuedActions;
        const bool  bSeated = pPeer != nullptr && pPeer->_seat != SeatSessionMessage::kNoSeat;
        if ( bSeated == false || bRoom == false )
            return NetHandleResult::Handled;
        _listAction.push_back( SeatAction{ pPeer->_seat, static_cast<int32>( argument ), action } );
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionServer::receive( SeatSessionMessage::Voice, const NetMessageContext& context, BitReader& body )
    {
        SeatVoiceBlock block;
        block._sequence = body.readVarUint<uint32>();
        if ( body.readBlob( block._bytes, static_cast<int32>( VoiceChatFormat::kMaxPacketBytes ) ) == false )
            return NetHandleResult::Malformed;
        if ( body.readEnd() == false || block._bytes.empty() )
            return NetHandleResult::Malformed;
        Peer* pPeer = findPeerByConnection( context._connectionID );
        if ( pPeer == nullptr || pPeer->_seat == SeatSessionMessage::kNoSeat )
            return NetHandleResult::Handled;
        if ( block._sequence <= pPeer->_voiceSequence )
            return NetHandleResult::Handled; // 중복 · 뒤바뀐 낡은 패킷
        const bool bRoom = pPeer->_voiceBudget >= 1.0f && _listVoice.size() < SeatSessionMessage::kMaxQueuedVoice;
        if ( bRoom == false )
            return NetHandleResult::Handled;
        pPeer->_voiceBudget -= 1.0f;
        pPeer->_voiceSequence = block._sequence;
        block._seat           = pPeer->_seat;
        block._epoch          = pPeer->_voiceEpoch;
        _listVoice.push_back( std::move( block ) );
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
        const NetChannelKind channel = size > SeatSessionMessage::kMaxUnreliableState ? NetChannelKind::ReliableOrdered : NetChannelKind::Unreliable;
        for ( Peer& peer : _listPeer )
        {
            if ( peer._seat != seat )
                continue;
            BitWriter& writer = _writer.beginMessage<SeatSessionMessage::Table, SeatSessionMessage::State>( channel );
            writer.writeVarUint( ++peer._stateSequence );
            SeatSessionMessageInternal::writeBytes( writer, bytes );
            (void)_writer.send( *_pPeers, NetSendTarget::connection( peer._connectionID ) );
        }
        return true;
    }

    void SeatSessionServer::sendHeard( int32 listenerSeat, const SeatVoiceBlock& block )
    {
        const Peer* pPeer = findPeerBySeat( listenerSeat );
        if ( _pPeers == nullptr || pPeer == nullptr )
            return;
        BitWriter& writer = _writer.beginMessage<SeatSessionMessage::Table, SeatSessionMessage::Heard>();
        writer.writeVarUint( static_cast<uint32>( block._seat ) );
        writer.writeVarUint( block._epoch );
        writer.writeVarUint( block._sequence );
        writer.writeVarUint( static_cast<uint32>( MathUtil::clamp( block._gain, 0.0f, 1.0f ) * static_cast<float32>( SeatSessionMessage::kFullGainByte ) ) );
        SeatSessionMessageInternal::writeBytes( writer, block._bytes );
        (void)_writer.send( *_pPeers, NetSendTarget::connection( pPeer->_connectionID ) );
    }

    void SeatSessionServer::sendRecord( int32 connectionID, const SeatRecord& record )
    {
        BitWriter& writer = _writer.beginMessage<SeatSessionMessage::Table, SeatSessionMessage::Record>();
        writer.writeVarUint( record._key );
        SeatSessionMessageInternal::writeBytes( writer, record._bytes );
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

    NetHandleResult SeatSessionClient::receive( SeatSessionMessage::Welcome, const NetMessageContext& /*context*/, BitReader& body )
    {
        const uint32 biasedSeat = body.readVarUint<uint32>();
        if ( body.readEnd() == false || biasedSeat > static_cast<uint32>( SeatSessionMessage::kMaxSeatCount ) )
            return NetHandleResult::Malformed;
        _seat = static_cast<int32>( biasedSeat ) + SeatSessionMessage::kNoSeat;
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( SeatSessionMessage::State, const NetMessageContext& /*context*/, BitReader& body )
    {
        const uint32  sequence = body.readVarUint<uint32>();
        vector<uint8> bytes;
        if ( body.readBlob( bytes, SeatSessionMessage::kMaxStateBytes ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        if ( sequence <= _stateSequence )
            return NetHandleResult::Handled; // 순서가 뒤바뀐 낡은 스냅샷
        _stateSequence = sequence;
        _state         = std::move( bytes );
        _bHasState     = SW_TRUE;
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( SeatSessionMessage::Record, const NetMessageContext& /*context*/, BitReader& body )
    {
        SeatRecord record;
        record._key = body.readVarUint<uint32>();
        if ( body.readBlob( record._bytes, SeatSessionMessage::kMaxRecordBytes ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        SeatRecord* pRecord = VectorUtil::findBy<&SeatRecord::_key>( _listRecord, record._key );
        if ( pRecord != nullptr )
            *pRecord = std::move( record );
        else if ( _listRecord.size() < SeatSessionMessage::kMaxRecordKeys )
            _listRecord.push_back( std::move( record ) );
        return NetHandleResult::Handled;
    }

    NetHandleResult SeatSessionClient::receive( SeatSessionMessage::Heard, const NetMessageContext& /*context*/, BitReader& body )
    {
        SeatVoiceBlock block;
        const uint32   seat = body.readVarUint<uint32>();
        block._epoch        = body.readVarUint<uint32>();
        block._sequence     = body.readVarUint<uint32>();
        const uint32 gain   = body.readVarUint<uint32>();
        if ( body.readBlob( block._bytes, static_cast<int32>( VoiceChatFormat::kMaxPacketBytes ) ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        const bool bInRange = seat < static_cast<uint32>( SeatSessionMessage::kMaxSeatCount ) && gain <= SeatSessionMessage::kFullGainByte;
        if ( bInRange == false || block._bytes.empty() )
            return NetHandleResult::Malformed;
        block._seat = static_cast<int32>( seat );
        block._gain = static_cast<float32>( gain ) / static_cast<float32>( SeatSessionMessage::kFullGainByte );
        if ( _listHeard.size() < SeatSessionMessage::kMaxQueuedVoice )
            _listHeard.push_back( std::move( block ) );
        return NetHandleResult::Handled;
    }

    uint32 SeatSessionClient::sendInput( const SeatInput& input )
    {
        if ( _pPeers == nullptr || _seat == SeatSessionMessage::kNoSeat )
            return 0;
        BitWriter& writer = _writer.beginMessage<SeatSessionMessage::Table, SeatSessionMessage::Input>();
        writer.writeFloat( input._move._x );
        writer.writeFloat( input._move._y );
        writer.writeFloat( input._yaw );
        writer.writeFloat( input._pitch );
        writer.writeVarUint( input._buttonMask );
        writer.writeVarUint( ++_inputSequence );
        (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 비신뢰 최신 값 — 못 나가면 다음 틱 것이 덮는다
        return _inputSequence;
    }

    void SeatSessionClient::sendAction( uint32 action, int32 argument )
    {
        if ( _pPeers == nullptr || _seat == SeatSessionMessage::kNoSeat )
            return;
        BitWriter& writer = _writer.beginMessage<SeatSessionMessage::Table, SeatSessionMessage::Action>();
        writer.writeVarUint( action );
        writer.writeVarUint( static_cast<uint32>( argument ) );
        (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 끊겼으면 보낼 곳이 없다
    }

    void SeatSessionClient::sendVoice( const vector<uint8>& bytes )
    {
        const bool bSeated = _pPeers != nullptr && _seat != SeatSessionMessage::kNoSeat;
        const bool bSized  = bytes.empty() == false && bytes.size() <= VoiceChatFormat::kMaxPacketBytes;
        if ( bSeated == false || bSized == false )
            return;
        BitWriter& writer = _writer.beginMessage<SeatSessionMessage::Table, SeatSessionMessage::Voice>();
        writer.writeVarUint( ++_voiceSequence );
        SeatSessionMessageInternal::writeBytes( writer, bytes );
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
