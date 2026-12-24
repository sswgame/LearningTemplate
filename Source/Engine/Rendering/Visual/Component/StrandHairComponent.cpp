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
        if ( _groomAssetPath != _groom.path() )
        {
            _groomAssetPath = string{ _groom.path() };
            _groomAsset     = _groom.acquire(); // 읽지 못하면 비고, 같은 경로는 다시 시도하지 않는다(로더가 까닭을 남겼다)
        }
        outData._pGroom = _groomAsset.snapshot();
        if ( outData._pGroom != nullptr )
        {
            shape._strandCount = outData._pGroom->getStrandCount();
            shape._pointCount  = outData._pGroom->_pointCount;
        }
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
