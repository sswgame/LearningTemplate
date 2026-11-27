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

namespace
{
    /** @brief R32G32B32A32 픽셀 @p count 개를 한 줄로 담은 스냅숏입니다. */
    void makeRow( const float32* pPixel, uint32 count, vector<uint8>& outByte, RHITextureMipSpan& outLayout )
    {
        const size_t bytes = sizeof( float32 ) * 4 * count;
        outByte.resize( bytes );
        Memory::copy( outByte.data(), pPixel, bytes );
        outLayout           = RHITextureMipSpan{};
        outLayout._width    = count;
        outLayout._height   = 1;
        outLayout._rowBytes = static_cast<uint32>( bytes );
    }
} // namespace

/**
 * @brief [RenderTargetViewSettingsTest] 고정 범위는 노출 뒤의 값을 그 범위의 0 ~ 1 로 옮긴다 — 2 ~ 6 범위에서 4 는 회색 반, 범위 밖은 잘린다. 결함이면 HDR 값의 차이가 흰색 하나로 뭉개진다
 */
SW_TEST_CASE( RenderTargetViewSettingsTest, FixedRangeMapsTheRangeToBlackAndWhite )
{
    const float32     arrPixel[8]{ 4.0f, 1.0f, 8.0f, 1.0f, 2.0f, 2.0f, 2.0f, 1.0f };
    vector<uint8>     byte;
    RHITextureMipSpan layout{};
    makeRow( arrPixel, 2, byte, layout );

    RenderTargetViewOptions viewOptions;
    viewOptions._bFixedRange = SW_TRUE;
    viewOptions.setValueRange( 2.0f, 6.0f );
    SW_EXPECT_TRUE( viewOptions.needsSnapshotImage( false ) );
    RenderTargetPreviewImage image;
    SW_REQUIRE_TRUE( RenderTargetViewOptions::makePreviewImage( byte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewOptions, image ) );
    SW_EXPECT_EQUAL( uint8{ 128 }, image._byte[0] ); // 4 → 0.5
    SW_EXPECT_EQUAL( uint8{ 0 }, image._byte[1] );   // 1 은 아래 끝 밖
    SW_EXPECT_EQUAL( uint8{ 255 }, image._byte[2] ); // 8 은 위 끝 밖
    SW_EXPECT_EQUAL( uint8{ 0 }, image._byte[4] );   // 2 는 아래 끝

    viewOptions.setValueRange( 3.0f, 3.0f ); // 0 폭은 나눌 수 없다 — 위 끝을 민다
    SW_EXPECT_TRUE( viewOptions._rangeHigh > viewOptions._rangeLow );
}

/**
 * @brief [RenderTargetViewSettingsTest] 분포는 보이는 값을 센다 — 채널 하나는 그 채널(노출 뒤), 자동 범위는 최솟값 ~ 최댓값이라 끝 값도 끝 칸에 들고, 고정 범위 밖은 끝 칸에 몰아 세며, NaN 은 세지 않는다.
 *        결함이면 히스토그램이 미리보기와 다른 값을 세거나 범위 밖 값을 잃는다
 */
SW_TEST_CASE( RenderTargetViewSettingsTest, HistogramCountsTheShownValues )
{
    const float32     nan = std::numeric_limits<float32>::quiet_NaN();
    const float32     arrPixel[16]{ 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 3.0f, 0.0f, 0.0f, 1.0f, nan, 0.0f, 0.0f, 1.0f };
    vector<uint8>     byte;
    RHITextureMipSpan layout{};
    makeRow( arrPixel, 4, byte, layout );

    RenderTargetViewOptions viewOptions;
    viewOptions._channel = RenderTargetChannel::Red;
    RenderTargetHistogram histogram;
    SW_REQUIRE_TRUE( histogram.build( byte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewOptions ) );
    SW_EXPECT_EQUAL( 0.0f, histogram._low );
    SW_EXPECT_EQUAL( 3.0f, histogram._high );
    SW_EXPECT_EQUAL( 3u, histogram._countedCount );
    SW_EXPECT_EQUAL( 1u, histogram._skippedCount );
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[0] );
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[RenderTargetHistogram::kBucketCount - 1] ); // 최댓값은 끝 칸
    SW_EXPECT_EQUAL( 0u, histogram._outsideCount );

    viewOptions._bFixedRange = SW_TRUE;
    viewOptions.setValueRange( 0.5f, 2.0f );
    SW_REQUIRE_TRUE( histogram.build( byte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewOptions ) );
    SW_EXPECT_EQUAL( 2u, histogram._outsideCount ); // 0 과 3
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[0] );
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[RenderTargetHistogram::kBucketCount - 1] );
    SW_EXPECT_EQUAL( 3u, histogram._countedCount );

    vector<uint8> shortByte( 4 );
    SW_EXPECT_FALSE( histogram.build( shortByte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewOptions ) );
    SW_EXPECT_EQUAL( 0u, histogram._countedCount );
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
