#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLamp.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct VehicleLampInternal
        {
            static constexpr float32 kMovingSpeed     = 0.5f; ///< 이보다 빠르면 달리는 중이다(m/s) — 뒤로 당기면 제동, 아니면 후진
            static constexpr float32 kInputDeadZone   = 0.1f;
            static constexpr float32 kTurnSteer       = 0.6f; ///< 이보다 크게 꺾으면 방향지시
            static constexpr float32 kTurnSignalSpeed = 8.0f; ///< 이보다 느릴 때만 자동 방향지시(m/s) — 빠른 차선 변경 · 코너링은 켜지 않는다
        };
    } // namespace

    uint32 VehicleLampInput::computeFlags() const
    {
        using Internal = VehicleLampInternal;
        uint32 flags   = 0;
        if ( _bDark )
            flags |= VehicleLampInput::toVehicleLampFlag( VehicleLamp::Headlight ) | VehicleLampInput::toVehicleLampFlag( VehicleLamp::Tail );

        const bool bPullBack  = _throttle < -Internal::kInputDeadZone;
        const bool bForward   = _forwardSpeed > Internal::kMovingSpeed;
        const bool bBraking   = _brake > Internal::kInputDeadZone;
        const bool bSlowsDown = bPullBack && bForward;
        if ( bBraking || bSlowsDown )
            flags |= VehicleLampInput::toVehicleLampFlag( VehicleLamp::Brake );
        if ( bPullBack && bForward == false )
            flags |= VehicleLampInput::toVehicleLampFlag( VehicleLamp::Reverse );

        int32      turn       = _turnIntent;
        const bool bSharp     = MathUtil::abs( _steer ) >= Internal::kTurnSteer;
        const bool bSlow      = MathUtil::abs( _forwardSpeed ) < Internal::kTurnSignalSpeed;
        const bool bAutomatic = turn == 0 && bSharp;
        if ( bAutomatic && bSlow )
            turn = _steer > 0.0f ? 1 : -1;
        if ( turn < 0 || _bHazard )
            flags |= VehicleLampInput::toVehicleLampFlag( VehicleLamp::TurnLeft );
        if ( turn > 0 || _bHazard )
            flags |= VehicleLampInput::toVehicleLampFlag( VehicleLamp::TurnRight );
        return flags;
    }
} // namespace sw
