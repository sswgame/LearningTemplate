#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficRules.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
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
