#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/PawnNetSession.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"

#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Replication/ClientPrediction.h"

namespace sw
{
    PredictionSmootherDesc PawnNetSettings::makeSmoothing() const
    {
        PredictionSmootherDesc smoothing;
        smoothing._halfLife     = _smoothingHalfLife;
        smoothing._snapDistance = _smoothingSnapDistance;
        return smoothing;
    }

    PawnNetSession::PawnNetSession( const NetObjectTypeSet& snapshotTypes )
        : _server{}
        , _client{ snapshotTypes }
        , _interest{}
        , _routerSubscription{}
        , _role{ NetSessionRole::None }
        , _gimmickTick{ 0 }
    {
    }

    bool PawnNetSession::start( const SceneNetContext& link, const PawnNetSettings& settings )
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

    void PawnNetSession::stop()
    {
        _routerSubscription.reset();
        _role        = NetSessionRole::None;
        _gimmickTick = 0;
    }

    void PawnNetSession::applyGimmicks( GameObjectManager& manager, uint32 firstNetObjectID, NetObjectTypeID typeID )
    {
        const NetSnapshot* pLatest = _client.getLatest();
        if ( pLatest == nullptr || pLatest->_tick == _gimmickTick )
            return;
        _gimmickTick = pLatest->_tick;
        (void)GimmickSnapshotCodec::applyToScene( *pLatest, manager, firstNetObjectID, typeID );
    }
} // namespace sw
