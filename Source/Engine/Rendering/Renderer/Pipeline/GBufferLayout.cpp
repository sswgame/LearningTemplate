#include "pch.h"

#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"

#include "shared/surface/shading_math.hlsli"

namespace sw
{
    namespace
    {
        /// 번호 → 이름입니다. 순서는 ShadingModelID 와 같습니다(디버그 표시의 값 줄 이름).
        constexpr auto s_arrShadingModelName = EnumArray<ShadingModelID, const utf8*>::makeKeyed( {
            {               ShadingModelID::None,                "Shading model: None"},
            {              ShadingModelID::Unlit,               "Shading model: Unlit"},
            {         ShadingModelID::DefaultLit,          "Shading model: DefaultLit"},
            {         ShadingModelID::Subsurface,          "Shading model: Subsurface"},
            {              ShadingModelID::Cloth,               "Shading model: Cloth"},
            {          ShadingModelID::ClearCoat,           "Shading model: ClearCoat"},
            {               ShadingModelID::Hair,                "Shading model: Hair"},
            {                ShadingModelID::Eye,                 "Shading model: Eye"},
            {    ShadingModelID::ThinTranslucent,     "Shading model: ThinTranslucent"},
            {        ShadingModelID::Anisotropic,         "Shading model: Anisotropic"},
            {     ShadingModelID::SubsurfaceCoat,      "Shading model: SubsurfaceCoat"},
            {          ShadingModelID::ClothCoat,           "Shading model: ClothCoat"},
            {ShadingModelID::ThinTranslucentCoat, "Shading model: ThinTranslucentCoat"},
        } );
    } // namespace

    optional<ShadingModelID> GBufferLayout::decodeShadingModel( float32 encoded )
    {
        const uint32 id = shadermath::ShadingMath::decodeShadingModel( encoded );
        if ( id < static_cast<uint32>( ShadingModelID::Count ) )
            return static_cast<ShadingModelID>( id );
        return nullopt;
    }

    const utf8* GBufferLayout::getShadingModelName( optional<ShadingModelID> id )
    {
        return id.has_value() && *id < ShadingModelID::Count ? s_arrShadingModelName[*id] : "Shading model: (out of table)";
    }

    const GBufferAttachmentDesc* GBufferLayout::findAttachment( string_view name )
    {
        for ( const GBufferAttachmentDesc& desc : kArrAttachment )
        {
            if ( name == string_view( desc._pName ) )
                return &desc;
        }
        return nullptr;
    }

    void GBufferLayout::decodeTexel( const GBufferAttachmentDesc& desc, const float4& raw, vector<GBufferDecodedValue>& outListValue )
    {
        outListValue.clear();
        const float32 arrRaw[4] = { raw._x, raw._y, raw._z, raw._w };
        for ( uint32 channel = 0; channel < desc._channelCount; ++channel )
        {
            const GBufferChannelDesc& channelDesc = desc._arrChannel[channel];
            switch ( channelDesc._kind )
            {
                case GBufferChannelKind::Unused:
                case GBufferChannelKind::OctahedralV:
                {
                    break; // v 는 u 와 함께 노멀 하나로 푼다
                }
                case GBufferChannelKind::Unorm:
                case GBufferChannelKind::VelocityU:
                case GBufferChannelKind::VelocityV:
                case GBufferChannelKind::Float:
                {
                    // 값 그대로 — 화면 속도는 UV 차이(부호 있는 실수)라 풀 것이 없다.
                    outListValue.push_back( GBufferDecodedValue{
                        channelDesc._pMeaning, float3{ arrRaw[channel], 0.0f, 0.0f },
                        1
                    } );
                    break;
                }
                case GBufferChannelKind::OctahedralU:
                {
                    const float32 v = channel + 1 < 4 ? arrRaw[channel + 1] : 0.0f;
                    outListValue.push_back( GBufferDecodedValue{ "Normal", OctahedralNormal::decodeOctant( arrRaw[channel], v ), 3 } );
                    break;
                }
                case GBufferChannelKind::ShadingModel:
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
} // namespace sw
