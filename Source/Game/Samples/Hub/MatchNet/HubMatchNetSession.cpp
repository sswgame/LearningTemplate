#include "pch.h"

#include "Game/Samples/Hub/MatchNet/HubMatchNetSession.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"

#include "Engine/Net/Network/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    namespace
    {
        constexpr size_t kMaxPendingSeaInput = 64;
    } // namespace

    HubMatchNetSession::HubMatchNetSession()
        : _handlerSubscription{}
        , _pNetSession{ nullptr }
        , _writer{}
        , _remoteZone{}
        , _remoteMech{}
        , _remoteHorror{}
        , _remoteSea{}
        , _listSeaInput{}
        , _sinceSend{ 0.0f }
        , _bZoneReceived{ SW_FALSE }
    {
    }

    HubMatchNetSession::~HubMatchNetSession() = default;

    bool HubMatchNetSession::open()
    {
        close();
        NetSessionSubsystem* const pNetSession = game::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession == nullptr || pNetSession->isActive() == false )
            return true; // 혼자 하는 판이다
        _handlerSubscription = pNetSession->getRouter().registerHandler( this );
        if ( _handlerSubscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "HubMatchNet.HandlerTaken", "[HubMatchNet] the match state message range is taken by another handler - the network match cannot start" );
            return false;
        }
        _pNetSession = pNetSession;
        return true;
    }

    void HubMatchNetSession::close()
    {
        _handlerSubscription.reset();
        _pNetSession   = nullptr;
        _sinceSend     = 0.0f;
        _bZoneReceived = SW_FALSE;
        _remoteMech.reset();
        _remoteHorror.reset();
        _remoteSea.reset();
        _listSeaInput.clear();
    }

    bool HubMatchNetSession::isClient() const
    {
        return _pNetSession != nullptr && _pNetSession->getPeers().isServer() == false;
    }

    bool HubMatchNetSession::canSend() const
    {
        if ( _pNetSession == nullptr )
            return false;
        const INetPeers& peers = _pNetSession->getPeers();
        return peers.isServer() && peers.getInWorldCount() > 0;
    }

    bool HubMatchNetSession::consumeSendTurn( float32 deltaSeconds, Duration interval, bool bFinal )
    {
        _sinceSend += deltaSeconds;
        if ( canSend() == false )
            return false;
        if ( _sinceSend < interval.toSecondsFloat32() && bFinal == false )
            return false;
        _sinceSend = 0.0f;
        return true;
    }

    void HubMatchNetSession::sendZone( const BattleRoyaleZone& zone )
    {
        if ( canSend() == false )
            return;
        BitWriter& writer = _writer.beginMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Zone>();
        if ( zone.writeState( writer ) == false )
        {
            SW_LOG_ERROR_ID( "HubMatchNet.ZoneOutOfRange", "[HubMatchNet] a zone value is outside its declared range - the zone message is not sent" );
            return;
        }
        (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::all(), NetSendMode::failOnFull() ); // 다음 상태가 앞 것을 대신하므로 뒤처진 클라이언트의 창이 차도 연결을 닫지 않는다
    }

    void HubMatchNetSession::sendMech( const MechArenaSnapshot& snapshot )
    {
        // 범위 밖 값이면 코덱이 오류를 남기고 false 다(보내지 않는다).
        if ( canSend() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Mech>( snapshot ) )
            (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::all(), NetSendMode::failOnFull() );
    }

    void HubMatchNetSession::sendHorror( const AsymmetricHorrorSnapshot& snapshot )
    {
        if ( canSend() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Horror>( snapshot ) )
            (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::all(), NetSendMode::failOnFull() );
    }

    void HubMatchNetSession::sendSea( const SeaVoyageSnapshot& snapshot )
    {
        if ( canSend() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Sea>( snapshot ) )
            (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::all(), NetSendMode::failOnFull() );
    }

    void HubMatchNetSession::sendSeaInput( const SeaCrewInput& input )
    {
        if ( isClient() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::SeaInput>( input ) )
            (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::connection( 0 ), NetSendMode::failOnFull() );
    }

    void HubMatchNetSession::takeSeaInputs( vector<SeaCrewInput>& outListInput )
    {
        outListInput.clear();
        outListInput.swap( _listSeaInput );
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::SeaInput, const NetMessageContext& /*context*/, const SeaCrewInput& body )
    {
        // 판이 꺼내지 않는 동안 쌓이지 않게 상한을 넘는 것은 버린다(다음 입력이 지금 값을 다시 싣는다).
        if ( _listSeaInput.size() < kMaxPendingSeaInput )
            _listSeaInput.push_back( body );
        return NetHandleResult::Handled;
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::Sea, const NetMessageContext& /*context*/, const SeaVoyageSnapshot& body )
    {
        _remoteSea = body;
        return NetHandleResult::Handled;
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::Zone, const NetMessageContext& /*context*/, BitReader& body )
    {
        // 서버 → 클라이언트 한 방향이라 보낸 쪽은 서버 하나뿐이다
        if ( _remoteZone.has_value() == false )
            return NetHandleResult::Handled; // 이 판에는 자기장이 없다(본이 없으면 읽을 설정이 없다)
        BattleRoyaleZone zone = *_remoteZone;
        if ( zone.readState( body ) == false || body.readEnd() == false )
            return NetHandleResult::Malformed;
        _remoteZone    = std::move( zone );
        _bZoneReceived = SW_TRUE;
        return NetHandleResult::Handled;
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::Mech, const NetMessageContext& /*context*/, const MechArenaSnapshot& body )
    {
        _remoteMech = body;
        return NetHandleResult::Handled;
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::Horror, const NetMessageContext& /*context*/, const AsymmetricHorrorSnapshot& body )
    {
        _remoteHorror = body;
        return NetHandleResult::Handled;
    }

    void HubMatchNetSession::onWorldOpened( uint32 /*generation*/ )
    {
        _bZoneReceived = SW_FALSE;
        _remoteMech.reset();
        _remoteHorror.reset();
        _remoteSea.reset();
        _listSeaInput.clear();
    }

    void HubMatchNetSession::onPeerLeftWorld( int32 connectionID )
    {
        SW_LOG_INFO_ID( "HubMatchNet.PeerLeft", "[HubMatchNet] connection %# left the match world", connectionID );
        // shortcut: 선원을 연결별로 가르지 않아, 한 사람이 떠나면 축을 모두 놓는다(남은 선원의 다음 입력이 다시 싣는다). 선원마다 몸을 세울 때 연결 번호별로 든다.
        _listSeaInput.push_back( SeaCrewInput{} );
    }
} // namespace sw
