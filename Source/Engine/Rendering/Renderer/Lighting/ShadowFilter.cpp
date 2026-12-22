#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/ShadowFilter.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    float32 ShadowFilter::computeDirectionalPenumbraScale( float32 depthRange, float32 sourceAngle, float32 texelWorldSize )
    {
        if ( texelWorldSize <= MathUtil::kEpsilon || sourceAngle <= 0.0f )
            return 0.0f;
        return depthRange * 2.0f * MathUtil::tan( sourceAngle * 0.5f ) / texelWorldSize;
    }

    float4 ShadowFilter::makeShaderParams( ShadowFilterMode mode, float32 directionalPenumbraScale )
    {
        return float4{ static_cast<float32>( mode ), directionalPenumbraScale, kMaxKernelRadiusTexels, kMinKernelRadiusTexels };
    }
} // namespace sw
