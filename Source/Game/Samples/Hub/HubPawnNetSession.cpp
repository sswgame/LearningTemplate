#include "pch.h"

#include "Game/Samples/Hub/HubPawnNetSession.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ClientPrediction.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"

#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    PredictionSmootherDesc HubPawnNetSettings::makeSmoothing() const
    {
        PredictionSmootherDesc smoothing;
        smoothing._halfLife     = _smoothingHalfLife;
        smoothing._snapDistance = _smoothingSnapDistance;
        return smoothing;
    }

    HubPawnNetSession::HubPawnNetSession( const NetObjectTypeSet& snapshotTypes )
        : _server{}
        , _client{ snapshotTypes }
        , _interest{}
        , _routerSubscription{}
        , _role{ NetSessionRole::None }
        , _gimmickTick{ 0 }
    {
    }

    bool HubPawnNetSession::start( const NetLinkValue& link, const HubPawnNetSettings& settings )
    {
        const bool bServer = link._role == NetPeerRole::Server;
        if ( bServer )
        {
            ReplicationServerDesc desc;
            desc._netTickInterval = settings._netTickInterval;
            if ( _interest.initialize( settings._interestCellSize, settings._interestEnterRadius, settings._interestLeaveRadius ) && _server.initialize( link._pPeers, desc, &_interest ) )
                _routerSubscription = link._pRouter->registerHandler( &_server );
        }
        else
        {
            ReplicationClientDesc desc;
            desc._netTickInterval = settings._netTickInterval;
            if ( _client.initialize( link._pPeers, link._pRouter->getWorldClock(), desc ) )
                _routerSubscription = link._pRouter->registerHandler( &_client );
        }
        if ( _routerSubscription.isActive() == false )
            return false;
        _role = bServer ? NetSessionRole::Server : NetSessionRole::Client;
        return true;
    }

    void HubPawnNetSession::stop()
    {
        _routerSubscription.reset();
        _role        = NetSessionRole::None;
        _gimmickTick = 0;
    }

    void HubPawnNetSession::applyGimmicks( GameObjectManager& manager, uint32 firstNetObjectID, NetObjectTypeID typeID )
    {
        const NetSnapshot* pLatest = _client.getLatest();
        if ( pLatest == nullptr || pLatest->_tick == _gimmickTick )
            return;
        _gimmickTick = pLatest->_tick;
        (void)GimmickSnapshotCodec::applyToScene( *pLatest, manager, firstNetObjectID, typeID );
    }
} // namespace sw
