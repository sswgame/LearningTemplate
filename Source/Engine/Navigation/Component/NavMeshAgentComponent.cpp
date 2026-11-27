#include "pch.h"

#include "Engine/Navigation/Component/NavMeshAgentComponent.h"

#include "Engine/Foundation/StateHashBuilder.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Format/FormatDesc.h"

namespace sw
{
    namespace
    {
        struct NavMeshAgentComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "NAVA" };
        };
    } // namespace

    bool NavMeshAgentMover::moveTo( const float3& destination )
    {
        // 경로는 군중이 다음 내비게이션 갱신의 워커 일에서 구한다 — 여기서는 받아들이기만 하고, 길이 없으면 나중에 `Failed` 로 알린다(`INavMover::moveTo` 의 늦은 실패).
        _agent.setDestination( destination );
        return _agent.getMoveStatus() != NavMoveStatus::Failed;
    }

    void NavMeshAgentMover::stopMoving()
    {
        _agent.stop();
    }

    NavMoveStatus NavMeshAgentMover::getMoveStatus() const
    {
        return _agent.getMoveStatus();
    }

    float3 NavMeshAgentMover::getMoveVelocity() const
    {
        return _agent.getVelocity();
    }

    float3 NavMeshAgentMover::getMovePosition() const
    {
        return _agent.getAgentPosition();
    }
} // namespace sw

namespace sw
{
    NavMeshAgentComponent::NavMeshAgentComponent()
        : _agentType{}
        , _maxSpeed{ 3.5f }
        , _maxAcceleration{ 10.0f }
        , _stoppingDistance{ 0.3f }
        , _radius{ 0.0f }
        , _separationWeight{ 2.0f }
        , _avoidanceQuality{ NavAvoidanceQuality::Medium }
        , _turnRate{ 8.0f }
        , _driveMode{ NavAgentDriveMode::Transform }
        , _bUpdateRotation{ true }
        , _mover{ *this }
        , _pSceneNavigation{ nullptr }
        , _destination{}
        , _pendingWarp{}
        , _velocity{}
        , _desiredVelocity{}
        , _agentPosition{}
        , _nextCorner{}
        , _writtenPosition{}
        , _linkTraversal{}
        , _linkType{}
        , _listRoutePoint{}
        , _routeTarget{}
        , _crowdAgentID{ NavigationConstant::kInvalidAgentID }
        , _navIndex{ SceneNavigationSubsystem::kNotRegistered }
        , _crowdIndex{ SceneNavigationSubsystem::kNotRegistered }
        , _teleport{}
        , _writtenTransformVersion{ 0 }
        , _routeRevision{ 0 }
        , _routeReplanCount{ 0 }
        , _moveStatus{ NavMoveStatus::Idle }
        , _bHasDestination{ SW_FALSE }
        , _bDestinationDirty{ SW_FALSE }
        , _bWarpPending{ SW_FALSE }
        , _bOnNavMesh{ SW_FALSE }
        , _bHasWritten{ SW_FALSE }
        , _bParamsDirty{ SW_FALSE }
        , _bOnOffMeshLink{ SW_FALSE }
        , _bRouteIntermediate{ SW_FALSE }
        , _bVirtualMove{ SW_FALSE }
        , _bVirtualOverLoaded{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void NavMeshAgentComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _pSceneNavigation = &manager.getSubsystem<SceneNavigationSubsystem>();
        _navRegistration  = _pSceneNavigation->registerAgent( this );
    }

    void NavMeshAgentComponent::onUnregister( GameObjectManager& manager )
    {
        _navRegistration.reset();
        _pSceneNavigation = nullptr;
        Component::onUnregister( manager );
    }

    const WorldOrigin& NavMeshAgentComponent::getWorldOrigin() const
    {
        return getOwner()->getManager()->getWorldOrigin();
    }

