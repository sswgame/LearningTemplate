#include "pch.h"

#include "Engine/Rendering/Graphics/Texture/TextureLayerBakeRequest.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"

namespace sw
{
    RHIPipelineStateDesc TextureLayerBakeRequest::makePSODesc( const string& shaderPath, RHIFormat targetFormat )
    {
        return RHIPipelineStateDesc::makeFullScreen( shaderPath, targetFormat, 2 );
    }

    uint32 TextureLayerBakeConstants::encodeUnorm16( float32 value, float32 minValue, float32 maxValue )
    {
        const float32 range = maxValue - minValue;
        const float32 unit  = range > 0.0f ? MathUtil::saturate( ( value - minValue ) / range ) : 0.0f;
        return MathUtil::roundToInt<uint32>( unit * static_cast<float32>( kUnorm16Max ) );
    }

    float32 TextureLayerBakeConstants::decodeUnorm16( uint32 step, float32 minValue, float32 maxValue )
    {
        return minValue + static_cast<float32>( step & kUnorm16Max ) / static_cast<float32>( kUnorm16Max ) * ( maxValue - minValue );
    }

    uint32 TextureLayerBakeConstants::encodeUnorm16x2( const float2& value, float32 minValue, float32 maxValue )
    {
        return encodeUnorm16( value._x, minValue, maxValue ) | ( encodeUnorm16( value._y, minValue, maxValue ) << 16 );
    }

    void TextureLayerBakeConstants::packLayer( const TextureLayerBakeLayer& layer )
    {
        at( RootDword::Color )  = PackUtil::packUnorm8x4( layer._color );
        at( RootDword::Offset ) = encodeUnorm16x2( layer._offset, 0.0f, 1.0f );
        at( RootDword::Scale )  = encodeUnorm16x2( layer._scale, kMinScale, kMaxScale );
        uint32 rotationFlags    = encodeUnorm16( layer._rotationRadians * MathUtil::kRadianToDegree, -kMaxRotation, kMaxRotation ) | ( static_cast<uint32>( layer._blend & kBlendMask ) << kBlendShift );
        if ( layer._bPlaced == SW_TRUE )
            rotationFlags |= kFlagPlaced;
        if ( layer._bMirror == SW_TRUE )
            rotationFlags |= kFlagMirror;
        at( RootDword::RotationFlags ) = rotationFlags;
        at( RootDword::RegionMin )     = encodeUnorm16x2( layer._regionMin, 0.0f, 1.0f );
        at( RootDword::RegionMax )     = encodeUnorm16x2( layer._regionMax, 0.0f, 1.0f );
        at( RootDword::Surface )       = PackUtil::packUnorm8x4( float4{ layer._roughness, layer._roughnessWeight, layer._metallic, layer._metallicWeight } );
    }
} // namespace sw
