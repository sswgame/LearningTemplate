/**
 * @file BlendVolumeComponentTestAccess.h
 * @brief 테스트가 `BlendVolumeComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/Component/BlendVolumeComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "BlendVolumeComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct BlendVolumeComponentTestAccess @brief `BlendVolumeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BlendVolumeComponentTestAccess
    {
        static constexpr const utf8* kComputeWeight = "computeWeight";

        static float32 computeWeight( const BlendVolumeComponent& self, const float3& position ) { return test::ReflectedMethod<float32( const float3& )>::call( self, kComputeWeight, position ); }
    };
} // namespace sw
