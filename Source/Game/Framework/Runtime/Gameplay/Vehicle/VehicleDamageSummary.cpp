#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageSummary.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/PhysicsBodyDesc.h"

namespace sw
{
    namespace
    {
        constexpr float32 kDentedEngineThrottle = 0.6f;
        constexpr float32 kDentedSteerScale     = 0.6f;
        constexpr float32 kBrokenSteerScale     = 0.3f;
        constexpr float32 kWheelThrottleScale   = 0.7f;  ///< 부서진 바퀴 하나마다
        constexpr float32 kWheelSteerBias       = 0.25f; ///< 부서진 바퀴 하나마다 그쪽으로
    } // namespace

    VehicleDriveModifier VehicleDamageSummary::computeDriveModifier() const
    {
        VehicleDriveModifier modifier{};
        if ( _engineStage == VehiclePartCondition::Dented )
            modifier._throttleScale = kDentedEngineThrottle;
        else if ( _engineStage == VehiclePartCondition::Broken )
            modifier._throttleScale = 0.0f;
        if ( _steeringStage == VehiclePartCondition::Dented )
            modifier._steerScale = kDentedSteerScale;
        else if ( _steeringStage == VehiclePartCondition::Broken )
            modifier._steerScale = kBrokenSteerScale;
        const int32 brokenWheelCount = _brokenLeftWheels + _brokenRightWheels;
        for ( int32 wheelIndex = 0; wheelIndex < brokenWheelCount; ++wheelIndex )
        {
            modifier._throttleScale *= kWheelThrottleScale;
        }
        const float32 bias  = kWheelSteerBias * static_cast<float32>( _brokenRightWheels - _brokenLeftWheels );
        modifier._steerBias = MathUtil::clamp( bias, -1.0f, 1.0f );
        return modifier;
    }
} // namespace sw
