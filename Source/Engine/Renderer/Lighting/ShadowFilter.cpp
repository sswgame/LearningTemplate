#include "pch.h"

#include "Engine/Renderer/Lighting/ShadowFilter.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/Lighting/ShadingMath.h"

namespace sw
{
    ShadowFilterMode ShadowFilter::getActiveMode( int32 value )
    {
        const bool bValid = 0 <= value && value < static_cast<int32>( ShadowFilterMode::Count );
        SW_ASSERT( bValid && "gv_shadowFilter is outside ShadowFilterMode" );
        if ( bValid )
            return static_cast<ShadowFilterMode>( value );
        // 검사 없는 구성은 프레임을 멈출 수 없어 그 프레임을 값싼 단계로 그린다. 오류는 한 번 남긴다.
        SW_LOG_ERROR_ONCE_ID( "ShadowFilter.InvalidMode", "gv_shadowFilter=%# is not a shadow filter (0 PCF 3x3, 1 PCSS) - drawing PCF 3x3", value );
        return ShadowFilterMode::Pcf3x3;
    }

    float32 ShadowFilter::computeDirectionalPenumbraScale( float32 depthRange, float32 sourceAngle, float32 texelWorldSize )
    {
        if ( texelWorldSize <= MathUtil::kEpsilon || sourceAngle <= 0.0f )
            return 0.0f;
        return depthRange * 2.0f * MathUtil::tan( sourceAngle * 0.5f ) / texelWorldSize;
    }

    float32 ShadowFilter::computeDirectionalKernelRadius( float32 receiverDepth, float32 blockerDepth, float32 penumbraScale, float32 cascadeScale )
    {
        return shadermath::ShadingMath::computeDirectionalShadowKernelRadius( receiverDepth, blockerDepth, penumbraScale, cascadeScale, kMinKernelRadiusTexels, kMaxKernelRadiusTexels );
    }

    float32 ShadowFilter::computeLocalKernelRadius( float32 receiverDistance, float32 blockerDistance, float32 sourceRadius, float32 texelAngle )
    {
        return shadermath::ShadingMath::computeLocalShadowKernelRadius( receiverDistance, blockerDistance, sourceRadius, texelAngle, kMinKernelRadiusTexels, kMaxKernelRadiusTexels );
    }

    float32 ShadowFilter::linearizePerspectiveDepth( float32 ndcDepth, float32 nearPlane, float32 farPlane )
    {
        return shadermath::ShadingMath::linearizePerspectiveDepth( ndcDepth, nearPlane, farPlane );
    }

    float4 ShadowFilter::makeShaderParams( ShadowFilterMode mode, float32 directionalPenumbraScale )
    {
        return float4{ static_cast<float32>( mode ), directionalPenumbraScale, kMaxKernelRadiusTexels, kMinKernelRadiusTexels };
    }
} // namespace sw
