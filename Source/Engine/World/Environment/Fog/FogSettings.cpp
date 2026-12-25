#include "pch.h"

#include "Engine/World/Environment/Fog/FogSettings.h"

#include "Core/Math/MathUtil.h"

#include "shared/sky/fog_height_math.hlsli"

namespace sw
{
    float32 FogSettings::computeOpticalDepth( const float3& eye, const float3& point ) const
    {
        const float3  delta  = point - eye;
        const float32 length = MathUtil::sqrt( delta.dot( delta ) );
        if ( length <= 0.0f )
            return 0.0f;
        return shadermath::FogHeightMath::computeOpticalDepth( _density, _heightFalloff, _baseHeight, eye._y, delta._y / length, _startDistance, length );
    }

    float32 FogSettings::computeOpacity( const float3& eye, const float3& point ) const
    {
        return MathUtil::min( _maxOpacity, 1.0f - MathUtil::exp( -computeOpticalDepth( eye, point ) ) );
    }

    float32 FogSettings::computeInscatterWeight( const float3& viewDirection, const float3& toSunDirection ) const
    {
        return shadermath::FogHeightMath::computeInscatterWeight( viewDirection.dot( toSunDirection ), _inscatterExponent );
    }
} // namespace sw
