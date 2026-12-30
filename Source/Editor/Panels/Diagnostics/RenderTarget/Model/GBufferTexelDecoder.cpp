#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/GBufferTexelDecoder.h"

#include "Core/Math/PackedValues.h"

#include "shared/surface/shading_math.hlsli"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    optional<ShadingModelID> GBufferTexelDecoder::decodeShadingModel( float32 encoded )
    {
        const uint32 id = shadermath::ShadingMath::decodeShadingModel( encoded );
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
                    const uint32 number = shadermath::ShadingMath::decodeShadingModel( arrRaw[channel] );
                    outListValue.push_back( GBufferDecodedValue{
                        getShadingModelName( decodeShadingModel( arrRaw[channel] ) ), float3{ static_cast<float32>( number ), 0.0f, 0.0f },
                        1
                    } );
                    break;
                }
            }
        }
    }
} // namespace sw::editor
