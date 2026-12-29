#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/LocomotionMath.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 수평 속도와 보는 요로 이동 방향을 고릅니다. 옆 성분이 앞뒤 성분의 @p sideBias 배를 넘어야 옆걸음입니다(대각선은 앞이나 뒤로 본다).
         * @param idleSpeed 이보다 느리면 `Idle` 입니다(m/s).
         */
        LocomotionDirection classify( const float3& velocity, float32 yaw, bool bOnGround, float32 idleSpeed, float32 sideBias = LocomotionMath::kDefaultSideBias )
        {
            if ( bOnGround == false )
                return LocomotionDirection::Airborne;
            const float32 speed = velocity.getHorizontal().getLength();
            if ( speed < idleSpeed )
                return LocomotionDirection::Idle;
            const float2  local   = LocomotionMath::computeLocalVelocity( velocity, yaw );
            const float32 forward = local._x;
            const float32 right   = local._y;
            if ( MathUtil::abs( right ) > MathUtil::abs( forward ) * sideBias )
                return right > 0.0f ? LocomotionDirection::Right : LocomotionDirection::Left;
            return forward < 0.0f ? LocomotionDirection::Backward : LocomotionDirection::Forward;
        }
    } // namespace

    float2 LocomotionMath::computeLocalVelocity( const float3& velocity, float32 yaw )
    {
        const float3 local = OrientationUtil::rotateByInverseYaw( velocity, yaw );
        return float2{ local._z, local._x }; // (앞, 오른쪽)
    }

    float3 LocomotionMath::computeWorldVelocity( const float2& localVelocity, float32 yaw )
    {
        return OrientationUtil::rotateByYaw( float3{ localVelocity._y, 0.0f, localVelocity._x }, yaw );
    }

    LocomotionDirection LocomotionMath::classifyFrom( LocomotionDirection current, const float3& velocity, float32 yaw, bool bOnGround, float32 idleSpeed, float32 sideBias )
    {
        const bool    bSideNow = current == LocomotionDirection::Left || current == LocomotionDirection::Right;
        const float32 bias     = bSideNow ? 1.0f / MathUtil::max( sideBias, 1.0f ) : sideBias;
        return classify( velocity, yaw, bOnGround, idleSpeed, bias );
    }

    LocomotionDirectionFilter::LocomotionDirectionFilter( Duration minHoldSeconds )
        : _minHold{ minHoldSeconds }
        , _pendingSeconds{ 0.0f }
        , _direction{ LocomotionDirection::Idle }
        , _pending{ LocomotionDirection::Idle }
    {
    }

    LocomotionDirection LocomotionDirectionFilter::update( LocomotionDirection candidate, float32 deltaSeconds )
    {
        // 공중에 뜨고 내리는 것은 바로 — 점프 클립이 늦으면 그것이 튄다.
        const bool bAirChange = candidate == LocomotionDirection::Airborne || _direction == LocomotionDirection::Airborne;
        if ( candidate == _direction || bAirChange )
        {
            _direction      = candidate;
            _pending        = candidate;
            _pendingSeconds = 0.0f;
            return _direction;
        }
        if ( candidate != _pending )
        {
            _pending        = candidate;
            _pendingSeconds = 0.0f;
        }
        _pendingSeconds += MathUtil::max( deltaSeconds, 0.0f );
        if ( _pendingSeconds >= _minHold.toSecondsFloat32() ) // 누적기 _pendingSeconds 가 float 라 견주는 자리에서만 되돌린다
        {
            _direction      = candidate;
            _pendingSeconds = 0.0f;
        }
        return _direction;
    }
} // namespace sw
