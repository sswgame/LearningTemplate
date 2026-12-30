#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/GBufferTexelDecoder.h"

#include "shared/surface/shading_math.hlsli"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGBufferTexelDecoder )

// 렌더 타깃 창의 G버퍼 값 풀이 — 명세(`GBufferLayout`)와 셰이더 읽기의 식을 따른다.

using namespace sw;
using namespace sw::editor;

/**
 * @brief [GBufferTexelDecoderTest] 이름으로 G버퍼 첨부를 찾고, G버퍼 첨부가 아닌 이름은 없다
 */
SW_TEST_CASE( GBufferTexelDecoderTest, FindsAttachmentsByName )
{
    for ( const GBufferLayout::AttachmentDesc& desc : GBufferLayout::kArrAttachment )
    {
        SW_EXPECT_TRUE( GBufferTexelDecoder::findAttachment( desc._pName ) == &desc );
    }
    SW_EXPECT_TRUE( GBufferTexelDecoder::findAttachment( "SceneColor" ) == nullptr );
}

/**
 * @brief [GBufferTexelDecoderTest] 값 풀이는 셰이더 읽기와 같다 — 노멀 칸 (0, 0) 은 +Z, 머티리얼 칸은 금속도 · 거칠기 · 반사율 · 가림, 알베도 알파는 셰이딩 모델 번호
 */
SW_TEST_CASE( GBufferTexelDecoderTest, DecodeFollowsTheShaderEncoding )
{
    vector<GBufferDecodedValue> listValue;
    GBufferTexelDecoder::decodeTexel( GBufferLayout::kArrAttachment[1], float4{ 0.0f, 0.0f, 0.0f, 0.0f }, listValue );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listValue.size() ) );
    SW_EXPECT_EQUAL( 3u, listValue[0]._componentCount );
    SW_EXPECT_NEAR( 1.0f, listValue[0]._value._z, 1.0e-5f );

    GBufferTexelDecoder::decodeTexel( GBufferLayout::kArrAttachment[2], float4{ 0.25f, 0.75f, 0.5f, 1.0f }, listValue );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listValue.size() ) ); // 금속도 · 거칠기 · 반사율 · 가림
    SW_EXPECT_NEAR( 0.25f, listValue[0]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.75f, listValue[1]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, listValue[2]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, listValue[3]._value._x, 1.0e-6f );

    GBufferTexelDecoder::decodeTexel( GBufferLayout::kArrAttachment[0], float4{ 0.5f, 0.5f, 0.5f, shadermath::ShadingMath::encodeShadingModel( static_cast<uint32>( ShadingModelID::Cloth ), 0b101u ) }, listValue );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listValue.size() ) );
    SW_EXPECT_NEAR( static_cast<float32>( ShadingModelID::Cloth ), listValue[3]._value._x, 1.0e-6f );
    SW_EXPECT_TRUE( string_view( listValue[3]._pName ) == "Shading model: Cloth" );
}

/**
 * @brief [GBufferTexelDecoderTest] 셰이딩 모델 번호와 조명 채널 넷은 8 비트 UNORM 칸을 지나도 그대로 돌아온다 — 클리어 0 은 None(그리지 않음), 표 밖 값은 Count
 * @details 채널 비트가 번호를 바꾸면(번호 칸을 덮으면) 디퍼드가 다른 셰이딩 모델로 푼다. 채널 넷 밖의 비트는 칸이 없어 버린다.
 */
SW_TEST_CASE( GBufferTexelDecoderTest, ShadingModelRoundTripsThroughUnorm8 )
{
    const uint32 arrChannelMask[] = { 0u, 1u, 0b1010u, 0xFu, 0xFFFFFFu };
    for ( const ShadingModelID shadingModelID : EnumRange<ShadingModelID>{} )
    {
        for ( const uint32 channels : arrChannelMask )
        {
            const float32 encoded   = shadermath::ShadingMath::encodeShadingModel( static_cast<uint32>( shadingModelID ), channels );
            const float32 quantized = static_cast<float32>( MathUtil::roundToInt<uint32>( encoded * 255.0f ) ) / 255.0f; // RGBA8 에 적고 읽은 값
            SW_EXPECT_TRUE( GBufferTexelDecoder::decodeShadingModel( quantized ) == shadingModelID );
            SW_EXPECT_EQUAL( channels & 0xFu, shadermath::ShadingMath::decodeLightingChannels( quantized ) );
        }
    }
    SW_EXPECT_TRUE( GBufferTexelDecoder::decodeShadingModel( 0.0f ) == ShadingModelID::None );
    SW_EXPECT_FALSE( GBufferTexelDecoder::decodeShadingModel( 1.0f ).has_value() );
    SW_EXPECT_TRUE( string_view( GBufferTexelDecoder::getShadingModelName( nullopt ) ) == "Shading model: (out of table)" );
}

/**
 * @brief [GBufferTexelDecoderTest] 화면 속도 칸은 u · v 그대로다(부호 있는 UV 차이)
 */
SW_TEST_CASE( GBufferTexelDecoderTest, VelocityKeepsTheStoredValue )
{
    vector<GBufferDecodedValue> listValue;
    GBufferTexelDecoder::decodeTexel( GBufferLayout::kArrAttachment[GBufferLayout::kVelocitySlot], float4{ 0.125f, -0.25f, 0.0f, 0.0f }, listValue );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listValue.size() ) );
    SW_EXPECT_NEAR( 0.125f, listValue[0]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( -0.25f, listValue[1]._value._x, 1.0e-6f );
}

SW_TEST_FILE_END()
