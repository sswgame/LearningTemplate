/**
 * @file SceneComponentTestAccess.h
 * @brief 테스트가 `SceneComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/Component/SceneComponent.h"

#if defined( SW_SHIPPING )
    #error "SceneComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SceneComponentTestAccess @brief `SceneComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneComponentTestAccess
    {
        static uint16 getOriginShiftSerial( const SceneComponent& self ) { return self.getOriginShiftSerial(); }
        static float3 getWorldScale( const SceneComponent& self ) { return self.getWorldScale(); }
    };
} // namespace sw
