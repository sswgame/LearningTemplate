/**
 * @file SceneComponentTestAccess.h
 * @brief 테스트가 `SceneComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SceneComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SceneComponentTestAccess @brief `SceneComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneComponentTestAccess
    {
        static constexpr const utf8* kGetOriginShiftSerial = "getOriginShiftSerial";
        static constexpr const utf8* kGetWorldScale = "getWorldScale";

        static uint16 getOriginShiftSerial( const SceneComponent& self ) { return test::ReflectedMethod<uint16()>::call( self, kGetOriginShiftSerial ); }
        static float3 getWorldScale( const SceneComponent& self ) { return test::ReflectedMethod<float3()>::call( self, kGetWorldScale ); }
    };
} // namespace sw
