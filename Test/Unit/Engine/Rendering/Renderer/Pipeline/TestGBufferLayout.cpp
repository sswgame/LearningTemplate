#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGBufferLayout )

// G버퍼 명세 한 벌 — 셰이더 판 번호 · PSO 포맷이 같은 표를 본다.

using namespace sw;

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
 * @brief [GBufferLayoutTest] G버퍼 패스의 PSO 포맷은 명세의 첨부 포맷이다
 */
SW_TEST_CASE( GBufferLayoutTest, PassFormatsComeFromTheLayout )
{
    const RenderPassTypeInfo& info = RenderPassTypeInfo::find( "GBuffer" );
    SW_REQUIRE_EQUAL( GBufferLayout::kAttachmentCount, info.getColorTargetCount() );
    for ( uint32 slot = 0; slot < GBufferLayout::kAttachmentCount; ++slot )
    {
        SW_EXPECT_TRUE( info.getColorFormats()[slot] == GBufferLayout::kArrAttachment[slot]._format );
    }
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
 * @brief [GBufferLayoutTest] 판 3 의 넷째 슬롯(SV_TARGET3)은 화면 속도다 — 역할 Velocity, R16G16 실수
 */
SW_TEST_CASE( GBufferLayoutTest, VelocityIsTheFourthSlot )
{
    SW_EXPECT_EQUAL( 0u, GBufferLayout::kVersion );
    const GBufferLayout::AttachmentDesc& velocity = GBufferLayout::kArrAttachment[GBufferLayout::kVelocitySlot];
    SW_EXPECT_EQUAL( 3u, GBufferLayout::kVelocitySlot );
    SW_EXPECT_EQUAL( 6u, GBufferLayout::kAttachmentCount ); // 사용자 칸 · 장면 색이 뒤를 잇는다
    SW_EXPECT_TRUE( velocity._role == EngineTextureRole::Velocity );
    SW_EXPECT_TRUE( velocity._format == RHIFormat::R16G16_FLOAT );
}

SW_TEST_FILE_END()
