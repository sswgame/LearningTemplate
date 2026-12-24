#include "pch.h"

#include "Game/Samples/Hub/MatchNet/LaneBattleNetSession.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Net/Network/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct LaneBattleNetSessionInternal
        {
            static constexpr int32    kKindBits      = 4;
            static constexpr Duration kJoinInterval  = Duration::fromMilliseconds( 1000 );
            static constexpr uint32   kNoStepSent    = 0xFFFFFFFFu;
            static constexpr int32    kServerAddress = 0; ///< 클라이언트가 보는 서버의 연결 번호

            /** @brief 종류마다 `_id` 가 가리키는 목록의 번호 + 1 입니다. 목록이 없는 종류 · 없는 id 는 0 입니다. */
            template <typename TDef>
            static uint32 findCode( const vector<TDef>& listDef, const hashed_string& id )
            {
                for ( size_t index = 0; index < listDef.size(); ++index )
                {
                    if ( listDef[index]._id == id )
                        return static_cast<uint32>( index ) + 1;
                }
                return 0;
            }

            template <typename TDef>
            static bool readID( const vector<TDef>& listDef, uint32 code, hashed_string& outID )
            {
                if ( code == 0 )
                    return true;
                if ( code > listDef.size() )
                    return false;
                outID = listDef[code - 1]._id;
                return true;
            }
        };
    } // namespace

    LaneBattleNetSession::LaneBattleNetSession()
        : _handlerSubscription{}
        , _pNetSession{ nullptr }
        , _pCatalog{ nullptr }
        , _writer{}
        , _listReceived{}
        , _listSeat{}
        , _serverStep{ 0 }
        , _seatChampion{ kNoLaneIndex }
        , _sinceJoin{ LaneBattleNetSessionInternal::kJoinInterval.toSecondsFloat32() }
        , _bStepReceived{ SW_FALSE }
    {
    }

    LaneBattleNetSession::~LaneBattleNetSession() = default;

    void LaneBattleNetSession::writeCommand( BitWriter& writer, const LaneBattleCatalog& catalog, const LaneCommand& command )
    {
        uint32 code = 0;
        if ( command._kind == LaneCommandKind::Draft )
            code = LaneBattleNetSessionInternal::findCode( catalog.getChampions().getAll(), command._id );
        else if ( command._kind == LaneCommandKind::Buy || command._kind == LaneCommandKind::Sell )
            code = LaneBattleNetSessionInternal::findCode( catalog.getItems().getAll(), command._id );
        writer.writeBits( static_cast<uint32>( command._kind ), LaneBattleNetSessionInternal::kKindBits );
        writer.writeUint32( static_cast<uint32>( command._champion ) );
        writer.writeUint32( static_cast<uint32>( command._slot ) );
        writer.writeUint32( static_cast<uint32>( command._value ) );
        writer.writeFloat( command._point._x );
        writer.writeFloat( command._point._y );
        writer.writeUint32( code );
        writer.writeUint32( command._step );
    }

    bool LaneBattleNetSession::readCommand( BitReader& reader, const LaneBattleCatalog& catalog, LaneCommand& outCommand )
    {
        LaneCommand  command;
        const uint32 kind   = reader.readBits( LaneBattleNetSessionInternal::kKindBits );
        command._champion   = static_cast<int32>( reader.readUint32() );
        command._slot       = static_cast<int32>( reader.readUint32() );
        command._value      = static_cast<int32>( reader.readUint32() );
        command._point._x   = reader.readFiniteFloat();
        command._point._y   = reader.readFiniteFloat();
        const uint32 code   = reader.readUint32();
        command._step       = reader.readUint32();
        const bool bUnknown = kind > static_cast<uint32>( LaneCommandKind::Guard );
        if ( reader.hasFailed() || bUnknown )
            return false;
        command._kind   = static_cast<LaneCommandKind>( kind );
        bool bKnownCode = code == 0;
        if ( command._kind == LaneCommandKind::Draft )
            bKnownCode = LaneBattleNetSessionInternal::readID( catalog.getChampions().getAll(), code, command._id );
        else if ( command._kind == LaneCommandKind::Buy || command._kind == LaneCommandKind::Sell )
            bKnownCode = LaneBattleNetSessionInternal::readID( catalog.getItems().getAll(), code, command._id );
        if ( bKnownCode == false )
            return false;
        outCommand = command;
        return true;
    }

    bool LaneBattleNetSession::open( const LaneBattleCatalog& catalog )
    {
        close();
        _pCatalog                              = &catalog;
        NetSessionSubsystem* const pNetSession = game::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession == nullptr || pNetSession->isActive() == false )
            return true; // 혼자 하는 판이다
        _handlerSubscription = pNetSession->getRouter().registerHandler( this );
        if ( _handlerSubscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "LaneBattleNet.HandlerTaken", "[LaneBattleNet] the lane battle message range is taken by another handler - the network match cannot start" );
            return false;
        }
        _pNetSession = pNetSession;
        return true;
    }

    void LaneBattleNetSession::close()
    {
        _handlerSubscription.reset();
        _pNetSession = nullptr;
        reset();
    }

    void LaneBattleNetSession::reset()
    {
        _listReceived.clear();
        _listSeat.clear();
        _serverStep    = 0;
        _seatChampion  = kNoLaneIndex;
        _sinceJoin     = LaneBattleNetSessionInternal::kJoinInterval.toSecondsFloat32();
        _bStepReceived = SW_FALSE;
    }

    bool LaneBattleNetSession::isServer() const
    {
        return _pNetSession != nullptr && _pNetSession->getPeers().isServer();
    }

    bool LaneBattleNetSession::isClient() const
    {
        return _pNetSession != nullptr && _pNetSession->getPeers().isServer() == false;
    }

    int32 LaneBattleNetSession::findSeatChampion( int32 order, int32 teamSize )
    {
        // 0 번은 호스트다. 원격 자리는 팀 1 첫 챔피언부터 두 팀을 번갈아 채운다.
        if ( order < 0 || order >= teamSize * LaneBattleMatch::kTeamCount - 1 )
            return kNoLaneIndex;
        return order % 2 == 0 ? teamSize + order / 2 : ( order + 1 ) / 2;
    }

    bool LaneBattleNetSession::isSeated( int32 champion ) const
    {
        for ( const Seat& seat : _listSeat )
        {
            if ( seat._champion == champion )
                return true;
        }
        return false;
    }

    void LaneBattleNetSession::sendProgress( const vector<LaneCommand>& listLog, uint32 stepCount )
    {
        if ( isServer() == false )
            return;
        for ( Seat& seat : _listSeat )
        {
            const NetSendTarget target = NetSendTarget::connection( seat._connection );
            if ( seat._bAnnounced == SW_FALSE )
            {
                _writer.beginMessage<LaneBattleNetMessage::Table, LaneBattleNetMessage::Seat>().writeUint32( static_cast<uint32>( seat._champion ) );
                if ( _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) == 0 )
                    continue;
                seat._bAnnounced = SW_TRUE;
            }
            // 명령을 모두 보낸 뒤에만 걸음을 알린다 — 걸음이 앞서면 클라이언트가 명령 없이 지나친다. 창이 차면 다음 갱신에 이어 보낸다.
            bool bSentAll = true;
            while ( bSentAll && seat._sentCount < listLog.size() )
            {
                writeCommand( _writer.beginMessage<LaneBattleNetMessage::Table, LaneBattleNetMessage::Applied>(), *_pCatalog, listLog[seat._sentCount] );
                bSentAll = _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) != 0;
                seat._sentCount += bSentAll ? 1 : 0;
            }
            if ( bSentAll == false || stepCount == seat._sentStep )
                continue;
            _writer.beginMessage<LaneBattleNetMessage::Table, LaneBattleNetMessage::Step>().writeUint32( stepCount );
            if ( _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) != 0 )
                seat._sentStep = stepCount;
        }
    }

    void LaneBattleNetSession::requestJoin( float32 deltaSeconds )
    {
        if ( isClient() == false || _bStepReceived == SW_TRUE )
            return;
        _sinceJoin += deltaSeconds;
        if ( _sinceJoin < LaneBattleNetSessionInternal::kJoinInterval.toSecondsFloat32() )
            return;
        (void)_writer.beginMessage<LaneBattleNetMessage::Table, LaneBattleNetMessage::Join>();
        if ( _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( LaneBattleNetSessionInternal::kServerAddress ) ) != 0 )
            _sinceJoin = 0.0f;
    }

    bool LaneBattleNetSession::sendCommand( const LaneCommand& command )
    {
        if ( isClient() == false )
            return false;
        writeCommand( _writer.beginMessage<LaneBattleNetMessage::Table, LaneBattleNetMessage::Command>(), *_pCatalog, command );
        return _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( LaneBattleNetSessionInternal::kServerAddress ) ) != 0;
    }

    void LaneBattleNetSession::takeCommands( vector<LaneCommand>& outListCommand )
    {
        outListCommand = std::move( _listReceived );
        _listReceived.clear();
    }

    NetHandleResult LaneBattleNetSession::receive( LaneBattleNetMessage::Join, const NetMessageContext& context, BitReader& body )
    {
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        for ( const Seat& seat : _listSeat )
        {
            if ( seat._connection == context._connectionID )
                return NetHandleResult::Handled; // 다시 온 요청이다
        }
        const int32 teamSize = _pCatalog->getRules()._teamSize;
        for ( int32 order = 0; findSeatChampion( order, teamSize ) != kNoLaneIndex; ++order )
        {
            const int32 champion = findSeatChampion( order, teamSize );
            if ( isSeated( champion ) )
                continue;
            Seat seat;
            seat._connection = context._connectionID;
            seat._champion   = champion;
            seat._sentStep   = LaneBattleNetSessionInternal::kNoStepSent;
            _listSeat.push_back( seat );
            SW_LOG_INFO_ID( "LaneBattleNet.PeerJoined", "[LaneBattleNet] connection %# took the remote seat of champion %#", context._connectionID, champion );
            break;
        }
        return NetHandleResult::Handled; // 자리가 다 찼으면 앉히지 않는다
    }

    NetHandleResult LaneBattleNetSession::receive( LaneBattleNetMessage::Command, const NetMessageContext& context, BitReader& body )
    {
        LaneCommand command;
        if ( readCommand( body, *_pCatalog, command ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        // 자리 없는 연결의 명령과 봇 전환(클라이언트가 시킬 일이 아니다)은 버린다. 챔피언 번호는 연결의 자리로 정하고 받은 값은 버린다.
        for ( const Seat& seat : _listSeat )
        {
            if ( seat._connection != context._connectionID || command._kind == LaneCommandKind::SetBot )
                continue;
            command._champion = seat._champion;
            _listReceived.push_back( command );
        }
        return NetHandleResult::Handled;
    }

    NetHandleResult LaneBattleNetSession::receive( LaneBattleNetMessage::Seat, const NetMessageContext& /*context*/, BitReader& body )
    {
        const uint32 champion = body.readUint32();
        if ( body.readEnd() == false || champion >= static_cast<uint32>( _pCatalog->getRules()._teamSize * LaneBattleMatch::kTeamCount ) )
            return NetHandleResult::Malformed;
        _seatChampion = static_cast<int32>( champion );
        return NetHandleResult::Handled;
    }

    NetHandleResult LaneBattleNetSession::receive( LaneBattleNetMessage::Applied, const NetMessageContext& /*context*/, BitReader& body )
    {
        LaneCommand command;
        const bool  bRead = readCommand( body, *_pCatalog, command ) && body.readEnd();
        if ( bRead == false || command._step > kMaxStep )
            return NetHandleResult::Malformed;
        _listReceived.push_back( command );
        return NetHandleResult::Handled;
    }

    NetHandleResult LaneBattleNetSession::receive( LaneBattleNetMessage::Step, const NetMessageContext& /*context*/, BitReader& body )
    {
        const uint32 stepCount = body.readUint32();
        if ( body.readEnd() == false || stepCount > kMaxStep )
            return NetHandleResult::Malformed;
        _serverStep    = stepCount;
        _bStepReceived = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void LaneBattleNetSession::onWorldOpened( uint32 /*generation*/ )
    {
        reset();
    }

    void LaneBattleNetSession::onPeerLeftWorld( int32 connectionID )
    {
        const auto isGone = [connectionID]( const Seat& seat )
        { return seat._connection == connectionID; };
        if ( VectorUtil::removeIf( _listSeat, isGone ) > 0 )
            SW_LOG_INFO_ID( "LaneBattleNet.PeerLeft", "[LaneBattleNet] connection %# left the match world", connectionID );
    }
} // namespace sw
