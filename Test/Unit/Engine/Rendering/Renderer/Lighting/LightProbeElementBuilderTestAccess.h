/**
 * @file LightProbeElementBuilderTestAccess.h
 * @brief 테스트가 `LightProbeElementBuilder` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "LightProbeElementBuilderTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LightProbeElementBuilderTestAccess @brief `LightProbeElementBuilder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LightProbeElementBuilderTestAccess
    {
        static constexpr const utf8* kComputeRealtimeElementCount = "computeRealtimeElementCount";

        static uint32 computeRealtimeElementCount( uint32 probeCount ) { return test::ReflectedMethod<uint32( uint32 )>::callStatic<LightProbeElementBuilder>( kComputeRealtimeElementCount, probeCount ); }
    };
} // namespace sw
