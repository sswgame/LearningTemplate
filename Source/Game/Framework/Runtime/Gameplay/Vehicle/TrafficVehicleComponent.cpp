#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneSpot.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Framework/Runtime/World/Query/SpatialLayerUtil.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

namespace sw
{
    namespace
    {
        const SpatialGridLayerDesc kTrafficLayer{ "TrafficVehicle", WorldPlane::XZ, 0 };

        struct TrafficVehicleComponentInternal
        {
            static constexpr float32 kLookAheadBase     = 3.0f; ///< 조향이 겨누는 앞 거리(m)
            static constexpr float32 kLookAheadPerSpeed = 0.4f; ///< 속도 1 m/s 마다 더하는 앞 거리(m)
            static constexpr float32 kSteerGain         = 2.0f;
            static constexpr float32 kThrottleGain      = 2.0f; ///< 속도 차 1 m/s 마다의 페달. 작으면 감속 곡선을 늦게 따라가 정지선을 넘는다
            static constexpr float32 kLaneEndSlack      = 0.5f; ///< 끝에서 이 안이면 다음 차로다(m)
            static constexpr size_t  kInlineNearCount   = 16;   ///< 설 거리 안의 차(넘치면 힙으로 간다)
            static constexpr float32 kStandingSpeed     = 0.2f; ///< 이보다 느리면 선 것이다 — 더 당기면 후진하므로 페달을 놓는다
        };
    } // namespace

    TrafficVehicleComponent::TrafficVehicleComponent( GameObject& owner )
        : Component{ owner }
        , _bFar{ SW_FALSE }
        , _bStopped{ SW_FALSE }
        , _bTaken{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void TrafficVehicleComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        SpatialLayerUtil::syncEntry( *this, kTrafficLayer, _length * 0.5f, _spatialEntry );
    }

    void TrafficVehicleComponent::onPostLoad()
    {
        Component::onPostLoad();
        SpatialLayerUtil::syncEntry( *this, kTrafficLayer, _length * 0.5f, _spatialEntry ); // 읽은 길이로 맞춘다
    }

    void TrafficVehicleComponent::onUnregister( GameObjectManager& manager )
    {
        SpatialLayerUtil::removeEntry( manager, _spatialEntry );
        Component::onUnregister( manager );
    }

