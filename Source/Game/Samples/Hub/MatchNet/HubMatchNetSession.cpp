#include "pch.h"

#include "Game/Samples/Hub/MatchNet/HubMatchNetSession.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Net/Network/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    namespace
    {
        constexpr size_t kMaxPendingSeaInput  = 64;
        constexpr size_t kMaxPendingRaidInput = 64;

        /**
         * @brief 판 상태를 보내는 방식입니다. 도는 판은 다음 상태가 앞 것을 대신하므로 뒤처진 클라이언트의 창이 차도 연결을 닫지 않는다.
         * @details 마지막 상태(@p bFinal)는 대신할 다음 것이 없어 신뢰 창 전체를 쓴다. 그것도 차면 연결을 닫는다 — 결과를 못 받은 채 끝나지 않는 판을 보고 있게 두지 않는다.
         */
        NetSendMode chooseSendMode( bool bFinal )
        { return bFinal ? NetSendMode{} : NetSendMode::failOnFull(); }
    } // namespace

    HubMatchNetSession::HubMatchNetSession()
        : _handlerSubscription{}
        , _pNetSession{ nullptr }
        , _writer{}
        , _remoteZone{}
        , _remoteMech{}
        , _remoteHorror{}
        , _remoteSea{}
        , _remoteRaid{}
        , _listSeaInput{}
        , _listRaidInput{}
        , _listRaidSeat{}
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
        _remoteRaid.reset();
        _listSeaInput.clear();
        _listRaidInput.clear();
        _listRaidSeat.clear();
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

    void HubMatchNetSession::sendZone( const BattleRoyaleZone& zone, bool bFinal )
    {
        if ( canSend() == false )
            return;
        BitWriter& writer = _writer.beginMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Zone>();
        if ( zone.writeState( writer ) == false )
        {
            SW_LOG_ERROR_ID( "HubMatchNet.ZoneOutOfRange", "[HubMatchNet] a zone value is outside its declared range - the zone message is not sent" );
            return;
        }
        (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::all(), chooseSendMode( bFinal ) );
    }

    void HubMatchNetSession::sendMech( const MechArenaSnapshot& snapshot, bool bFinal )
    {
        // 범위 밖 값이면 코덱이 오류를 남기고 false 다(보내지 않는다).
        if ( canSend() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Mech>( snapshot ) )
            (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::all(), chooseSendMode( bFinal ) );
    }

    void HubMatchNetSession::sendHorror( const AsymmetricHorrorSnapshot& snapshot, bool bFinal )
    {
        if ( canSend() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Horror>( snapshot ) )
            (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::all(), chooseSendMode( bFinal ) );
    }

    void HubMatchNetSession::sendSea( int32 connectionID, const SeaVoyageSnapshot& snapshot, bool bFinal )
    {
        if ( canSend() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Sea>( snapshot ) )
            (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::connection( connectionID ), chooseSendMode( bFinal ) );
    }

    void HubMatchNetSession::collectInWorld( vector<int32>& outListConnection ) const
    {
        outListConnection.clear();
        if ( canSend() )
            _pNetSession->getPeers().collectInWorld( outListConnection );
    }

    bool HubMatchNetSession::sendSeaInput( const SeaCrewInput& input )
    {
        return isClient() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::SeaInput>( input ) &&
               _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( 0 ), NetSendMode::failOnFull() ) > 0;
    }

    void HubMatchNetSession::takeSeaInputs( vector<HubSeaCrewInput>& outListInput )
    {
        outListInput.clear();
        outListInput.swap( _listSeaInput );
    }

    void HubMatchNetSession::sendRaid( BossRaidSnapshot snapshot, const vector<uint32>& listInputAck, bool bFinal )
    {
        const int32   memberCount = static_cast<int32>( listInputAck.size() );
        vector<int32> listConnection;
        collectInWorld( listConnection );
        for ( const int32 connectionID : listConnection )
        {
            const RaidSeat* pSeat = VectorUtil::findBy<&RaidSeat::_connection>( _listRaidSeat, connectionID );
            // 0 번은 호스트다. 빈 번호 가운데 가장 앞을 준다
            for ( int32 member = 1; member < memberCount && pSeat == nullptr; ++member )
            {
                if ( isRaidMemberSeated( member ) )
                    continue;
                _listRaidSeat.push_back( RaidSeat{ connectionID, member } );
                pSeat = &_listRaidSeat.back();
                SW_LOG_INFO_ID( "HubMatchNet.RaidSeated", "[HubMatchNet] connection %# takes raid member %#", connectionID, member );
            }
            snapshot._localMember = pSeat != nullptr ? pSeat->_member : BossRaidSnapshot::kNoMember;
            snapshot._inputAck    = pSeat != nullptr && pSeat->_member < memberCount ? listInputAck[static_cast<size_t>( pSeat->_member )] : 0u;
            if ( _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::Raid>( snapshot ) )
                (void)_writer.send( _pNetSession->getPeers(), NetSendTarget::connection( connectionID ), chooseSendMode( bFinal ) );
        }
    }

    bool HubMatchNetSession::isRaidMemberSeated( int32 member ) const
    {
        return VectorUtil::findBy<&RaidSeat::_member>( _listRaidSeat, member ) != nullptr;
    }

    bool HubMatchNetSession::sendRaidInput( const BossRaidMemberInput& input )
    {
        return isClient() && _writer.writeMessage<HubMatchNetMessage::Table, HubMatchNetMessage::RaidInput>( input ) &&
               _writer.send( _pNetSession->getPeers(), NetSendTarget::connection( 0 ), NetSendMode::failOnFull() ) > 0;
    }

    void HubMatchNetSession::takeRaidInputs( vector<HubRaidMemberInput>& outListInput )
    {
        outListInput.clear();
        outListInput.swap( _listRaidInput );
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::RaidInput, const NetMessageContext& context, const BossRaidMemberInput& body )
    {
        // 자리 없는 연결(구경 · 아직 판을 받지 못함)의 조작은 버린다. 상한을 넘는 것도 버린다(다음 조작이 지금 값을 다시 싣는다).
        const RaidSeat* const pSeat = VectorUtil::findBy<&RaidSeat::_connection>( _listRaidSeat, context._connectionID );
        if ( pSeat != nullptr && _listRaidInput.size() < kMaxPendingRaidInput )
            _listRaidInput.push_back( HubRaidMemberInput{ body, pSeat->_member } );
        return NetHandleResult::Handled;
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::Raid, const NetMessageContext& /*context*/, const BossRaidSnapshot& body )
    {
        _remoteRaid = body;
        return NetHandleResult::Handled;
    }

    NetHandleResult HubMatchNetSession::receive( HubMatchNetMessage::SeaInput, const NetMessageContext& context, const SeaCrewInput& body )
    {
        // 판이 꺼내지 않는 동안 쌓이지 않게 상한을 넘는 것은 버린다(다음 입력이 지금 값을 다시 싣는다).
        if ( _listSeaInput.size() < kMaxPendingSeaInput )
            _listSeaInput.push_back( HubSeaCrewInput{ body, context._connectionID, SW_FALSE } );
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
        _remoteRaid.reset();
        _listSeaInput.clear();
        _listRaidInput.clear();
        _listRaidSeat.clear();
    }

    void HubMatchNetSession::onPeerLeftWorld( int32 connectionID )
    {
        SW_LOG_INFO_ID( "HubMatchNet.PeerLeft", "[HubMatchNet] connection %# left the match world", connectionID );
        const RaidSeat* const pSeat = VectorUtil::findBy<&RaidSeat::_connection>( _listRaidSeat, connectionID );
        if ( pSeat != nullptr )
        {
            // 떠난 사람의 공격대원은 판이 동료 판단에 돌려준다(`isRaidMemberSeated`). 아직 꺼내지 않은 조작이 그 자리를 다시 사람 몫으로 만들지 않게 함께 버린다
            (void)VectorUtil::removeIf( _listRaidInput, [member = pSeat->_member]( const HubRaidMemberInput& remote )
            { return remote._member == member; } );
            (void)VectorUtil::removeSingleBy<&RaidSeat::_connection>( _listRaidSeat, connectionID );
        }
        // 떠난 선원이 잡고 있던 축만 놓는다. 이 알림은 상한과 무관하게 싣는다 — 버리면 배가 떠난 사람의 키로 계속 돈다
        (void)VectorUtil::removeIf( _listSeaInput, [connectionID]( const HubSeaCrewInput& remote )
        { return remote._connection == connectionID; } );
        _listSeaInput.push_back( HubSeaCrewInput{ SeaCrewInput{}, connectionID, SW_TRUE } );
    }
} // namespace sw
