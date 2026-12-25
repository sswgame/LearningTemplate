#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/ShadowFilter.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    static_assert( static_cast<uint32>( ShadowFilterMode::Pcf3x3 ) == SW_SHADOW_FILTER_PCF, "ShadowFilterMode 와 binding_slots.hlsli SW_SHADOW_FILTER_PCF 가 다르다" );
    static_assert( static_cast<uint32>( ShadowFilterMode::Pcss ) == SW_SHADOW_FILTER_PCSS, "ShadowFilterMode 와 binding_slots.hlsli SW_SHADOW_FILTER_PCSS 가 다르다" );
    static_assert( static_cast<uint32>( ShadowFilterMode::Exponential ) == SW_SHADOW_FILTER_EXPONENTIAL, "ShadowFilterMode 와 binding_slots.hlsli SW_SHADOW_FILTER_EXPONENTIAL 이 다르다" );
    static_assert( static_cast<uint32>( ShadowFilterMode::Variance ) == SW_SHADOW_FILTER_VARIANCE, "ShadowFilterMode 와 binding_slots.hlsli SW_SHADOW_FILTER_VARIANCE 가 다르다" );

    float32 ShadowFilter::computeDirectionalPenumbraScale( float32 depthRange, float32 sourceAngle, float32 texelWorldSize )
    {
        if ( texelWorldSize <= MathUtil::kEpsilon || sourceAngle <= 0.0f )
            return 0.0f;
        return depthRange * 2.0f * MathUtil::tan( sourceAngle * 0.5f ) / texelWorldSize;
    }

    float32 ShadowFilter::computeDepthRange( const float4x4& lightViewProj )
    {
        // 행 벡터 규약이라 NDC 깊이의 기울기는 셋째 열이다. 평행광이라 w 는 1 이다.
        const float32 slope = float3{ lightViewProj._13, lightViewProj._23, lightViewProj._33 }.getLength();
        return slope > MathUtil::kEpsilon ? 1.0f / slope : 0.0f;
    }

    bool ShadowFilter::usesMomentMap( ShadowFilterMode mode )
    {
        return mode == ShadowFilterMode::Exponential || mode == ShadowFilterMode::Variance;
    }

    float4 ShadowFilter::makeShaderParams( ShadowFilterMode mode, float32 directionalPenumbraScale, float32 depthRange )
    {
        const float32 modeValue = static_cast<float32>( mode );
        if ( mode == ShadowFilterMode::Exponential )
            return float4{ modeValue, depthRange, kExponentialShadowExponent, 0.0f };
        if ( mode == ShadowFilterMode::Variance )
            return float4{ modeValue, depthRange, kVarianceShadowMinVariance, kVarianceShadowBleedReduction };
        return float4{ modeValue, directionalPenumbraScale, kMaxKernelRadiusTexels, kMinKernelRadiusTexels };
    }
} // namespace sw
