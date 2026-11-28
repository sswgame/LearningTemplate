#include "pch.h"

#include "Engine/Graphics/Texture/TextureLayerBakeRequest.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"

namespace sw
{
    RHIPipelineStateDesc TextureLayerBakeRequest::makePSODesc( const string& shaderPath, RHIFormat targetFormat )
    {
        RHIPipelineStateDesc desc{};
        desc._vertexShaderPath               = shaderPath;
        desc._pixelShaderPath                = shaderPath;
        desc._vertexEntryPoint               = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
        desc._pixelEntryPoint                = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
        desc._numRenderTargets               = 2;
        desc._arrRTVFormat[0]                = targetFormat;
        desc._arrRTVFormat[1]                = targetFormat;
        desc._depthStencilFormat             = RHIFormat::Unknown;
        desc._renderState._bEnableDepthWrite = SW_FALSE;
        return desc;
    }

    uint32 TextureLayerBakeConstants::encodeUnorm16( float32 value, float32 minValue, float32 maxValue )
    {
        const float32 range = maxValue - minValue;
        const float32 unit  = range > 0.0f ? MathUtil::saturate( ( value - minValue ) / range ) : 0.0f;
        return static_cast<uint32>( MathUtil::round( unit * static_cast<float32>( kUnorm16Max ) ) );
    }

    float32 TextureLayerBakeConstants::decodeUnorm16( uint32 step, float32 minValue, float32 maxValue )
    {
        return minValue + static_cast<float32>( step & kUnorm16Max ) / static_cast<float32>( kUnorm16Max ) * ( maxValue - minValue );
    }

    uint32 TextureLayerBakeConstants::encodeUnorm8( float32 value )
    {
        return static_cast<uint32>( MathUtil::round( MathUtil::saturate( value ) * static_cast<float32>( kUnorm8Max ) ) );
    }

    void TextureLayerBakeConstants::packLayer( const TextureLayerBakeLayer& layer )
    {
        at( RootDword::Color ) = encodeUnorm8( layer._color._x ) | ( encodeUnorm8( layer._color._y ) << 8 ) | ( encodeUnorm8( layer._color._z ) << 16 ) |
                                 ( encodeUnorm8( layer._color._w ) << 24 );
        at( RootDword::Offset ) = encodeUnorm16( layer._offset._x, 0.0f, 1.0f ) | ( encodeUnorm16( layer._offset._y, 0.0f, 1.0f ) << 16 );
        at( RootDword::Scale )  = encodeUnorm16( layer._scale._x, kMinScale, kMaxScale ) | ( encodeUnorm16( layer._scale._y, kMinScale, kMaxScale ) << 16 );
        uint32 rotationFlags    = encodeUnorm16( layer._rotationRadians * MathUtil::kRadianToDegree, -kMaxRotation, kMaxRotation ) | ( static_cast<uint32>( layer._blend & kBlendMask ) << kBlendShift );
        if ( layer._bPlaced == SW_TRUE )
            rotationFlags |= kFlagPlaced;
        if ( layer._bMirror == SW_TRUE )
            rotationFlags |= kFlagMirror;
        at( RootDword::RotationFlags ) = rotationFlags;
        at( RootDword::RegionMin )     = encodeUnorm16( layer._regionMin._x, 0.0f, 1.0f ) | ( encodeUnorm16( layer._regionMin._y, 0.0f, 1.0f ) << 16 );
        at( RootDword::RegionMax )     = encodeUnorm16( layer._regionMax._x, 0.0f, 1.0f ) | ( encodeUnorm16( layer._regionMax._y, 0.0f, 1.0f ) << 16 );
        at( RootDword::Surface )       = encodeUnorm8( layer._roughness ) | ( encodeUnorm8( layer._roughnessWeight ) << 8 ) | ( encodeUnorm8( layer._metallic ) << 16 ) |
                                   ( encodeUnorm8( layer._metallicWeight ) << 24 );
    }
} // namespace sw
