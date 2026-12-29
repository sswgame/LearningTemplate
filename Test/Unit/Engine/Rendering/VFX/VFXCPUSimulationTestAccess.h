/**
 * @file VFXCPUSimulationTestAccess.h
 * @brief 테스트가 `VFXCPUSimulation` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/VFX/VFXCPUSimulation.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "VFXCPUSimulationTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VFXCPUSimulationTestAccess @brief `VFXCPUSimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VFXCPUSimulationTestAccess
    {
        static constexpr const utf8* kStep = "step";

        static void step( VFXCPUSimulation& self, float32 stepSeconds, const IVFXCollisionScene* pCollision ) { test::ReflectedMethod<void( float32, const IVFXCollisionScene* )>::call( self, kStep, stepSeconds, pCollision ); }
    };
} // namespace sw
