#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/EngineShaderText.h"

SW_TEST_FILE_BEGIN( TestViewRectConstants )

// 뷰 사각형 상수(RS-3) — 사각형이 풀을 다 덮으면 배율이 정확히 1(그림이 같다), 줄면 그 비율이고 지난 배율을 함께 싣는다. 셰이더 PassCB 가 같은 이름을 선언한다.

using namespace sw;

namespace
{
    constexpr float32 kTolerance = MathUtil::kEpsilon;
} // namespace

/** @brief [ViewRectConstantsTest] 사각형 = 풀이면 배율은 정확히 1 이다 — 셰이더의 UV 변환(uv × 1, 상한 1)이 값을 바꾸지 않아 기존 골든이 그대로다. */
SW_TEST_CASE( ViewRectConstantsTest, FullRectIsIdentity )
{
    const FrameRendererUtil::ViewRectConstants constants = FrameRendererUtil::makeViewRectConstants( 1280, 720, 1280, 720, float2::UnitScale );
    SW_EXPECT_TRUE( constants._scale._x == 1.0f && constants._scale._y == 1.0f );
    SW_EXPECT_TRUE( constants._scale._z == 1.0f && constants._scale._w == 1.0f );
    SW_EXPECT_NEAR( 1280.0f, constants._size._x, kTolerance );
    SW_EXPECT_NEAR( 720.0f, constants._size._y, kTolerance );
    SW_EXPECT_NEAR( 1.0f / 1280.0f, constants._size._z, kTolerance );
    SW_EXPECT_NEAR( 1.0f / 720.0f, constants._size._w, kTolerance );
}

/** @brief [ViewRectConstantsTest] 줄어든 사각형은 그 비율의 배율이고, 지난 프레임 배율(TAA 히스토리)을 zw 에 싣는다. 풀보다 큰 사각형은 풀로 자른다. */
SW_TEST_CASE( ViewRectConstantsTest, PartialRectScalesAndKeepsPreviousScale )
{
    const FrameRendererUtil::ViewRectConstants constants = FrameRendererUtil::makeViewRectConstants( 896, 504, 1280, 720, float2{ 0.8f, 0.8f } );
    SW_EXPECT_NEAR( 0.7f, constants._scale._x, kTolerance );
    SW_EXPECT_NEAR( 0.7f, constants._scale._y, kTolerance );
    SW_EXPECT_NEAR( 0.8f, constants._scale._z, kTolerance );
    SW_EXPECT_NEAR( 0.8f, constants._scale._w, kTolerance );
    SW_EXPECT_NEAR( 896.0f, constants._size._x, kTolerance );
    SW_EXPECT_NEAR( 504.0f, constants._size._y, kTolerance );

    const FrameRendererUtil::ViewRectConstants clipped = FrameRendererUtil::makeViewRectConstants( 2000, 900, 1280, 720, float2::UnitScale );
    SW_EXPECT_TRUE( clipped._scale._x == 1.0f && clipped._scale._y == 1.0f );
    SW_EXPECT_NEAR( 1280.0f, clipped._size._x, kTolerance );
    SW_EXPECT_NEAR( 720.0f, clipped._size._y, kTolerance );

    const FrameRendererUtil::ViewRectConstants empty = FrameRendererUtil::makeViewRectConstants( 0, 0, 0, 0, float2::UnitScale );
    SW_EXPECT_TRUE( empty._scale._x == 1.0f && empty._size._z == 0.0f );
}

/** @brief [ViewRectConstantsTest] 셰이더 계약: 엔진 상수 목록(engine_constants.hlsli)이 C++ 이 float4 로 채우는 두 상수를 float4 칸으로 적고, PassTexture 가 UV 를 바꾼다. */
SW_TEST_CASE( ViewRectConstantsTest, PassBufferDeclaresViewRectConstants )
{
    const string constantText = test::EngineShaderText::read( "shared/binding/engine_constants.hlsli" );
    const string textureText  = test::EngineShaderText::read( "binding/binding_texture.hlsli" );
    SW_REQUIRE_FALSE( constantText.empty() || textureText.empty() );

    // 목록 줄 `X( float4, <열거자> )` 가 셰이더 필드 `float4 g_<열거자>;` 를 편다(binding.hlsli `SW_ENGINE_CONSTANT_FIELD`). C++ 이름 `g_<열거자>` 에서 머리 `g_` 를 뗀 것이 목록의 이름이다.
    constexpr size_t                        kPrefixLength = 2;
    const EngineConstantNames&              names         = EngineConstantNames::getBuiltin();
    fixed_string<constant::buffer::kMax128> declaration;
    formatTruncated( declaration, "X( float4, %# )", names.get( EngineConstant::ViewRectScale ).c_str() + kPrefixLength );
    SW_EXPECT_TRUE( constantText.find( declaration.c_str() ) != string::npos );
    formatTruncated( declaration, "X( float4, %# )", names.get( EngineConstant::ViewRectSize ).c_str() + kPrefixLength );
    SW_EXPECT_TRUE( constantText.find( declaration.c_str() ) != string::npos );
    SW_EXPECT_TRUE( textureText.find( "static float2 PassTexture::toViewRectUV( float2 uv )" ) != string::npos );
    SW_EXPECT_TRUE( textureText.find( "static float4 PassTexture::sampleAlbedoPrevious( float2 uv )" ) != string::npos );
}

SW_TEST_FILE_END()
