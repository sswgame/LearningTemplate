#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Renderer/Frame/AttachmentNames.h"
#include "Engine/Renderer/Frame/FrameRendererUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestViewRectConstants )

// 뷰 사각형 상수(RS-3) — 사각형이 풀을 다 덮으면 배율이 정확히 1(그림이 같다), 줄면 그 비율이고 지난 배율을 함께 싣는다. 셰이더 PassCB 가 같은 이름을 선언한다.

using namespace sw;

namespace
{
    constexpr float32 kTolerance = 1.0e-6f;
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

/** @brief [ViewRectConstantsTest] 셰이더 계약: PassCB 가 C++ 이 채우는 이름(`engineConstantNames`)으로 두 상수를 float4 로 선언하고, PassTexture 가 UV 를 바꾼다. */
SW_TEST_CASE( ViewRectConstantsTest, PassBufferDeclaresViewRectConstants )
{
    const AbsolutePath projectRoot = ProcessRoots::get()._project;
    SW_REQUIRE_FALSE( projectRoot.empty() );
    string bindingText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( projectRoot.join( "Content/engine/shaders/binding.hlsli" ), bindingText ).has_value() );
    string textureText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( projectRoot.join( "Content/engine/shaders/binding_texture.hlsli" ), textureText ).has_value() );

    const EngineConstantNames&              names = engineConstantNames();
    fixed_string<constant::buffer::kMax128> declaration;
    declaration.assignFormatTruncated( "float4 %#;", names.get( EngineConstant::ViewRectScale ).c_str() );
    SW_EXPECT_TRUE( bindingText.find( declaration.c_str() ) != string::npos );
    declaration.assignFormatTruncated( "float4 %#;", names.get( EngineConstant::ViewRectSize ).c_str() );
    SW_EXPECT_TRUE( bindingText.find( declaration.c_str() ) != string::npos );
    SW_EXPECT_TRUE( textureText.find( "static float2 PassTexture::toViewRectUV( float2 uv )" ) != string::npos );
    SW_EXPECT_TRUE( textureText.find( "static float4 PassTexture::sampleAlbedoPrevious( float2 uv )" ) != string::npos );
}

SW_TEST_FILE_END()