    void TrafficVehicleComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _random.setSeed( _seed );
    }

    bool TrafficVehicleComponent::placeOnLane( const TrafficLaneSpot& spot, uint32 seed )
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pLane    = pManager != nullptr ? pManager->resolveGameObject( spot._lane ) : nullptr;
        const SplinePath*        pPath    = TrafficLaneComponent::findPath( pLane );
        SceneComponent*          pRoot    = findOwnerScene();
        if ( pPath == nullptr || pRoot == nullptr )
            return false;
        _lane              = spot._lane;
        _nextLane          = GameObjectHandle{};
        _distance          = MathUtil::clamp( spot._distance, 0.0f, pPath->getLength() );
        _tickDistance      = _distance;
        _speed             = 0.0f;
        _finishedLaneCount = 0;
        _bTaken            = SW_FALSE;
        _seed              = seed;
        _random.setSeed( seed );

        const SplineSample sample   = pPath->sampleAtDistance( _distance );
        float3             rotation = pRoot->getLocalRotation();
        rotation._y                 = OrientationUtil::computeYaw( sample._tangent );
        pRoot->setWorldPosition( sample._position );
        pRoot->setLocalRotation( rotation );
        KinematicVehicleComponent* pVehicle = getOwner().getComponent<KinematicVehicleComponent>();
        if ( pVehicle != nullptr )
            pVehicle->getMotor().reset( sample._position, rotation._y ); // 모터가 옛 자리를 쥐고 있으면 다음 틱에 되돌아간다
        return true;
    }

    void TrafficVehicleComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameSeconds = context.getDeltaTime().count();
        _tickDistance = _distance;
        context.deferPostTickOnComponent( *this, []( TrafficVehicleComponent& self, GameObjectManager& manager )
        { self.drive( manager, self._frameSeconds ); } );
    }

    void TrafficVehicleComponent::pickNextLane( const TrafficLaneComponent& lane )
    {
        const vector<GameObjectHandle>& listNext = lane.getNextLanes();
        _nextLane                                = GameObjectHandle{};
        if ( listNext.empty() )
            return;
        const int32 pick = _random.nextInt( 0, static_cast<int32>( listNext.size() ) - 1 );
        _nextLane        = listNext[static_cast<size_t>( pick )];
    }

    bool TrafficVehicleComponent::shouldWaitForMerge( const GameObjectManager& manager, const TrafficVehicleComponent& other, float32 laneLength ) const
    {
        const GameObject*           pLane = manager.resolveGameObject( other._lane );
        const TrafficLaneComponent* pRule = pLane != nullptr ? pLane->getComponent<TrafficLaneComponent>() : nullptr;
        const SplinePath*           pPath = TrafficLaneComponent::findPath( pLane );
        if ( pRule == nullptr || pPath == nullptr )
            return false;
        // 모든 차가 같은 때의 거리로 차례를 정한다. 지금 거리로 견주면 먼저 움직인 차가 늘 앞서 보여, 나란한 두 차가 서로 비키다 함께 선다.
        const float32 remaining      = laneLength - _tickDistance;
        const float32 otherRemaining = pPath->getLength() - other._tickDistance;
        const bool    bTiedAhead     = otherRemaining == remaining && other.getComponentID() > getComponentID();
        const bool    bAhead         = otherRemaining < remaining || bTiedAhead;
        return bAhead && TrafficRules::shouldStop( pRule->getLight(), otherRemaining, other._speed ) == false;
    }

    float32 TrafficVehicleComponent::computeLaneDistanceTo( const TrafficVehicleComponent& other, const SplinePath& path ) const
    {
        const SceneComponent* pOtherRoot = other.findOwnerScene();
        if ( pOtherRoot == nullptr )
            return TrafficRules::kNoLimit;
        const float3       position = pOtherRoot->getWorldPosition();
        const SplineSample closest  = path.findClosest( position );
        const bool         bInPath  = float3::getDistance( closest._position, position ) < ( _width + other._width ) * 0.5f;
        return bInPath ? closest._distance : TrafficRules::kNoLimit;
    }

    float32 TrafficVehicleComponent::computeLeaderDistance( const GameObjectManager& manager, const SplinePath& path, float32 desiredSpeed ) const
    {
        float32               freeDistance = TrafficRules::kNoLimit;
        const SceneComponent* pRoot        = findOwnerScene();
        if ( pRoot == nullptr )
            return freeDistance;
        // 설 거리보다 먼 앞차는 속도를 바꾸지 않는다. 합류하는 차는 합류점 건너편에서 오므로 두 배로 본다. 상대 차의 반 길이는 색인의 반 크기가 더한다.
        const float32                                                               laneLength = path.getLength();
        const SplinePath*                                                           pNextPath  = TrafficLaneComponent::findPath( manager.resolveGameObject( _nextLane ) );
        const float32                                                               remaining  = laneLength - _distance;
        const float32                                                               reach      = desiredSpeed * desiredSpeed / ( 2.0f * TrafficRules::kDeceleration ) + TrafficRules::kMinGap + _length * 0.5f;
        const float32                                                               radius     = remaining < reach ? reach * 2.0f : reach;
        small_vector<Component*, TrafficVehicleComponentInternal::kInlineNearCount> listNear;
        SpatialLayerUtil::collectNear( manager, kTrafficLayer, pRoot->getWorldPosition(), radius, listNear );
        for ( const Component* pKey : listNear )
        {
            const TrafficVehicleComponent* pOther = static_cast<const TrafficVehicleComponent*>( pKey );
            if ( pOther == this || pOther->isPendingDestroy() )
                continue;
            float32 ahead = TrafficRules::kNoLimit;
            // 같은 거리면 id 가 큰 쪽이 앞차다 — 둘 다 서로를 기다리면 멈춘다
            const bool bTiedAhead = pOther->_distance == _distance && pOther->getComponentID() > getComponentID();
            const bool bAhead     = pOther->_distance > _distance || bTiedAhead;
            const bool bMerging   = _nextLane.isValid() && pOther->_nextLane == _nextLane && pOther->_lane != _lane;
            if ( pOther->isTaken() )
            {
                // 통행을 떠난 차는 차로 위 거리가 없다. 선 자리를 내 차로 · 다음 차로에 내려 폭이 겹치면 그 자리의 앞차로 본다.
                const float32 onLane = computeLaneDistanceTo( *pOther, path );
                if ( onLane != TrafficRules::kNoLimit && onLane > _distance )
                {
                    ahead = onLane - _distance;
                }
                else if ( pNextPath != nullptr )
                {
                    const float32 onNext = computeLaneDistanceTo( *pOther, *pNextPath );
                    if ( onNext != TrafficRules::kNoLimit )
                        ahead = remaining + onNext;
                }
                if ( ahead == TrafficRules::kNoLimit )
                    continue;
            }
            else if ( pOther->_lane == _lane && bAhead )
            {
                ahead = pOther->_distance - _distance;
            }
            else if ( pOther->_lane == _nextLane )
            {
                ahead = remaining + pOther->_distance;
            }
            else if ( bMerging && shouldWaitForMerge( manager, *pOther, laneLength ) )
            {
                ahead = remaining; // 합류점에 이미 선 앞차로 본다. 상대가 다음 차로 0 m 로 넘어갈 때의 값과 이어진다
            }
            else
            {
                continue;
            }
            const float32 gap = ahead - ( _length + pOther->_length ) * 0.5f - TrafficRules::kMinGap;
            freeDistance      = MathUtil::min( freeDistance, gap );
        }
        return freeDistance;
    }

    void TrafficVehicleComponent::updateDetail( GameObjectManager& manager, const SplinePath& path )
    {
        KinematicVehicleComponent* pVehicle = getOwner().getComponent<KinematicVehicleComponent>();
        const CameraComponent*     pCamera  = manager.getCameraRegistry().selectCamera( CameraRole::Game );
        SceneComponent*            pRoot    = findOwnerScene();
        if ( pRoot == nullptr )
            return;
        const float32 distance  = pCamera != nullptr ? float3::getDistance( pCamera->getWorldPosition(), pRoot->getWorldPosition() ) : TrafficRules::kNoLimit;
        const bool    bWasFar   = _bFar == SW_TRUE;
        const float32 threshold = bWasFar ? _nearDistance : _nearDistance + _nearHysteresis;
        const bool    bFar      = pVehicle == nullptr || distance > threshold;
        _bFar                   = bFar ? SW_TRUE : SW_FALSE;
        if ( pVehicle == nullptr || bFar == bWasFar )
            return;
        pVehicle->setActive( bFar == false );
        if ( bFar )
            return;
        // 멀리서 진행한 자리 · 빠르기에서 모터를 잇는다
        const SplineSample     sample = path.sampleAtDistance( _distance );
        KinematicVehicleMotor& motor  = pVehicle->getMotor();
        motor.reset( sample._position, OrientationUtil::computeYaw( sample._tangent ) );
        motor.setVelocity( sample._tangent * _speed );
    }

    void TrafficVehicleComponent::leaveLane()
    {
        KinematicVehicleComponent* pVehicle  = getOwner().getComponent<KinematicVehicleComponent>();
        const SceneComponent*      pRoot     = findOwnerScene();
        const bool                 bDetailed = pVehicle != nullptr && pRoot != nullptr;
        if ( pVehicle != nullptr )
            pVehicle->clearAutoInput();
        if ( bDetailed && _bFar == SW_TRUE )
        {
            pVehicle->setActive( true );
            pVehicle->getMotor().reset( pRoot->getWorldPosition(), pRoot->getLocalRotation()._y );
        }
        _lane     = GameObjectHandle{};
        _nextLane = GameObjectHandle{};
        _speed    = 0.0f;
        _bFar     = SW_FALSE;
        _bTaken   = SW_TRUE;
    }

    void TrafficVehicleComponent::drive( GameObjectManager& manager, float32 deltaSeconds )
    {
        if ( _bTaken == SW_TRUE )
            return;
        const VehicleSeatComponent* pDriverSeat = VehicleSeatComponent::findDriverSeat( &getOwner() );
        if ( pDriverSeat != nullptr && pDriverSeat->isFree() == false )
        {
            leaveLane();
            return;
        }

        using Internal                     = TrafficVehicleComponentInternal;
        const GameObject*           pLane  = manager.resolveGameObject( _lane );
        const TrafficLaneComponent* pRule  = pLane != nullptr ? pLane->getComponent<TrafficLaneComponent>() : nullptr;
        const SplinePath*           pPath  = TrafficLaneComponent::findPath( pLane );
        SceneComponent*             pRoot  = findOwnerScene();
        const bool                  bReady = pRule != nullptr && pPath != nullptr;
        if ( bReady == false || pRoot == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Traffic.LaneMissing", "'%#': traffic lane (lane component and spline) is missing - the car does not move", getOwner().getName().c_str() );
            return;
        }
        if ( _nextLane.isValid() == false )
            pickNextLane( *pRule );
        updateDetail( manager, *pPath );

        const float32 length    = pPath->getLength();
        const float32 remaining = length - _distance;
        const float32 desired   = MathUtil::min( _desiredSpeed, pRule->getSpeedLimit() );
        float32       free      = computeLeaderDistance( manager, *pPath, desired );
        const bool    bEnd      = _nextLane.isValid() == false;
        const bool    bStop     = bEnd || TrafficRules::shouldStop( pRule->getLight(), remaining, _speed );
        if ( bStop )
            free = MathUtil::min( free, remaining - TrafficRules::kStopMargin );
        const float32 target = _bStopped == SW_TRUE ? 0.0f : TrafficRules::computeApproachSpeed( desired, free );

        KinematicVehicleComponent* pVehicle = getOwner().getComponent<KinematicVehicleComponent>();
        if ( _bFar == SW_TRUE || pVehicle == nullptr )
        {
            _speed                      = MathUtil::min( target, _speed + TrafficRules::kAcceleration * deltaSeconds );
            _distance                   = MathUtil::min( _distance + _speed * deltaSeconds, length );
            const SplineSample sample   = pPath->sampleAtDistance( _distance );
            float3             rotation = pRoot->getLocalRotation();
            rotation._y                 = OrientationUtil::computeYaw( sample._tangent );
            pRoot->setWorldPosition( sample._position );
            pRoot->setLocalRotation( rotation );
        }
        else
        {
            const KinematicVehicleMotor& motor = pVehicle->getMotor();
            _distance                          = pPath->findClosest( motor.getPosition() )._distance;
            _speed                             = MathUtil::max( motor.getForwardSpeed(), 0.0f );
            const float32 aimDistance          = _distance + Internal::kLookAheadBase + Internal::kLookAheadPerSpeed * _speed;
            // 정지선에 설 차는 다음 차로를 겨누지 않는다 — 겨누면 서기 전에 교차로 쪽으로 꺾여 선을 넘는다
            const SplinePath* pNextPath = aimDistance > length && bStop == false ? TrafficLaneComponent::findPath( manager.resolveGameObject( _nextLane ) ) : nullptr;
            const float3      aim       = pNextPath != nullptr ? pNextPath->sampleAtDistance( aimDistance - length )._position : pPath->sampleAtDistance( aimDistance )._position;

            KinematicVehicleInput input{};
            input._steer         = KinematicVehicleMotor::computeSteerToward( motor.getPosition(), motor.getYaw(), aim, Internal::kSteerGain );
            input._throttle      = MathUtil::clamp( ( target - _speed ) * Internal::kThrottleGain, -1.0f, 1.0f );
            const bool bStanding = _speed < Internal::kStandingSpeed;
            if ( bStanding && target < Internal::kStandingSpeed )
                input._throttle = 0.0f;
            pVehicle->setAutoInput( input );
        }

        const bool bLaneDone = _distance >= length - Internal::kLaneEndSlack;
        if ( bLaneDone && bEnd == false )
        {
            _lane     = _nextLane;
            _nextLane = GameObjectHandle{};
            _distance = 0.0f;
            ++_finishedLaneCount;
        }
    }
} // namespace sw
