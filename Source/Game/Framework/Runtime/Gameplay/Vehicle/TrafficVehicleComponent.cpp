#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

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
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

namespace sw
{
    namespace
    {
        struct TrafficVehicleComponentInternal
        {
            static constexpr float32 kLookAheadBase     = 3.0f; ///< 조향이 겨누는 앞 거리(m)
            static constexpr float32 kLookAheadPerSpeed = 0.4f; ///< 속도 1 m/s 마다 더하는 앞 거리(m)
            static constexpr float32 kSteerGain         = 2.0f;
            static constexpr float32 kThrottleGain      = 2.0f; ///< 속도 차 1 m/s 마다의 페달. 작으면 감속 곡선을 늦게 따라가 정지선을 넘는다
            static constexpr float32 kLaneEndSlack      = 0.5f; ///< 끝에서 이 안이면 다음 차로다(m)
            static constexpr float32 kStandingSpeed     = 0.2f; ///< 이보다 느리면 선 것이다 — 더 당기면 후진하므로 페달을 놓는다

            /** @brief 오브젝트의 차로 곡선입니다. 차로가 아니거나 곡선이 비었으면 nullptr 입니다. */
            static const SplinePath* findPath( const GameObject* pLane )
            {
                const SplineComponent* pSpline = pLane != nullptr ? pLane->getComponent<SplineComponent>() : nullptr;
                return pSpline != nullptr && pSpline->getWorldPath().isValid() ? &pSpline->getWorldPath() : nullptr;
            }
        };
    } // namespace

    TrafficVehicleComponent::TrafficVehicleComponent( GameObject& owner )
        : Component{ owner }
        , _bFar{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void TrafficVehicleComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _random.setSeed( _seed );
    }

    void TrafficVehicleComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameSeconds = context.getDeltaTime().count();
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

    float32 TrafficVehicleComponent::computeLeaderDistance( const GameObjectManager& manager, float32 laneLength ) const
    {
        float32 freeDistance = TrafficRules::kNoLimit;
        // shortcut: 통행 차 전체를 훑는다(O(n²)). 차가 수백 대가 되면 차로마다 차 목록을 둔다
        for ( const TrafficVehicleComponent* pOther : manager.getComponentRegistry().getAll<TrafficVehicleComponent>() )
        {
            if ( pOther == this )
                continue;
            float32 ahead = TrafficRules::kNoLimit;
            // 같은 거리(합류)면 id 가 큰 쪽이 앞차다 — 둘 다 서로를 기다리면 멈춘다
            const bool bTiedAhead = pOther->_distance == _distance && pOther->getComponentID() > getComponentID();
            const bool bAhead     = pOther->_distance > _distance || bTiedAhead;
            if ( pOther->_lane == _lane && bAhead )
                ahead = pOther->_distance - _distance;
            else if ( pOther->_lane == _nextLane )
                ahead = laneLength - _distance + pOther->_distance;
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

    void TrafficVehicleComponent::drive( GameObjectManager& manager, float32 deltaSeconds )
    {
        using Internal                     = TrafficVehicleComponentInternal;
        const GameObject*           pLane  = manager.resolveGameObject( _lane );
        const TrafficLaneComponent* pRule  = pLane != nullptr ? pLane->getComponent<TrafficLaneComponent>() : nullptr;
        const SplinePath*           pPath  = Internal::findPath( pLane );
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
        float32       free      = computeLeaderDistance( manager, length );
        const bool    bEnd      = _nextLane.isValid() == false;
        const bool    bStop     = bEnd || TrafficRules::shouldStop( pRule->getLight(), remaining, _speed );
        if ( bStop )
            free = MathUtil::min( free, remaining - TrafficRules::kStopMargin );
        const float32 target = TrafficRules::computeApproachSpeed( MathUtil::min( _desiredSpeed, pRule->getSpeedLimit() ), free );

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
            const SplinePath* pNextPath = aimDistance > length && bStop == false ? Internal::findPath( manager.resolveGameObject( _nextLane ) ) : nullptr;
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
