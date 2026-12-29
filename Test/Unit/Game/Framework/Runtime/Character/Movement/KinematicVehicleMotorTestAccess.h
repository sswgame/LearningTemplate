/**
 * @file KinematicVehicleMotorTestAccess.h
 * @brief 테스트가 `KinematicVehicleMotor` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Movement/KinematicVehicleMotor.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "KinematicVehicleMotorTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct KinematicVehicleMotorTestAccess @brief `KinematicVehicleMotor` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KinematicVehicleMotorTestAccess
    {
        static constexpr const utf8* kGetLateralSpeed = "getLateralSpeed";

        static float32 getLateralSpeed( const KinematicVehicleMotor& self ) { return test::ReflectedMethod<float32()>::call( self, kGetLateralSpeed ); }
    };
} // namespace sw
