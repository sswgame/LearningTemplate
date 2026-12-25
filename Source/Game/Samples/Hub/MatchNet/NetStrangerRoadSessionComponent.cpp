#include "pch.h"

#include "Game/Samples/Hub/MatchNet/NetStrangerRoadSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Replication/NetClock.h"

namespace sw
{
    NetStrangerRoadServer::NetStrangerRoadServer()
        : _pairSet{}
        , _listSent{}
        , _listPing{}
        , _writer{}
        , _pPeers{ nullptr }
    {
    }

    void NetStrangerRoadServer::initialize( INetPeers* pPeers )
    {
        _pairSet = StrangerPairSet{};
        _listSent.clear();
        _listPing.clear();
        _pPeers = pPeers;
    }

    NetHandleResult NetStrangerRoadServer::receive( NetStrangerRoadMessage::Ping, const NetMessageContext& context, BitReader& body )
    {
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        VectorUtil::addUnique( _listPing, context._connectionID ); // 한 갱신에 연결마다 한 번(연타 간격은 `StrangerPairSet` 이 본다)
        return NetHandleResult::Handled;
    }

    void NetStrangerRoadServer::onPeerEnteredWorld( int32 connectionID )
    {
        removePeer( connectionID );
    }

    void NetStrangerRoadServer::onPeerLeftWorld( int32 connectionID )
    {
        removePeer( connectionID );
    }

    void NetStrangerRoadServer::removePeer( int32 connectionID )
    {
        (void)VectorUtil::removeSingle( _listPing, connectionID );
        (void)VectorUtil::removeSingleBy<&Sent::_connectionID>( _listSent, connectionID );
    }

    void NetStrangerRoadServer::update( const StrangerBondRules& rules, const vector<StrangerCandidate>& listCandidate, GameSeconds frameTime )
    {
        if ( _pPeers == nullptr )
            return;
        _pairSet.update( rules, listCandidate, frameTime );
        for ( const int32 connectionID : _listPing )
        {
            (void)_pairSet.ping( rules, connectionID ); // 짝 없는 · 연타 신호는 조용히 버린다
        }
        _listPing.clear();
        vector<int32> listConnection;
        _pPeers->collectInWorld( listConnection );
        for ( const int32 connectionID : listConnection )
        {
            const StrangerPartnerView view  = _pairSet.describe( connectionID );
            Sent*                     pSent = VectorUtil::findBy<&Sent::_connectionID>( _listSent, connectionID );
            if ( view == ( pSent != nullptr ? pSent->_view : StrangerPartnerView{} ) )
                continue;
            BitWriter& writer = _writer.beginMessage<NetStrangerRoadMessage::Table, NetStrangerRoadMessage::State>();
            writer.writeBool( view._bPaired );
            writer.writeVarUint( static_cast<uint64>( view._myEnergy ) );
            writer.writeVarUint( static_cast<uint64>( view._partnerEnergy ) );
            writer.writeVarUint( static_cast<uint64>( view._pingCount ) );
            if ( _writer.send( *_pPeers, NetSendTarget::connection( connectionID ) ) == 0 )
                continue; // 못 보냈으면 다음 갱신에 다시 보낸다
            if ( pSent != nullptr )
                pSent->_view = view;
            else
                _listSent.push_back( Sent{ view, connectionID } );
        }
    }

    NetStrangerRoadClient::NetStrangerRoadClient()
        : _view{}
        , _writer{}
        , _pPeers{ nullptr }
    {
    }

    void NetStrangerRoadClient::initialize( INetPeers* pPeers )
    {
        _view   = StrangerPartnerView{};
        _pPeers = pPeers;
    }

    bool NetStrangerRoadClient::sendPing()
    {
        if ( _pPeers == nullptr )
            return false;
        _writer.beginMessage<NetStrangerRoadMessage::Table, NetStrangerRoadMessage::Ping>();
        return _writer.send( *_pPeers, NetSendTarget::connection( 0 ) ) > 0;
    }

    NetHandleResult NetStrangerRoadClient::receive( NetStrangerRoadMessage::State, const NetMessageContext& /*context*/, BitReader& body )
    {
        constexpr uint32    kMaxValue = 1000000; // 에너지 · 신호 수의 받는 상한
        StrangerPartnerView view;
        view._bPaired       = body.readBool();
        view._myEnergy      = static_cast<int32>( body.readCount( kMaxValue ) );
        view._partnerEnergy = static_cast<int32>( body.readCount( kMaxValue ) );
        view._pingCount     = static_cast<int32>( body.readCount( kMaxValue ) );
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        _view = view;
        return NetHandleResult::Handled;
    }

    void NetStrangerRoadClient::onWorldOpened( uint32 /*generation*/ )
    {
        _view = StrangerPartnerView{};
    }

    NetStrangerRoadSessionComponent::NetStrangerRoadSessionComponent( GameObject& owner )
        : NetSessionComponent{ owner }
        , _server{}
        , _client{}
        , _pClock{ nullptr }
        , _lastServerTick{ 0.0 }
    {
    }

    bool NetStrangerRoadSessionComponent::ping()
    {
        return isStarted() && isServer() == false && _client.sendPing();
    }

    void NetStrangerRoadSessionComponent::onNetSessionBegin( const SceneNetContext& link, GameObjectManager& /*manager*/, const SceneIterationKey& /*key*/ )
    {
        _pClock                      = &link._pRouter->getWorldClock();
        _lastServerTick              = _pClock->getServerTick();
        INetMessageHandler* pHandler = &_client;
        if ( isServer() )
        {
            _server.initialize( link._pPeers );
            pHandler = &_server;
        }
        else
        {
            _client.initialize( link._pPeers );
        }
        startSession( link, *pHandler, "StrangerRoad" );
    }

    void NetStrangerRoadSessionComponent::updateNetSession( GameObjectManager& manager )
    {
        if ( isServer() == false )
            return; // 클라이언트는 받기만 하고, 신호는 `ping` 이 바로 보낸다
        const float64     serverTick = _pClock->getServerTick();
        const GameSeconds frameTime{ static_cast<float32>( MathUtil::max( 0.0, serverTick - _lastServerTick ) ) * NetClock::kTickStep };
        _lastServerTick = serverTick;

        vector<StrangerCandidate> listCandidate;
        for ( const ShooterNetPawnComponent* const pPawnComponent : manager.getComponentRegistry().getAll<ShooterNetPawnComponent>() )
        {
            pPawnComponent->forEachConnectedPawn( [&]( int32 connectionID, GameObjectHandle body )
            {
                const GameObject* const     pBody = manager.resolveGameObject( body );
                const SceneComponent* const pRoot = pBody != nullptr ? pBody->getPrimarySceneComponent() : nullptr;
                if ( pRoot != nullptr )
                    listCandidate.push_back( StrangerCandidate{ pRoot->getWorldPosition(), connectionID } );
            } );
        }
        _server.update( _rules, listCandidate, frameTime );
    }
} // namespace sw
