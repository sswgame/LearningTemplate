#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Editor/Panels/RenderTarget/Model/RenderTargetViewOptions.h"

using namespace sw;
using namespace sw::editor;

SW_TEST_CASE( RenderTargetViewSettingsTest, DepthPlanesStayPositiveAndOrdered )
{
    RenderTargetViewOptions viewOptions;
    viewOptions.setDepthPlanes( 0.0f, -5.0f );
    SW_EXPECT_TRUE( viewOptions._nearPlane > 0.0f );
    SW_EXPECT_TRUE( viewOptions._farPlane > viewOptions._nearPlane );
    viewOptions.setDepthPlanes( 1.0f, 100.0f );
    SW_EXPECT_EQUAL( 1.0f, viewOptions._nearPlane );
    SW_EXPECT_EQUAL( 100.0f, viewOptions._farPlane );
}

SW_TEST_CASE( RenderTargetViewSettingsTest, ExposureScalesColorButNotAlpha )
{
    // R32G32B32A32 한 픽셀: 4.0 (HDR), 0.25, 0, 알파 0.5.
    const float32 arrPixel[4]{ 4.0f, 0.25f, 0.0f, 0.5f };
    vector<uint8> byte( sizeof( arrPixel ) );
    Memory::copy( byte.data(), arrPixel, sizeof( arrPixel ) );
    RHITextureMipSpan layout{};
    layout._width    = 1;
    layout._height   = 1;
    layout._rowBytes = sizeof( arrPixel );

    RenderTargetViewOptions  viewOptions;
    RenderTargetPreviewImage image;
    SW_REQUIRE_TRUE( RenderTargetViewOptions::makePreviewImage( byte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewOptions, image ) );
    SW_EXPECT_EQUAL( uint8{ 255 }, image._byte[0] ); // 노출 0 이면 4.0 은 1 로 잘린다
    viewOptions.setExposure( -2.0f );                // 1/4 배 — 4.0 이 1 이 되고 0.25 는 0.0625
    SW_REQUIRE_TRUE( RenderTargetViewOptions::makePreviewImage( byte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewOptions, image ) );
    SW_EXPECT_EQUAL( uint8{ 255 }, image._byte[0] );
    SW_EXPECT_EQUAL( uint8{ 16 }, image._byte[1] );
    viewOptions._channel = RenderTargetChannel::Alpha; // 알파는 노출을 받지 않는다
    SW_REQUIRE_TRUE( RenderTargetViewOptions::makePreviewImage( byte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewOptions, image ) );
    SW_EXPECT_EQUAL( uint8{ 128 }, image._byte[0] );
    SW_EXPECT_TRUE( viewOptions.needsSnapshotImage( false ) );
}

SW_TEST_CASE( RenderTargetViewSettingsTest, ExposureClampsAndMipExtentStaysPositive )
{
    RenderTargetViewOptions viewOptions;
    SW_EXPECT_FALSE( viewOptions.needsSnapshotImage( false ) ); // RGBA · 노출 0 은 GPU 텍스처 그대로
    SW_EXPECT_TRUE( viewOptions.needsSnapshotImage( true ) );   // 깊이는 늘 스냅숏
    viewOptions.setExposure( 100.0f );
    SW_EXPECT_EQUAL( RenderTargetViewOptions::kMaxExposure, viewOptions._exposure );
    SW_EXPECT_EQUAL( 480u, RenderTargetViewOptions::getMipExtent( 1920u, 2u ) );
    SW_EXPECT_EQUAL( 1u, RenderTargetViewOptions::getMipExtent( 3u, 5u ) );
    SW_EXPECT_EQUAL( 1u, RenderTargetViewOptions::getMipExtent( 3u, 40u ) );
}
