#include "pch.h"

#include "Game/Samples/Hub/MatchNet/LaneBattleNetSession.h"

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
        , _sentCount{ 0 }
        , _sentStep{ LaneBattleNetSessionInternal::kNoStepSent }
        , _serverStep{ 0 }
        , _remoteConnection{ kNoConnection }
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
        const bool bUnknown = kind > static_cast<uint32>( LaneCommandKind::SetBot );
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
        _sentCount        = 0;
        _sentStep         = LaneBattleNetSessionInternal::kNoStepSent;
        _serverStep       = 0;
        _remoteConnection = kNoConnection;
        _sinceJoin        = LaneBattleNetSessionInternal::kJoinInterval.toSecondsFloat32();
        _bStepReceived    = SW_FALSE;
    }

    bool LaneBattleNetSession::isServer() const
    {
        return _pNetSession != nullptr && _pNetSession->getPeers().isServer();
    }

    bool LaneBattleNetSession::isClient() const
    {
        return _pNetSession != nullptr && _pNetSession->getPeers().isServer() == false;
    }

    void LaneBattleNetSession::sendProgress( const vector<LaneCommand>& listLog, uint32 stepCount )
    {
        if ( isServer() == false || hasRemotePlayer() == false )
            return;
        const NetSendTarget target = NetSendTarget::connection( _remoteConnection );
        // 명령을 모두 보낸 뒤에만 걸음을 알린다 — 걸음이 앞서면 클라이언트가 명령 없이 지나친다. 창이 차면 다음 갱신에 이어 보낸다.
        while ( _sentCount < listLog.size() )
        {
            writeCommand( _writer.beginMessage<LaneBattleNetMessage::Table, LaneBattleNetMessage::Applied>(), *_pCatalog, listLog[_sentCount] );
            if ( _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) == 0 )
                return;
            ++_sentCount;
        }
        if ( stepCount == _sentStep )
            return;
        _writer.beginMessage<LaneBattleNetMessage::Table, LaneBattleNetMessage::Step>().writeUint32( stepCount );
        if ( _writer.send( _pNetSession->getPeers(), target, NetSendMode::failOnFull() ) != 0 )
            _sentStep = stepCount;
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
        if ( hasRemotePlayer() )
            return NetHandleResult::Handled; // 자리가 찼거나 다시 온 요청이다
        _remoteConnection = context._connectionID;
        _sentCount        = 0;
        _sentStep         = LaneBattleNetSessionInternal::kNoStepSent;
        SW_LOG_INFO_ID( "LaneBattleNet.PeerJoined", "[LaneBattleNet] connection %# took the remote seat", context._connectionID );
        return NetHandleResult::Handled;
    }

    NetHandleResult LaneBattleNetSession::receive( LaneBattleNetMessage::Command, const NetMessageContext& context, BitReader& body )
    {
        LaneCommand command;
        if ( readCommand( body, *_pCatalog, command ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        // 자리 없는 연결의 명령과 봇 전환(클라이언트가 시킬 일이 아니다)은 버린다
        const bool bSeated = context._connectionID == _remoteConnection;
        if ( bSeated && command._kind != LaneCommandKind::SetBot )
            _listReceived.push_back( command );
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
        if ( connectionID != _remoteConnection )
            return;
        _remoteConnection = kNoConnection;
        SW_LOG_INFO_ID( "LaneBattleNet.PeerLeft", "[LaneBattleNet] connection %# left the match world", connectionID );
    }
} // namespace sw
