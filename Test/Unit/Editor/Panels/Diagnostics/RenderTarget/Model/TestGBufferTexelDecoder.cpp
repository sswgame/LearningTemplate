#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Client/Render/RenderTargetReadback.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/GBufferTexelDecoder.h"

#include "shared/surface/shading_model_ids.h"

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

    GBufferTexelDecoder::decodeTexel( GBufferLayout::kArrAttachment[0], float4{ 0.5f, 0.5f, 0.5f, shadermath::ShadingModelPacking::encodeShadingModel( static_cast<uint32>( ShadingModelID::Cloth ), 0b101u ) }, listValue );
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
            const float32 encoded   = shadermath::ShadingModelPacking::encodeShadingModel( static_cast<uint32>( shadingModelID ), channels );
            const float32 quantized = static_cast<float32>( MathUtil::roundToInt<uint32>( encoded * 255.0f ) ) / 255.0f; // RGBA8 에 적고 읽은 값
            SW_EXPECT_TRUE( GBufferTexelDecoder::decodeShadingModel( quantized ) == shadingModelID );
            SW_EXPECT_EQUAL( channels & 0xFu, shadermath::ShadingModelPacking::decodeLightingChannels( quantized ) );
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

/**
 * @brief [GBufferTexelDecoderTest] 나눠 볼 그림은 명세의 쓰는 채널을 하나도 빠뜨리거나 겹치지 않는다
 */
SW_TEST_CASE( GBufferTexelDecoderTest, TilesCoverEveryUsedChannelOnce )
{
    vector<GBufferTile> listTile;
    for ( const GBufferLayout::AttachmentDesc& desc : GBufferLayout::kArrAttachment )
    {
        GBufferTexelDecoder::collectTiles( desc, listTile );
        uint32 coveredMask = 0;
        for ( const GBufferTile& tile : listTile )
        {
            for ( uint32 channel = tile._channel; channel < tile._channel + tile._channelCount; ++channel )
            {
                SW_EXPECT_EQUAL( 0u, coveredMask & ( 1u << channel ) );
                coveredMask |= 1u << channel;
            }
        }
        SW_EXPECT_EQUAL( ( 1u << desc._channelCount ) - 1u, coveredMask );
    }
}

/**
 * @brief [GBufferTexelDecoderTest] 그림은 고른 채널만 담고 폭을 넘지 않게 솎는다. 바이트가 모자라면 만들지 않는다
 */
SW_TEST_CASE( GBufferTexelDecoderTest, TileImageShowsTheChannelAtTheRequestedWidth )
{
    RenderTargetReadback readback;
    SW_REQUIRE_TRUE( RHITextureMipSpan::tryComputeLayout( RHIFormat::R8G8B8A8_UNORM, 4, 2, 0, readback._layout ) );
    for ( uint8 texel = 0; texel < 8; ++texel )
    {
        const uint8 arrChannel[4] = { static_cast<uint8>( texel * 10 ), 200, 100, 255 };
        readback._bytes.insert( readback._bytes.end(), arrChannel, arrChannel + 4 );
    }

    vector<GBufferTile> listTile;
    GBufferTexelDecoder::collectTiles( GBufferLayout::kArrAttachment[2], listTile ); // 금속도 · 거칠기 · 반사율 · 가림
    SW_REQUIRE_EQUAL( size_t{ 4 }, listTile.size() );
    RenderTargetViewParams::PreviewImage image;
    SW_REQUIRE_TRUE( GBufferTexelDecoder::tryMakeTileImage( readback, RHIFormat::R8G8B8A8_UNORM, listTile[0], 2, image ) );
    SW_EXPECT_EQUAL( 2u, image._width );
    SW_EXPECT_EQUAL( 1u, image._height );
    SW_REQUIRE_EQUAL( size_t{ 8 }, image._bytes.size() );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( image._bytes[0] ) );
    SW_EXPECT_EQUAL( 20u, static_cast<uint32>( image._bytes[4] ) ); // 셋째 텍셀의 금속도
    SW_EXPECT_EQUAL( 20u, static_cast<uint32>( image._bytes[5] ) ); // 값 하나는 회색이다

    readback._bytes.pop_back();
    SW_EXPECT_FALSE( GBufferTexelDecoder::tryMakeTileImage( readback, RHIFormat::R8G8B8A8_UNORM, listTile[0], 4, image ) );
}

SW_TEST_FILE_END()
