#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

namespace sw
{
    TrafficLaneComponent::TrafficLaneComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TrafficLaneComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _clock += context.getDeltaTime().count();
    }

    const SplinePath* TrafficLaneComponent::findPath( const GameObject* pLane )
    {
        const SplineComponent* pSpline = pLane != nullptr ? pLane->getComponent<SplineComponent>() : nullptr;
        return pSpline != nullptr && pSpline->getWorldPath().isValid() ? &pSpline->getWorldPath() : nullptr;
    }

    TrafficLight TrafficSignalCycle::computeLight( float32 time ) const
    {
        const float32 period = _greenTime + _yellowTime + _redTime;
        if ( _greenTime <= 0.0f || period <= 0.0f )
            return TrafficLight::Green;
        const float32 phase = MathUtil::fmod( time + _offset, period );
        if ( phase < _greenTime )
            return TrafficLight::Green;
        return phase < _greenTime + _yellowTime ? TrafficLight::Yellow : TrafficLight::Red;
    }

    float32 TrafficRules::computeApproachSpeed( float32 desiredSpeed, float32 freeDistance )
    {
        const float32 stoppable = MathUtil::sqrt( 2.0f * kDeceleration * MathUtil::max( freeDistance, 0.0f ) );
        return MathUtil::min( desiredSpeed, stoppable );
    }

    bool TrafficRules::shouldStop( TrafficLight light, float32 remaining, float32 speed )
    {
        if ( light == TrafficLight::Green )
            return false;
        if ( light == TrafficLight::Red )
            return true;
        // 판정은 더 센 감속으로 한다 — 접근 감속과 같으면 서기 시작한 차가 다음 프레임에 "못 선다" 로 바뀐다
        return remaining - kStopMargin >= speed * speed / ( 2.0f * kHardDeceleration );
    }
} // namespace sw
