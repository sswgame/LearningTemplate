#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/GBufferTexelDecoder.h"

#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Client/Render/RenderTargetReadback.h"

#include "shared/surface/shading_model_ids.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    optional<ShadingModelID> GBufferTexelDecoder::decodeShadingModel( float32 encoded )
    {
        const uint32 id = shadermath::ShadingModelPacking::decodeShadingModel( encoded );
        if ( id < static_cast<uint32>( ShadingModelID::Count ) )
            return static_cast<ShadingModelID>( id );
        return nullopt;
    }

    const utf8* GBufferTexelDecoder::getShadingModelName( optional<ShadingModelID> id )
    {
        return id.has_value() && *id < ShadingModelID::Count ? EnumNameCache::getEnumText( *id ) : "Shading model: (out of table)";
    }

    const GBufferLayout::AttachmentDesc* GBufferTexelDecoder::findAttachment( string_view name )
    {
        for ( const GBufferLayout::AttachmentDesc& desc : GBufferLayout::kArrAttachment )
        {
            if ( name == string_view( desc._pName ) )
                return &desc;
        }
        return nullptr;
    }

    void GBufferTexelDecoder::decodeTexel( const GBufferLayout::AttachmentDesc& desc, const float4& raw, vector<GBufferDecodedValue>& outListValue )
    {
        outListValue.clear();
        const float32 arrRaw[4] = { raw._x, raw._y, raw._z, raw._w };
        for ( uint32 channel = 0; channel < desc._channelCount; ++channel )
        {
            const GBufferLayout::AttachmentDesc::ChannelDesc& channelDesc = desc._arrChannel[channel];
            switch ( channelDesc._type )
            {
                case GBufferChannelType::Unused:
                case GBufferChannelType::OctahedralV:
                {
                    break; // v 는 u 와 함께 노멀 하나로 푼다
                }
                case GBufferChannelType::Unorm:
                case GBufferChannelType::VelocityU:
                case GBufferChannelType::VelocityV:
                case GBufferChannelType::Float:
                {
                    // 값 그대로 — 화면 속도는 UV 차이(부호 있는 실수)라 풀 것이 없다.
                    outListValue.push_back( GBufferDecodedValue{
                        channelDesc._pMeaning, float3{ arrRaw[channel], 0.0f, 0.0f },
                        1
                    } );
                    break;
                }
                case GBufferChannelType::OctahedralU:
                {
                    const float32 v = channel + 1 < 4 ? arrRaw[channel + 1] : 0.0f;
                    outListValue.push_back( GBufferDecodedValue{ "Normal", OctahedralNormal::decodeOctant( arrRaw[channel], v ), 3 } );
                    break;
                }
                case GBufferChannelType::ShadingModel:
                {
                    // 셰이더 읽기와 같은 반올림(번호 / 255). 이름 줄이 모델을 말하고 값 칸은 읽은 번호 그대로다(표 밖 번호도).
                    const uint32 number = shadermath::ShadingModelPacking::decodeShadingModel( arrRaw[channel] );
                    outListValue.push_back( GBufferDecodedValue{
                        getShadingModelName( decodeShadingModel( arrRaw[channel] ) ), float3{ static_cast<float32>( number ), 0.0f, 0.0f },
                        1
                    } );
                    break;
                }
            }
        }
    }

    void GBufferTexelDecoder::collectTiles( const GBufferLayout::AttachmentDesc& desc, vector<GBufferTile>& outListTile )
    {
        outListTile.clear();
        uint32     channel = 0;
        const bool bColor  = desc._role == EngineTextureRole::GBufferAlbedo || desc._arrChannel[0]._type == GBufferChannelType::Float;
        if ( bColor )
        {
            outListTile.push_back( GBufferTile{ desc._pName, 0, 3, desc._arrChannel[0]._type } );
            channel = 3;
        }
        while ( channel < desc._channelCount )
        {
            const GBufferLayout::AttachmentDesc::ChannelDesc& channelDesc = desc._arrChannel[channel];
            const bool                                        bPair       = channelDesc._type == GBufferChannelType::OctahedralU || channelDesc._type == GBufferChannelType::VelocityU;
            const uint32                                      count       = bPair ? 2u : 1u;
            if ( channelDesc._type != GBufferChannelType::Unused )
                outListTile.push_back( GBufferTile{ bPair ? desc._pName : channelDesc._pMeaning, channel, count, channelDesc._type } );
            channel += count;
        }
    }

    bool GBufferTexelDecoder::tryMakeTileImage( const RenderTargetReadback& readback, RHIFormat format, const GBufferTile& tile, uint32 width, RenderTargetViewParams::PreviewImage& outImage )
    {
        const RHITextureMipSpan& layout = readback._layout;
        const bool               bEmpty = layout._width == 0 || layout._height == 0;
        if ( bEmpty || width == 0 )
            return false;
        const RenderTargetReadback::TexelReader reader = RenderTargetReadback::makeTexelReader( readback._bytes, layout, format, false );
        outImage._width                                = MathUtil::min( width, layout._width );
        outImage._height                               = MathUtil::max( static_cast<uint32>( static_cast<uint64>( outImage._width ) * layout._height / layout._width ), 1u );

        // 채널 값만 먼저 모은다. 속도의 색 범위는 모두 읽은 뒤에 정해진다.
        vector<float3> listValue;
        listValue.reserve( static_cast<size_t>( outImage._width ) * outImage._height );
        float32 peak = 0.0f;
        for ( uint32 y = 0; y < outImage._height; ++y )
        {
            for ( uint32 x = 0; x < outImage._width; ++x )
            {
                float4 raw{};
                if ( reader.read( x * layout._width / outImage._width, y * layout._height / outImage._height, raw ) == false )
                    return false;
                const float32 arrRaw[4] = { raw._x, raw._y, raw._z, raw._w };
                float3&       value     = listValue.emplace_back( float3{ 0.0f, 0.0f, 0.0f } );
                value._x                = arrRaw[tile._channel];
                if ( tile._channelCount > 1 )
                    value._y = arrRaw[tile._channel + 1];
                if ( tile._channelCount > 2 )
                    value._z = arrRaw[tile._channel + 2];
                peak = MathUtil::max( peak, MathUtil::max( MathUtil::abs( value._x ), MathUtil::abs( value._y ) ) );
            }
        }

        outImage._bytes.resize( listValue.size() * sizeof( uint32 ) );
        for ( size_t index = 0; index < listValue.size(); ++index )
        {
            const uint32 packed = PackUtil::packUnorm8x4( shadeTile( tile, listValue[index], peak ) );
            Memory::copy( outImage._bytes.data() + index * sizeof( uint32 ), &packed, sizeof( uint32 ) );
        }
        return true;
    }

    float4 GBufferTexelDecoder::shadeTile( const GBufferTile& tile, const float3& value, float32 peak )
    {
        switch ( tile._type )
        {
            case GBufferChannelType::OctahedralU:
            {
                const float3 normal = OctahedralNormal::decodeOctant( value._x, value._y );
                return float4{ normal._x * 0.5f + 0.5f, normal._y * 0.5f + 0.5f, normal._z * 0.5f + 0.5f, 1.0f };
            }
            case GBufferChannelType::VelocityU:
            {
                const float32 scale = peak > 0.0f ? 0.5f / peak : 0.0f;
                return float4{ value._x * scale + 0.5f, value._y * scale + 0.5f, 0.5f, 1.0f };
            }
            case GBufferChannelType::ShadingModel:
            {
                const uint32 number = shadermath::ShadingModelPacking::decodeShadingModel( value._x );
                if ( number == 0 )
                    return float4{ 0.0f, 0.0f, 0.0f, 1.0f }; // 그리지 않은 픽셀
                const Color color = Color::fromHueSaturationValue( static_cast<float32>( number ) / static_cast<float32>( ShadingModelID::Count ), 1.0f, 1.0f );
                return float4{ color._r, color._g, color._b, 1.0f };
            }
            case GBufferChannelType::Unused:
            case GBufferChannelType::Unorm:
            case GBufferChannelType::OctahedralV:
            case GBufferChannelType::Float:
            case GBufferChannelType::VelocityV:
            {
                break;
            }
        }
        const bool bColor = tile._channelCount == 3;
        return bColor ? float4{ value._x, value._y, value._z, 1.0f } : float4{ value._x, value._x, value._x, 1.0f };
    }
} // namespace sw::editor
