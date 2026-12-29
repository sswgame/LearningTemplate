/**
 * @file NoiseEmitterComponentTestAccess.h
 * @brief 테스트가 `NoiseEmitterComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponent.h"

#if defined( SW_SHIPPING )
    #error "NoiseEmitterComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NoiseEmitterComponentTestAccess @brief `NoiseEmitterComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NoiseEmitterComponentTestAccess
    {
        static void stepOnce( NoiseEmitterComponent& self ) { self.stepOnce(); }
        static void emit( NoiseEmitterComponent& self, float32 radius ) { self.emit( radius ); }
    };
} // namespace sw
