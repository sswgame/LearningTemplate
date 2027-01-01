#include "pch.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kNavMeshAgentStateFormat{ "NAVA" };
        // DetourCrowd 샘플(`CrowdTool`)의 배율이다. 범위가 반지름을 따라가야 반지름을 바꾼 뒤에도 회피 · 지름길이 산다.
        constexpr float32 kCollisionQueryRangePerRadius   = 12.0f;
        constexpr float32 kPathOptimizationRangePerRadius = 30.0f;
        // 순간이동이라고 알리지 않고 바깥이 이보다 멀리(미터) 옮기면 통로로 이어 가지 않고 다시 길을 찾는다.
        constexpr float32 kTeleportDistance = 0.5f;
        // 먼 경로의 중간 목표에 닿았다고 보는 최소 거리(미터)다. 멈춤 거리가 더 크면 그것이다.
        constexpr float32 kMinRouteArrivalRadius = 1.0f;
    } // namespace

    bool NavMeshAgentComponent::Mover::moveTo( const float3& destination )
    {
        // 경로는 군중이 다음 내비게이션 갱신의 워커 일에서 구한다 — 여기서는 받아들이기만 하고, 길이 없으면 나중에 `Failed` 로 알린다(`INavMover::moveTo` 의 늦은 실패).
        _agent.setDestination( destination );
        return _agent.getMoveStatus() != NavMoveStatus::Failed;
    }

    void NavMeshAgentComponent::Mover::stopMoving()
    {
        _agent.stop();
    }

    NavMoveStatus NavMeshAgentComponent::Mover::getMoveStatus() const
    {
        return _agent.getMoveStatus();
    }

    NavMeshAgentComponent::NavMeshAgentComponent( GameObject& owner )
        : Component{ owner }
        , _mover{ *this }
        , _pSceneNavigation{ nullptr }
        , _pNavMeshState{ nullptr }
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
        , _writtenTransformVersion{ 0 }
        , _pendingCrowdState{}
        , _crowdAgentID{ NavCrowdAgentID{} }
        , _pendingCrowdSlot{ NavCrowdAgentID{} }
        , _crowdScale{ 1.0f, 1.0f, 1.0f }
        , _teleport{}
        , _routeRevision{ 0 }
        , _routeReplanCount{ 0 }
        , _moveStatus{ NavMoveStatus::Idle }
        , _pendingOutsideMove{ NavExternalMove::None }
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
        _pSceneNavigation->onAgentRegistered( *this );
    }

    void NavMeshAgentComponent::onUnregister( GameObjectManager& manager )
    {
        manager.getSubsystem<SceneNavigationSubsystem>().releaseAgent( this );
        _pSceneNavigation = nullptr;
        Component::onUnregister( manager );
    }

    const WorldOrigin& NavMeshAgentComponent::getWorldOrigin() const
    {
        return getOwner().getManager()->getWorldOrigin();
    }

    void NavMeshAgentComponent::applyWorldOffset( const float3& delta )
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

    void NavMeshAgentComponent::leaveCrowd()
    {
        _pNavMeshState  = nullptr;
        _crowdAgentID   = NavCrowdAgentID{};
        _bOnNavMesh     = SW_FALSE;
        _bOnOffMeshLink = SW_FALSE;
        clearRoute();
    }

    void NavMeshAgentComponent::clearRoute()
    {
        _listRoutePoint.clear();
        _bRouteIntermediate = SW_FALSE;
        _bVirtualMove       = SW_FALSE;
        _bVirtualOverLoaded = SW_FALSE;
    }

    float32 NavMeshAgentComponent::computeRouteArrivalRadius() const
    {
        return MathUtil::max( _stoppingDistance, kMinRouteArrivalRadius );
    }

    CharacterControllerComponent* NavMeshAgentComponent::findDrivenController() const
    {
        return _driveMode == NavAgentDriveMode::CharacterController ? getOwner().getComponent<CharacterControllerComponent>() : nullptr;
    }

    NavExternalMove NavMeshAgentComponent::classifyExternalMove( SceneTeleportCursor& inoutCursor ) const
    {
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return NavExternalMove::None;
        // 마지막 쓰기 뒤 월드 변경 번호가 그대로면 바깥이 옮기지 않았다 — 거리를 재지 않는다. 순간이동이거나 통로로 이어 갈 수 없게 멀리 옮겼으면 `Teleport` 다.
        const bool bMovedOutside = _bHasWritten == SW_TRUE && pScene->getWorldTransformVersion() != _writtenTransformVersion;
        const bool bTeleported   = inoutCursor.consume( *pScene ).has_value() ||
                                   ( bMovedOutside && float3::getHorizontalDistance( pScene->getWorldPosition(), _writtenPosition ) > kTeleportDistance );
        if ( bTeleported )
            return NavExternalMove::Teleport;
        return bMovedOutside ? NavExternalMove::Push : NavExternalMove::None;
    }

    void NavMeshAgentComponent::writePosition( const float3& position, SceneTransformWrite& inoutWrite )
    {
        CharacterControllerComponent* pController = findDrivenController();
        if ( pController != nullptr )
        {
            pController->setMoveVelocity( float3{} );
            pController->setWorldPosition( position );
            return;
        }
        SceneComponent* pScene = findOwnerScene();
        if ( _driveMode != NavAgentDriveMode::Transform || pScene == nullptr )
            return;
        _writtenPosition = position;
        _bHasWritten     = SW_TRUE;
        if ( pScene->getParent() != nullptr )
        {
            pScene->setWorldPosition( position );
            return;
        }
        inoutWrite._handle = pScene->getHandle();
        inoutWrite.setValue( SceneTransformPage::LocalValueBit::Position, position );
    }

    void NavMeshAgentComponent::recordWrittenTransform()
    {
        // 자기 쓰기(자리 · 회전) 뒤의 번호를 적어 다음 갱신이 그것을 바깥 이동으로 보지 않게 한다.
        const SceneComponent* pScene = findOwnerScene();
        if ( _driveMode == NavAgentDriveMode::Transform && pScene != nullptr )
            _writtenTransformVersion = pScene->getWorldTransformVersion();
    }

    void NavMeshAgentComponent::captureSimulationState( SimulationState& outState ) const
    {
        const WorldOrigin& origin    = getWorldOrigin();
        outState                     = SimulationState{};
        outState._bHasDestination    = _bHasDestination == SW_TRUE;
        outState._moveStatus         = _moveStatus;
        outState._bOnNavMesh         = _bOnNavMesh == SW_TRUE;
        outState._bOnOffMeshLink     = _bOnOffMeshLink == SW_TRUE;
        outState._destination        = origin.toAbsolute( _destination );
        outState._agentPosition      = origin.toAbsolute( _agentPosition );
        outState._nextCorner         = origin.toAbsolute( _nextCorner );
        outState._linkStart          = origin.toAbsolute( _linkTraversal._start );
        outState._linkEnd            = origin.toAbsolute( _linkTraversal._end );
        outState._velocity           = _velocity;
        outState._desiredVelocity    = _desiredVelocity;
        outState._linkProgress       = _linkTraversal._progress;
        outState._linkID             = _linkTraversal._linkID;
        outState._bRouteIntermediate = _bRouteIntermediate == SW_TRUE;
        outState._bVirtualMove       = _bVirtualMove == SW_TRUE;
        outState._bVirtualOverLoaded = _bVirtualOverLoaded == SW_TRUE;
        outState._routeTarget        = origin.toAbsolute( _routeTarget );
        for ( const float3& point : _listRoutePoint )
        {
            outState._listRoutePoint.push_back( origin.toAbsolute( point ) );
        }
        // 뜬 때 아직 다음 갱신을 기다리는 요청 — 싣지 않으면 기록 쪽만 한다.
        outState._bDestinationDirty = _bDestinationDirty == SW_TRUE;
        outState._bWarpPending      = _bWarpPending == SW_TRUE;
        if ( outState._bWarpPending )
            outState._pendingWarp = origin.toAbsolute( _pendingWarp );
        if ( _crowdAgentID == NavCrowdAgentID{} )
            return;
        if ( _driveMode == NavAgentDriveMode::Transform )
        {
            SceneTeleportCursor cursor = _teleport; // 읽기만 한다 — 기록 쪽의 다음 갱신이 같은 이동을 받아야 한다
            outState._outsideMove      = classifyExternalMove( cursor );
        }
        (void)_pNavMeshState->findCrowd()->writeAgentState( _crowdAgentID, outState._crowdBytes ); // 군중에 없는 번호면 빈 바이트(쓰기가 실패하면 군중이 오류를 남긴다) — 되돌린 에이전트는 목적지에서 경로를 찾는다
        // 되돌린 쪽은 같은 슬롯에 넣는다(`INavCrowd::addAgent`). Detour 는 슬롯 차례로 돌며 경로 요청 줄 · 위상 최적화의 동률을 가르고, 빈 슬롯은 뒤에 든 에이전트가 채운다.
        if ( outState._crowdBytes.empty() == false )
            outState._crowdSlot = static_cast<uint32>( _crowdAgentID.getValue() );
    }

    bool NavMeshAgentComponent::applySimulationState( SimulationState&& state )
    {
        const WorldOrigin& origin         = getWorldOrigin();
        _bHasDestination                  = state._bHasDestination ? SW_TRUE : SW_FALSE;
        _moveStatus                       = state._moveStatus;
        _bOnNavMesh                       = state._bOnNavMesh ? SW_TRUE : SW_FALSE;
        _bOnOffMeshLink                   = state._bOnOffMeshLink ? SW_TRUE : SW_FALSE;
        _destination                      = origin.toLocal( state._destination );
        _agentPosition                    = origin.toLocal( state._agentPosition );
        _nextCorner                       = origin.toLocal( state._nextCorner );
        _linkTraversal._start             = origin.toLocal( state._linkStart );
        _linkTraversal._end               = origin.toLocal( state._linkEnd );
        _linkTraversal._progress          = state._linkProgress;
        _linkTraversal._linkID            = state._linkID;
        _velocity                         = state._velocity;
        _desiredVelocity                  = state._desiredVelocity;
        const NavMeshLinkComponent* pLink = state._bOnOffMeshLink && _pSceneNavigation != nullptr ? _pSceneNavigation->findLink( state._linkID ) : nullptr;
        _linkType                         = pLink != nullptr ? pLink->getLinkType() : hashed_string{};
        _bRouteIntermediate               = state._bRouteIntermediate ? SW_TRUE : SW_FALSE;
        _bVirtualMove                     = state._bVirtualMove ? SW_TRUE : SW_FALSE;
        _bVirtualOverLoaded               = state._bVirtualOverLoaded ? SW_TRUE : SW_FALSE;
        _routeTarget                      = origin.toLocal( state._routeTarget );
        _listRoutePoint.clear();
        for ( const float3& point : state._listRoutePoint )
        {
            _listRoutePoint.push_back( origin.toLocal( point ) );
        }
        // 다시 세운 주인(감독의 적)이 건 순간이동 · 목적지 요청은 키의 상태가 덮는다. 군중 바이트가 없으면 군중에 넣을 때 목적지에서 경로를 찾는다.
        _bWarpPending       = state._bWarpPending ? SW_TRUE : SW_FALSE;
        _pendingWarp        = origin.toLocal( state._pendingWarp );
        _pendingOutsideMove = state._outsideMove;
        // 군중 바이트가 있으면 넣은 목표 요청은 그 안에 있다. 키의 밀린 요청과 여기 뒤에 새로 건 요청만 남는다(`NavMeshState::syncAgent`).
        const uint8 keyDirty = state._bDestinationDirty ? SW_TRUE : SW_FALSE;
        _bDestinationDirty   = state._crowdBytes.empty() ? _bHasDestination : keyDirty;
        _pendingCrowdSlot    = state._crowdBytes.empty() ? NavCrowdAgentID{} : NavCrowdAgentID{ static_cast<int32>( state._crowdSlot ) };
        _pendingCrowdState   = std::move( state._crowdBytes );
        return _pendingCrowdSlot != NavCrowdAgentID{};
    }

    void NavMeshAgentComponent::SimulationState::serializeState( StateIO& io )
    {
        io.flag( _bHasDestination );
        io.enumValue( _moveStatus );
        io.flag( _bOnNavMesh );
        io.flag( _bOnOffMeshLink );
        for ( float3* pValue : { &_destination, &_agentPosition, &_nextCorner, &_linkStart, &_linkEnd, &_velocity, &_desiredVelocity } )
        {
            io.value( *pValue );
        }
        io.value( _linkProgress );
        io.value( _linkID );
        io.value( _crowdBytes );
        io.value( _crowdSlot );
        io.validate( _crowdSlot <= static_cast<uint32>( std::numeric_limits<int32>::max() ) ); // 슬롯은 `NavCrowdAgentID`(int32)로 돌아간다
        io.flag( _bRouteIntermediate );
        io.flag( _bVirtualMove );
        io.flag( _bVirtualOverLoaded );
        io.flag( _bDestinationDirty );
        io.flag( _bWarpPending );
        io.value( _pendingWarp );
        io.enumValue( _outsideMove );
        io.value( _routeTarget );
        io.list( _listRoutePoint, sizeof( float3 ), [&io]( float3& point )
        { io.value( point ); } );
    }

    void NavMeshAgentComponent::hashCombineState( Hasher& inoutBuilder ) const
    {
        Component::hashCombineState( inoutBuilder );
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
        io.header( kNavMeshAgentStateFormat );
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
        const PhysicsShapeScale scale  = PhysicsComponent::computeShapeScale3D( computeBodyScale() ); // 물리 캡슐과 같은 규칙이다
        const float32           radius = ( _radius > 0.0f ? _radius : type._radius ) * scale._capsuleRadius;
        NavCrowdAgentParams     params;
        params._radius                = radius;
        params._height                = type._height * scale._halfHeight;
        params._maxSpeed              = _maxSpeed;
        params._maxAcceleration       = _maxAcceleration;
        params._separationWeight      = _separationWeight;
        params._avoidanceQuality      = _avoidanceQuality;
        params._collisionQueryRange   = radius * kCollisionQueryRangePerRadius;
        params._pathOptimizationRange = radius * kPathOptimizationRangePerRadius;
        return params;
    }

    float3 NavMeshAgentComponent::computeBodyScale() const
    {
        const SceneComponent* pScene = findOwnerScene();
        return pScene != nullptr ? pScene->getWorldScale() : float3{ 1.0f, 1.0f, 1.0f };
    }

    void NavMeshAgentComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        _bParamsDirty = SW_TRUE;
    }

    SW_COMPONENT_STATE_CODEC( NavMeshAgentComponent )
} // namespace sw
