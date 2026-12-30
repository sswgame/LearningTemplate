#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/PawnNetSession.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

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

    PawnNetSession::PawnNetSession( const NetObjectTypeSet& snapshotTypes, uint32 firstGimmickNetObjectID, NetObjectTypeID gimmickTypeID )
        : _server{}
        , _client{ snapshotTypes }
        , _interest{}
        , _routerSubscription{}
        , _bytesScratch{}
        , _floorTickOffset{}
        , _pendingFrameSeconds{ 0.0f }
        , _stride{ 1 }
        , _tick{ 0 }
        , _firstGimmickNetObjectID{ firstGimmickNetObjectID }
        , _gimmickTick{ 0 }
        , _gimmickTypeID{ gimmickTypeID }
        , _role{ NetSessionRole::None }
    {
    }

    bool PawnNetSession::start( const SceneNetContext& link, const PawnNetSettings& settings )
    {
        const optional<uint32> stride = NetClock::computeStride( settings._netTickInterval );
        if ( stride.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PawnNetSession.TickIntervalNotMultiple", "폰 복제의 틱 간격 %# 초가 서버 틱(%# 초)의 정수 배수가 아니라 복제를 시작하지 않습니다", settings.getTickDeltaTime(), NetClock::kTickStep );
            return false;
        }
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
        _role   = bServer ? NetSessionRole::Server : NetSessionRole::Client;
        _stride = *stride;
        if ( bServer )
            _tick = link._pRouter->getWorldClock().getWholeTick( _stride );
        return true;
    }

    void PawnNetSession::stop()
    {
        _routerSubscription.reset();
        _floorTickOffset.reset();
        _pendingFrameSeconds = 0.0f;
        _role                = NetSessionRole::None;
        _gimmickTick         = 0;
    }

    float32 PawnNetSession::takeFrameSeconds()
    {
        const float32 seconds = _pendingFrameSeconds;
        _pendingFrameSeconds  = 0.0f;
        return seconds;
    }

    uint32 PawnNetSession::beginServerFrame( const SceneNetContext& link, float32 seconds )
    {
        _server.accumulateInputBudget( seconds );
        return link._pRouter->getWorldClock().getWholeTick( _stride );
    }

    void PawnNetSession::finishServerTick( GameObjectManager& manager )
    {
        GimmickSnapshotCodec::encodeScene( _server, manager, _firstGimmickNetObjectID, _gimmickTypeID ); // 문 · 엘리베이터는 서버가 정한다(언리얼 액터 복제 자리)
        _server.endTick();
        _interest.updateRelevancy();
        _server.sendSnapshots();
    }

    void PawnNetSession::reportOwnerStateOutOfRange( int32 connectionID, uint32 inputTick ) const
    {
        SW_LOG_ERROR_ID( "PawnNetSession.OwnerStateOutOfRange", "연결 %# 의 소유자 상태가 복제 범위 밖이라 보내지 않습니다 (입력 틱 %#)", connectionID, inputTick );
    }

    void PawnNetSession::beginClientTick( const GameObjectManager& manager )
    {
        ++_tick;
        const optional<int64> floorTick = findFloorTick();
        ControlSystem* const  pControl  = ControlSystem::find( manager );
        if ( floorTick.has_value() && pControl != nullptr )
            pControl->publishServerTick( *floorTick * static_cast<int64>( _stride ) ); // 씬의 바닥은 월드의 서버 틱으로 돈다
    }

    void PawnNetSession::sendInput( const PawnNetInput& input )
    {
        if ( _client.sendIntent( input._inputTick, input._intent, vector_reference<const MeleeHitClaim>( input._listClaim.data(), input._listClaim.size() ), input._pawnNetObjectID ) == false )
            SW_LOG_WARNING_ID( "PawnNetSession.InputNotSent", "입력 틱 %# 의 의도를 보내지 못했습니다", input._inputTick );
    }

    void PawnNetSession::reportPredictionGap( uint32 latestTick ) const
    {
        SW_LOG_WARNING_ID( "PawnNetSession.PredictionGap", "예측 틱 %# 이 앞서 기록한 %# 의 다음이 아니라 기록하지 않습니다", _tick, latestTick );
    }

    void PawnNetSession::publishViewTick( const GameObjectManager& manager ) const
    {
        ControlSystem* const pControl = ControlSystem::find( manager );
        if ( pControl != nullptr )
            pControl->publishViewTick( _client.getViewTick() );
    }

    void PawnNetSession::applyGimmicks( GameObjectManager& manager )
    {
        const NetSnapshot* pLatest = _client.getLatest();
        if ( pLatest == nullptr || pLatest->_tick == _gimmickTick )
            return;
        _gimmickTick = pLatest->_tick;
        (void)GimmickSnapshotCodec::applyToScene( *pLatest, manager, _firstGimmickNetObjectID, _gimmickTypeID );
    }
} // namespace sw
