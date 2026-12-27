#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/AircraftFlightDef.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct AircraftFlightDefInternal
        {
            /** @brief 땅에서 방향타(앞바퀴)가 다 듣는 속력(m/s)입니다. */
            static constexpr float32 kRudderFullSpeed = 3.0f;
            /** @brief 회전익이 기울어도 콜렉티브를 이만큼까지만 키웁니다(뒤집히면 무한대가 되지 않게). */
            static constexpr float32 kMinUpright = 0.5f;
        };
    } // namespace

    AircraftPhysicsOutput AircraftFlightDef::step( const AircraftInput& input, const AircraftAxes& axes, const float3& velocity, float32 gravity, float32 deltaTime, float32& inoutThrottle ) const
    {
        using Internal = AircraftFlightDefInternal;
        AircraftPhysicsOutput output;
        const float3          worldUp{ 0.0f, 1.0f, 0.0f };
        if ( _type == AircraftType::Spacecraft )
        {
            // 6DOF 는 공기가 없어 관성으로 난다. 입력이 없는 축의 속도만 비행 보조(`_hoverDamping`, 0 = 없음)가 죽인다
            const auto thrustAlong = [this, &velocity]( const float3& axis, float32 command )
            {
                const float32 amount = command != 0.0f ? command * _thrust : -_hoverDamping * velocity.dot( axis );
                return axis * amount;
            };
            output._acceleration    = worldUp * gravity + thrustAlong( axes._forward, input._surge ) + thrustAlong( axes._right, input._strafe ) +
                                      thrustAlong( axes._up, input._lift );
            output._angularVelocity = axes._right * ( -input._pitch * _pitchRate ) + axes._forward * ( -input._roll * _rollRate ) + axes._up * ( input._yaw * _aero._turnRate );
            return output;
        }
        const float3 drag = velocity * ( -_aero._dragCoefficient * velocity.getLength() );
        // 각속도 부호: 오른쪽 축 + 는 기수 내림, 앞 축 + 는 왼쪽으로 기울임, 위 축 + 는 오른쪽으로 돌기다.
        // 되돌림(`_autoLevel`)은 조종과 반대로 걸리므로 조종을 누르고 있으면 (조종 빠르기 ÷ 되돌림)의 기울기에서 선다.
        const float32 pitch     = -input._pitch * _pitchRate + axes._forward._y * _autoLevel;
        const float32 roll      = -( input._roll * _rollRate + axes._right._y * _autoLevel );
        float32       yaw       = input._yaw * _aero._turnRate;
        float32       authority = 1.0f; // 조종면이 공기를 받는 비율
        if ( _type == AircraftType::Rotorcraft )
        {
            const float32 upright   = MathUtil::max( axes._up._y, Internal::kMinUpright );
            const float32 rotorLift = ( gravity + input._lift * _climbAcceleration - _hoverDamping * velocity._y ) / upright;
            output._acceleration    = axes._up * MathUtil::max( 0.0f, rotorLift ) + drag;
        }
        else
        {
            inoutThrottle              = MathUtil::saturate( inoutThrottle + input._lift * _throttleRate * deltaTime );
            const float32 forwardSpeed = MathUtil::max( 0.0f, velocity.dot( axes._forward ) );
            authority                  = _aero._stallSpeed > 0.0f ? MathUtil::saturate( forwardSpeed / _aero._stallSpeed ) : 1.0f;
            const float3 slip          = axes._right * velocity.dot( axes._right ) + axes._up * velocity.dot( axes._up );
            output._acceleration       = axes._forward * ( _thrust * inoutThrottle ) + axes._up * _aero.computeLiftAcceleration( forwardSpeed, 1.0f, gravity ) + drag -
                                         slip * ( _gripRate * authority );
            yaw                        = yaw * MathUtil::saturate( forwardSpeed / Internal::kRudderFullSpeed ) - axes._right._y * _bankTurnRate * authority;
        }
        output._angularVelocity = axes._right * ( pitch * authority ) + axes._forward * ( roll * authority ) + worldUp * yaw;
        return output;
    }
} // namespace sw
