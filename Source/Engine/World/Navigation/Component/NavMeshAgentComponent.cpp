#include "pch.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"

#include "Core/Hash/Hash.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    namespace
    {
        struct NavMeshAgentComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "NAVA" };
            // DetourCrowd 샘플(`CrowdTool`)의 배율이다. 범위가 반지름을 따라가야 반지름을 바꾼 뒤에도 회피 · 지름길이 산다.
            static constexpr float32 kCollisionQueryRangePerRadius   = 12.0f;
            static constexpr float32 kPathOptimizationRangePerRadius = 30.0f;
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
    NavMeshAgentComponent::NavMeshAgentComponent( GameObject& owner )
        : Component{ owner }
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
        , _pendingCrowdState{}
        , _crowdAgentID{ NavCrowdAgentID{} }
        , _pendingCrowdSlot{ NavCrowdAgentID{} }
        , _navIndex{ SceneNavigationSubsystem::kNotRegistered }
        , _crowdIndex{ SceneNavigationSubsystem::kNotRegistered }
        , _teleport{}
        , _writtenTransformVersion{ 0 }
        , _routeRevision{ 0 }
        , _routeReplanCount{ 0 }
        , _moveStatus{ NavMoveStatus::Idle }
        , _pendingOutsideMove{ NavOutsideMove::None }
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
        , _bUpdateRotation{ SW_TRUE }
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
        return getOwner().getManager()->getWorldOrigin();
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

    void NavMeshAgentComponent::foldStateHash( Hasher& inoutBuilder ) const
    {
        Component::foldStateHash( inoutBuilder );
        inoutBuilder.add( _agentPosition );
        inoutBuilder.add( _velocity );
        inoutBuilder.add( static_cast<uint8>( _moveStatus ) );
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
        // 키의 군중 상태를 기다리는 중이면 목적지는 이미 그 상태다. 여기서 걸면 새 요청으로 보여 경로를 다시 찾는다.
        if ( io.isOk() && _pendingCrowdState.empty() )
            setDestination( getWorldOrigin().toLocal( destination ) );
    }

    void NavMeshAgentComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const SceneComponent* pScene = findOwnerScene();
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
        _moveStatus        = NavMoveStatus::Moving;
    }

    SpawnStateReset NavMeshAgentComponent::resetToSpawnState()
    {
        if ( _bHasDestination == SW_TRUE )
            stop();
        _velocity        = float3{ 0.0f, 0.0f, 0.0f };
        _desiredVelocity = float3{ 0.0f, 0.0f, 0.0f };
        _pendingCrowdState.clear();
        _pendingCrowdSlot = NavCrowdAgentID{};
        _bWarpPending     = SW_FALSE; // 앞 생의 순간이동 — 꺼낸 쪽이 다시 건다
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

    NavCrowdAgentParams NavMeshAgentComponent::makeCrowdParams( const NavAgentTypeDef& type ) const
    {
        using Internal             = NavMeshAgentComponentInternal;
        const float32       radius = _radius > 0.0f ? _radius : type._radius;
        NavCrowdAgentParams params;
        params._radius                = radius;
        params._height                = type._height;
        params._maxSpeed              = _maxSpeed;
        params._maxAcceleration       = _maxAcceleration;
        params._separationWeight      = _separationWeight;
        params._avoidanceQuality      = _avoidanceQuality;
        params._collisionQueryRange   = radius * Internal::kCollisionQueryRangePerRadius;
        params._pathOptimizationRange = radius * Internal::kPathOptimizationRangePerRadius;
        return params;
    }

    void NavMeshAgentComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        _bParamsDirty = SW_TRUE;
    }

    SW_COMPONENT_STATE_CODEC( NavMeshAgentComponent )
} // namespace sw
