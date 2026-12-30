#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "shared/surface/shading_math.hlsli"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGBufferLayout )

// G버퍼 명세 한 벌 — 셰이더 판 번호 · PSO 포맷 · 값 풀이가 같은 표를 본다.

using namespace sw;

namespace
{
    /** @struct GBufferLayoutTestAccess @brief `GBufferLayout` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GBufferLayoutTestAccess
    {
        static constexpr const utf8* kGetShadingModelName = "getShadingModelName";
        static constexpr const utf8* kDecodeShadingModel = "decodeShadingModel";

        static const utf8*              getShadingModelName( optional<ShadingModelID> id ) { return test::ReflectedMethod<const utf8*( optional<ShadingModelID> )>::callStatic<GBufferLayout>( kGetShadingModelName, std::move( id ) ); }
        static optional<ShadingModelID> decodeShadingModel( float32 encoded ) { return test::ReflectedMethod<optional<ShadingModelID>( float32 )>::callStatic<GBufferLayout>( kDecodeShadingModel, encoded ); }
    };
} // namespace

/**
 * @brief [GBufferLayoutTest] 셰이더의 판 번호(binding_output.hlsli `SW_GBUFFER_LAYOUT_VERSION`)가 C++ 명세의 판과 같다 — 한쪽만 바꾸면 진다
 */
SW_TEST_CASE( GBufferLayoutTest, ShaderVersionMatchesTheLayout )
{
    string text;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ "engine/shaders/binding/binding_output.hlsli" }, text ) );
    constexpr string_view kDefine = "#define SW_GBUFFER_LAYOUT_VERSION ";
    const size_t          at      = text.find( kDefine.data(), 0, kDefine.size() );
    SW_REQUIRE_TRUE( at != string::npos );
    const size_t lineEnd = text.find( '\n', at );
    string_view  number  = string_view( text ).substr( at + kDefine.size(), lineEnd - at - kDefine.size() );
    number               = StringUtil::trim( number );
    int32 version{ 0 };
    SW_REQUIRE_TRUE( StringUtil::parseInt( number, version ) );
    SW_EXPECT_EQUAL( static_cast<int32>( GBufferLayout::kVersion ), version );
}

/**
 * @brief [GBufferLayoutTest] G버퍼 패스의 PSO 포맷은 명세의 첨부 포맷이고, 이름으로 첨부를 찾는다
 */
SW_TEST_CASE( GBufferLayoutTest, PassFormatsComeFromTheLayout )
{
    const RenderPassTypeInfo& info = RenderPassTypeInfo::find( "GBuffer" );
    SW_REQUIRE_EQUAL( GBufferLayout::kAttachmentCount, info.getColorTargetCount() );
    for ( uint32 slot = 0; slot < GBufferLayout::kAttachmentCount; ++slot )
    {
        SW_EXPECT_TRUE( info.getColorFormats()[slot] == GBufferLayout::kArrAttachment[slot]._format );
        SW_EXPECT_TRUE( GBufferLayout::findAttachment( GBufferLayout::kArrAttachment[slot]._pName ) == &GBufferLayout::kArrAttachment[slot] );
    }
    SW_EXPECT_TRUE( GBufferLayout::findAttachment( "SceneColor" ) == nullptr );
}

/**
 * @brief [GBufferLayoutTest] 값 풀이는 셰이더 읽기와 같다 — 노멀 칸 (0, 0) 은 +Z, 머티리얼 칸은 금속도 · 거칠기 · 반사율 · 가림, 알베도 알파는 셰이딩 모델 번호
 */
SW_TEST_CASE( GBufferLayoutTest, DecodeFollowsTheShaderEncoding )
{
    vector<GBufferDecodedValue> listValue;
    GBufferLayout::decodeTexel( GBufferLayout::kArrAttachment[1], float4{ 0.0f, 0.0f, 0.0f, 0.0f }, listValue );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listValue.size() ) );
    SW_EXPECT_EQUAL( 3u, listValue[0]._componentCount );
    SW_EXPECT_NEAR( 1.0f, listValue[0]._value._z, 1.0e-5f );

    GBufferLayout::decodeTexel( GBufferLayout::kArrAttachment[2], float4{ 0.25f, 0.75f, 0.5f, 1.0f }, listValue );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listValue.size() ) ); // 금속도 · 거칠기 · 반사율 · 가림
    SW_EXPECT_NEAR( 0.25f, listValue[0]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.75f, listValue[1]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, listValue[2]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, listValue[3]._value._x, 1.0e-6f );

    GBufferLayout::decodeTexel( GBufferLayout::kArrAttachment[0], float4{ 0.5f, 0.5f, 0.5f, shadermath::ShadingMath::encodeShadingModel( static_cast<uint32>( ShadingModelID::Cloth ), 0b101u ) }, listValue );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listValue.size() ) );
    SW_EXPECT_NEAR( static_cast<float32>( ShadingModelID::Cloth ), listValue[3]._value._x, 1.0e-6f );
    SW_EXPECT_TRUE( string_view( listValue[3]._pName ) == "Shading model: Cloth" );
}

