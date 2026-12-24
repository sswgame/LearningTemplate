#include "pch.h"

#include "Engine/Rendering/Visual/Component/StrandHairComponent.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void StrandHairComponent::writeDrawData( StrandHairDrawData& outData ) const
    {
        StrandHairShape shape{};
        shape._strandCount = _strandCount;
        shape._pointCount  = _pointCount;
        shape._length      = _length;
        shape._rootRadius  = _rootRadius;
        shape._capAngle    = MathUtil::toRadian( _capAngleDegrees );
        shape._droop       = _droop;

        outData._world = getWorldMatrix();
        shape.sanitize();
        outData._shape          = shape;
        outData._color          = _color.toLinear();
        outData._key            = getComponentID();
        outData._width          = MathUtil::max( _width, 0.0f );
        outData._roughness      = MathUtil::saturate( _roughness );
        outData._stiffness      = MathUtil::saturate( _stiffness );
        outData._damping        = MathUtil::saturate( _damping );
        outData._gravityScale   = MathUtil::max( _gravityScale, 0.0f );
        outData._repulsion      = MathUtil::saturate( _repulsion );
        outData._teleportSerial = getTeleportSerial();
    }
} // namespace sw