    void NavMeshAgentComponent::shiftOrigin( const float3& delta )
    {
        for ( float3* pPosition : { &_destination, &_pendingWarp, &_agentPosition, &_nextCorner, &_writtenPosition, &_routeTarget, &_linkTraversal._start, &_linkTraversal._end } )
        {
            *pPosition = *pPosition + delta;
        }
        for ( float3& point : _listRoutePoint )
        {
            point = point + delta;
        }
    }

    void NavMeshAgentComponent::foldStateHash( StateHashBuilder& inoutBuilder ) const
    {
        Component::foldStateHash( inoutBuilder );
        inoutBuilder.addFloat3( _agentPosition );
        inoutBuilder.addFloat3( _velocity );
        inoutBuilder.addUint8( static_cast<uint8>( _moveStatus ) );
    }

    void NavMeshAgentComponent::serializeState( StateIO& io )
    {
        if ( io.isWriting() && _bHasDestination == SW_FALSE )
            return; // 멈춘 에이전트는 실을 것이 없다
        // 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있다 — 절대로 싣는다.
        float3 destination = getWorldOrigin().toAbsolute( _destination );
        io.header( NavMeshAgentComponentInternal::kStateFormat );
        io.value( destination );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            setDestination( getWorldOrigin().toLocal( destination ) );
    }

    void NavMeshAgentComponent::restoreState( vector<uint8>&& bytes )
    {
        Archive archive( bytes.data(), bytes.size() );
        if ( readState( archive ) == false )
            SW_LOG_WARNING_ID( "NavMeshAgent.SavedDestinationUnreadable", "'%#': the saved navmesh destination did not read - the agent stands still", getOwner()->getName().c_str() );
    }

    void NavMeshAgentComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const GameObject*     pOwner = getOwner();
        const SceneComponent* pScene = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        if ( pScene != nullptr )
            _agentPosition = pScene->getWorldPosition();
    }

    void NavMeshAgentComponent::onEndPlay()
    {
        if ( _pSceneNavigation != nullptr )
            _pSceneNavigation->releaseAgent( this );
        _moveStatus      = NavMoveStatus::Idle;
        _bHasDestination = SW_FALSE;
        Component::onEndPlay();
    }

    void NavMeshAgentComponent::setDestination( const float3& destination )
    {
        _destination       = destination;
        _bHasDestination   = SW_TRUE;
        _bDestinationDirty = SW_TRUE;
        if ( _moveStatus != NavMoveStatus::Moving )
            _moveStatus = NavMoveStatus::Moving;
    }

    SpawnStateReset NavMeshAgentComponent::resetToSpawnState()
    {
        if ( _bHasDestination == SW_TRUE )
            stop();
        _velocity        = float3{ 0.0f, 0.0f, 0.0f };
        _desiredVelocity = float3{ 0.0f, 0.0f, 0.0f };
        return SpawnStateReset::Reset;
    }

    void NavMeshAgentComponent::stop()
    {
        _bHasDestination   = SW_FALSE;
        _bDestinationDirty = SW_TRUE;
        _moveStatus        = NavMoveStatus::Idle;
    }

    void NavMeshAgentComponent::warp( const float3& position )
    {
        _pendingWarp  = position;
        _bWarpPending = SW_TRUE;
    }

    void NavMeshAgentComponent::setMaxSpeed( float32 maxSpeed )
    {
        _maxSpeed     = maxSpeed;
        _bParamsDirty = SW_TRUE;
    }

    void NavMeshAgentComponent::setRadius( float32 radius )
    {
        _radius       = radius;
        _bParamsDirty = SW_TRUE;
    }

    NavCrowdAgentParams NavMeshAgentComponent::makeCrowdParams() const
    {
        NavCrowdAgentParams params;
        params._radius                = _radius;
        params._maxSpeed              = _maxSpeed;
        params._maxAcceleration       = _maxAcceleration;
        params._separationWeight      = _separationWeight;
        params._avoidanceQuality      = _avoidanceQuality;
        params._collisionQueryRange   = _radius * 12.0f;
        params._pathOptimizationRange = _radius * 30.0f;
        return params;
    }

    SW_COMPONENT_STATE_CODEC( NavMeshAgentComponent )
} // namespace sw
