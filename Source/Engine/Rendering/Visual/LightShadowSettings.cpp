#include "pch.h"

#include "Engine/Rendering/Visual/LightShadowSettings.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"

namespace sw
{
    LightShadowSettings LightShadowSettings::makeClamped() const
    {
        LightShadowSettings clamped  = *this;
        clamped._sourceSize          = MathUtil::max( _sourceSize, 0.0f );
        clamped._contactShadowLength = MathUtil::max( _contactShadowLength, 0.0f );
        return clamped;
    }

    void LightShadowSettings::writeGPULightProperties( GPULight& outLight ) const
    {
        const LightShadowSettings clamped = makeClamped();
        outLight._extra._x                = clamped._sourceSize;
        outLight._extra._y                = clamped._contactShadowLength;
    }
} // namespace sw