/**
 * @brief [GBufferLayoutTest] 셰이딩 모델 번호와 조명 채널 넷은 8 비트 UNORM 칸을 지나도 그대로 돌아온다 — 클리어 0 은 None(그리지 않음), 표 밖 값은 Count
 * @details 채널 비트가 번호를 바꾸면(번호 칸을 덮으면) 디퍼드가 다른 셰이딩 모델로 푼다. 채널 넷 밖의 비트는 칸이 없어 버린다.
 */
SW_TEST_CASE( GBufferLayoutTest, ShadingModelRoundTripsThroughUnorm8 )
{
    const uint32 arrChannelMask[] = { 0u, 1u, 0b1010u, 0xFu, 0xFFFFFFu };
    for ( const ShadingModelID shadingModelID : EnumRange<ShadingModelID>{} )
    {
        for ( const uint32 channels : arrChannelMask )
        {
            const float32 encoded   = shadermath::ShadingMath::encodeShadingModel( static_cast<uint32>( shadingModelID ), channels );
            const float32 quantized = static_cast<float32>( MathUtil::roundToInt<uint32>( encoded * 255.0f ) ) / 255.0f; // RGBA8 에 적고 읽은 값
            SW_EXPECT_TRUE( GBufferLayoutTestAccess::decodeShadingModel( quantized ) == shadingModelID );
            SW_EXPECT_EQUAL( channels & 0xFu, shadermath::ShadingMath::decodeLightingChannels( quantized ) );
        }
    }
    SW_EXPECT_TRUE( GBufferLayoutTestAccess::decodeShadingModel( 0.0f ) == ShadingModelID::None );
    SW_EXPECT_FALSE( GBufferLayoutTestAccess::decodeShadingModel( 1.0f ).has_value() );
    SW_EXPECT_TRUE( string_view( GBufferLayoutTestAccess::getShadingModelName( nullopt ) ) == "Shading model: (out of table)" );
}

/**
 * @brief [GBufferLayoutTest] 셰이더의 번호 표(shading_model_ids.hlsli)가 C++ enum 과 같은 줄을 가진다 — 셰이더에만 번호를 더하면 진다
 * @details enum 은 같은 파일의 define 으로 만들지만, 셰이더가 쓰는 define 이 enum 에 빠졌는지는 글을 세어야 안다.
 */
SW_TEST_CASE( GBufferLayoutTest, ShaderShadingModelTableMatchesTheEnum )
{
    string text;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ "engine/shaders/shared/surface/shading_model_ids.hlsli" }, text ) );
    uint32                defineCount = 0;
    constexpr string_view kPrefix     = "#define SW_SHADING_MODEL_ID_";
    for ( size_t at = text.find( kPrefix.data(), 0, kPrefix.size() ); at != string::npos; at = text.find( kPrefix.data(), at + 1, kPrefix.size() ) )
    {
        ++defineCount;
    }
    // 번호 줄 + COUNT + SCALE + BITS(번호 칸 비트 수, 남은 비트는 조명 채널).
    SW_EXPECT_EQUAL( static_cast<uint32>( ShadingModelID::Count ) + 3u, defineCount );
}

/**
 * @brief [GBufferLayoutTest] 판 3 의 넷째 슬롯(SV_TARGET3)은 화면 속도다 — 역할 Velocity, R16G16 실수, 클리어 0, 값은 u · v 그대로(부호 있는 UV 차이)
 */
SW_TEST_CASE( GBufferLayoutTest, VelocityIsTheFourthSlot )
{
    SW_EXPECT_EQUAL( 0u, GBufferLayout::kVersion );
    const GBufferLayout::AttachmentDesc& velocity = GBufferLayout::kArrAttachment[GBufferLayout::kVelocitySlot];
    SW_EXPECT_EQUAL( 3u, GBufferLayout::kVelocitySlot );
    SW_EXPECT_EQUAL( 6u, GBufferLayout::kAttachmentCount ); // 사용자 칸 · 장면 색이 뒤를 잇는다
    SW_EXPECT_TRUE( velocity._role == EngineTextureRole::Velocity );
    SW_EXPECT_TRUE( velocity._format == RHIFormat::R16G16_FLOAT );
    vector<GBufferDecodedValue> listValue;
    GBufferLayout::decodeTexel( velocity, float4{ 0.125f, -0.25f, 0.0f, 0.0f }, listValue );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listValue.size() ) );
    SW_EXPECT_NEAR( 0.125f, listValue[0]._value._x, 1.0e-6f );
    SW_EXPECT_NEAR( -0.25f, listValue[1]._value._x, 1.0e-6f );
}

SW_TEST_FILE_END()
