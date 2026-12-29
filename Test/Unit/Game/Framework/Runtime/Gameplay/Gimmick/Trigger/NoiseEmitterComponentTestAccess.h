/**
 * @file NoiseEmitterComponentTestAccess.h
 * @brief 테스트가 `NoiseEmitterComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "NoiseEmitterComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NoiseEmitterComponentTestAccess @brief `NoiseEmitterComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NoiseEmitterComponentTestAccess
    {
        static constexpr const utf8* kStepOnce = "stepOnce";
        static constexpr const utf8* kEmit = "emit";

        static void stepOnce( NoiseEmitterComponent& self ) { test::ReflectedMethod<void()>::call( self, kStepOnce ); }
        static void emit( NoiseEmitterComponent& self, float32 radius ) { test::ReflectedMethod<void( float32 )>::call( self, kEmit, radius ); }
    };
} // namespace sw
