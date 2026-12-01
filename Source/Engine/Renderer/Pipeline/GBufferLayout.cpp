#include "pch.h"

#include "Engine/Renderer/Pipeline/GBufferLayout.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"

namespace sw
{
    namespace
    {
        /// 번호 → 이름입니다. 순서는 ShadingModelID 와 같습니다(디버그 표시의 값 줄 이름).
        constexpr auto s_arrShadingModelName = makeKeyedEnumTable<ShadingModelID, const utf8*>( {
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

    ShadingModelID GBufferLayout::decodeShadingModel( float32 encoded )
    {
        const float32 clamped = encoded < 0.0f ? 0.0f : ( encoded > 1.0f ? 1.0f : encoded );
        const uint32  id      = MathUtil::roundToInt<uint32>( clamped * SW_SHADING_MODEL_ID_SCALE ) & ( ( 1u << SW_SHADING_MODEL_ID_BITS ) - 1u );
        return id < static_cast<uint32>( ShadingModelID::Count ) ? static_cast<ShadingModelID>( id ) : ShadingModelID::Count;
    }

    uint32 GBufferLayout::decodeLightingChannels( float32 encoded )
    {
        const float32 clamped = encoded < 0.0f ? 0.0f : ( encoded > 1.0f ? 1.0f : encoded );
        return MathUtil::roundToInt<uint32>( clamped * SW_SHADING_MODEL_ID_SCALE ) >> SW_SHADING_MODEL_ID_BITS;
    }

    const utf8* GBufferLayout::getShadingModelName( ShadingModelID id )
    {
        return id < ShadingModelID::Count ? s_arrShadingModelName[id] : "Shading model: (out of table)";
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
                    // 셰이더 읽기와 같은 반올림(번호 / 255). 이름 줄이 모델을 말한다.
                    const ShadingModelID id = decodeShadingModel( arrRaw[channel] );
                    outListValue.push_back( GBufferDecodedValue{
                        getShadingModelName( id ), float3{ static_cast<float32>( id ), 0.0f, 0.0f },
                        1
                    } );
                    break;
                }
            }
        }
    }
} // namespace sw
