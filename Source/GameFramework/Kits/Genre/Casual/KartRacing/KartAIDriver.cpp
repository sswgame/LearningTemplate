#include "pch.h"

#include "GameFramework/Kits/Genre/Casual/KartRacing/KartAIDriver.h"

#include "Core/Math/MathUtil.h"

#include "GameFramework/Kits/Genre/Casual/KartRacing/KartTrack.h"

namespace sw
{
    KartAIDriver::KartAIDriver()
        : _settings{}
        , _driftSide{ 0 }
    {
    }

    KinematicVehicleInput KartAIDriver::computeInput( const KartTrack& track, const KinematicVehicleMotor& motor, float32 trackDistance )
    {
        KinematicVehicleInput input;
        if ( track.isValid() == false )
            return input;
        const float32 speed     = MathUtil::max( 0.0f, motor.getForwardSpeed() );
        const float32 lookAhead = _settings._lookAheadBase + _settings._lookAheadPerSpeed * speed;

        // 1) 앞 곡선: 도는 쪽 안으로 레이싱 라인을 붙인다(오른쪽으로 돌면 오른쪽 +).
        const float32 corner      = track.computeHeadingChange( trackDistance, _settings._cornerLookAhead );
        const float32 cornerRatio = _settings._cornerAngle > 0.0f ? MathUtil::clamp( corner / _settings._cornerAngle, -1.0f, 1.0f ) : 0.0f;
        const float32 lineOffset  = cornerRatio * _settings._racingLine * track.getWidth() * 0.5f;

        const KartTrackFrame target = track.sample( trackDistance + lookAhead );
        const float32        aimX   = target._position._x + target._right._x * lineOffset;
        const float32        aimZ   = target._position._z + target._right._z * lineOffset;
        const float3&        here   = motor.getPosition();
        const float32        aimYaw = MathUtil::atan2( aimX - here._x, aimZ - here._z );
        const float32        error  = MathUtil::wrapAngle( aimYaw - motor.getYaw() );
        input._steer                = MathUtil::clamp( error * _settings._steerGain, -1.0f, 1.0f );

        // 2) 페달: 아주 급한 곡선에서만 늦춘다.
        const float32 absCorner = MathUtil::abs( corner );
        input._throttle         = absCorner > _settings._brakeAngle ? _settings._brakeThrottle : 1.0f;

        // 3) 드리프트: 큰 곡선 앞에서 그쪽으로 걸고, 곡선이 펴지면 놓는다(미니터보를 받는다).
        const float32 driftMinSpeed = motor.getSettings()._drift._minSpeed;
        const int32   cornerSide    = corner > 0.0f ? 1 : -1;
        if ( _driftSide == 0 )
        {
            const bool bSharp = absCorner >= _settings._driftStartAngle && speed >= driftMinSpeed;
            if ( bSharp )
                _driftSide = cornerSide;
        }
        else
        {
            const bool bStraightened = absCorner <= _settings._driftEndAngle || cornerSide != _driftSide;
            const bool bTooSlow      = motor.isDrifting() == false && speed < driftMinSpeed;
            if ( bStraightened || bTooSlow )
                _driftSide = 0;
        }
        if ( _driftSide != 0 )
        {
            input._bDriftHeld = SW_TRUE;
            // 걸 때는 그쪽으로 꺾어야 걸린다. 건 뒤의 조향은 조이기와 풀기이므로 오차를 그대로 쓴다.
            if ( motor.isDrifting() == false )
                input._steer = static_cast<float32>( _driftSide );
        }
        return input;
    }

    bool KartAIDriver::shouldUseItem( const KartAIContext& context ) const
    {
        if ( context._bHasItem == SW_FALSE || context._itemHeldTime < static_cast<float32>( _settings._itemUseDelaySeconds.toSeconds() ) )
            return false;
        if ( context._itemHeldTime >= static_cast<float32>( _settings._itemMaxHoldSeconds.toSeconds() ) )
            return true;
        switch ( context._itemKind )
        {
            case KartItemKind::Banana:
                return 0.0f <= context._gapBehind && context._gapBehind <= _settings._bananaRange;
            case KartItemKind::GreenShell:
            case KartItemKind::RedShell:
                return 0.0f <= context._gapAhead && context._gapAhead <= _settings._shellRange;
            case KartItemKind::Shield:
                return context._bShielded == SW_FALSE;
            case KartItemKind::Booster:
            case KartItemKind::LeaderShell:
                return true;
        }
        return false;
    }
} // namespace sw
