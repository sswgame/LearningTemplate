#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/RenderTargetViewModel.h"
#include "Editor/Panels/Diagnostics/RenderTarget/Model/RenderTargetViewParams.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderTargetViewParams )

using namespace sw;
using namespace sw::editor;

SW_TEST_CASE( RenderTargetViewSettingsTest, DepthPlanesStayPositiveAndOrdered )
{
    RenderTargetViewParams viewParams;
    viewParams.setDepthPlanes( 0.0f, -5.0f );
    SW_EXPECT_TRUE( viewParams._nearPlane > 0.0f );
    SW_EXPECT_TRUE( viewParams._farPlane > viewParams._nearPlane );
    viewParams.setDepthPlanes( 1.0f, 100.0f );
    SW_EXPECT_EQUAL( 1.0f, viewParams._nearPlane );
    SW_EXPECT_EQUAL( 100.0f, viewParams._farPlane );
}

SW_TEST_CASE( RenderTargetViewSettingsTest, ExposureScalesColorButNotAlpha )
{
    // R32G32B32A32 한 픽셀: 4.0 (HDR), 0.25, 0, 알파 0.5.
    const float32 arrPixel[4]{ 4.0f, 0.25f, 0.0f, 0.5f };
    vector<uint8> bytes( sizeof( arrPixel ) );
    Memory::copy( bytes.data(), arrPixel, sizeof( arrPixel ) );
    RHITextureMipSpan layout{};
    layout._width    = 1;
    layout._height   = 1;
    layout._rowBytes = sizeof( arrPixel );

    RenderTargetViewParams   viewParams;
    RenderTargetViewParams::PreviewImage image;
    SW_REQUIRE_TRUE( RenderTargetViewParams::tryMakePreviewImage( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, image ) );
    SW_EXPECT_EQUAL( uint8{ 255 }, image._bytes[0] ); // 노출 0 이면 4.0 은 1 로 잘린다
    viewParams.setExposure( -2.0f );                 // 1/4 배 — 4.0 이 1 이 되고 0.25 는 0.0625
    SW_REQUIRE_TRUE( RenderTargetViewParams::tryMakePreviewImage( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, image ) );
    SW_EXPECT_EQUAL( uint8{ 255 }, image._bytes[0] );
    SW_EXPECT_EQUAL( uint8{ 16 }, image._bytes[1] );
    viewParams._channel = RenderTargetChannel::Alpha; // 알파는 노출을 받지 않는다
    SW_REQUIRE_TRUE( RenderTargetViewParams::tryMakePreviewImage( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, image ) );
    SW_EXPECT_EQUAL( uint8{ 128 }, image._bytes[0] );
    SW_EXPECT_TRUE( viewParams.needsSnapshotImage( false ) );
}

namespace
{
    /** @brief R32G32B32A32 픽셀 @p count 개를 한 줄로 담은 스냅숏입니다. */
    void makeRow( const float32* pPixel, uint32 count, vector<uint8>& outBytes, RHITextureMipSpan& outLayout )
    {
        const size_t sizeBytes = sizeof( float32 ) * 4 * count;
        outBytes.resize( sizeBytes );
        Memory::copy( outBytes.data(), pPixel, sizeBytes );
        outLayout           = RHITextureMipSpan{};
        outLayout._width    = count;
        outLayout._height   = 1;
        outLayout._rowBytes = static_cast<uint32>( sizeBytes );
    }
} // namespace

/**
 * @brief [RenderTargetViewSettingsTest] 고정 범위는 노출 뒤의 값을 그 범위의 0 ~ 1 로 옮긴다 — 2 ~ 6 범위에서 4 는 회색 반, 범위 밖은 잘린다. 결함이면 HDR 값의 차이가 흰색 하나로 뭉개진다
 */
SW_TEST_CASE( RenderTargetViewSettingsTest, FixedRangeMapsTheRangeToBlackAndWhite )
{
    const float32     arrPixel[8]{ 4.0f, 1.0f, 8.0f, 1.0f, 2.0f, 2.0f, 2.0f, 1.0f };
    vector<uint8>     bytes;
    RHITextureMipSpan layout{};
    makeRow( arrPixel, 2, bytes, layout );

    RenderTargetViewParams viewParams;
    viewParams._bFixedRange = SW_TRUE;
    viewParams.setValueRange( 2.0f, 6.0f );
    SW_EXPECT_TRUE( viewParams.needsSnapshotImage( false ) );
    RenderTargetViewParams::PreviewImage image;
    SW_REQUIRE_TRUE( RenderTargetViewParams::tryMakePreviewImage( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, image ) );
    SW_EXPECT_EQUAL( uint8{ 128 }, image._bytes[0] ); // 4 → 0.5
    SW_EXPECT_EQUAL( uint8{ 0 }, image._bytes[1] );   // 1 은 아래 끝 밖
    SW_EXPECT_EQUAL( uint8{ 255 }, image._bytes[2] ); // 8 은 위 끝 밖
    SW_EXPECT_EQUAL( uint8{ 0 }, image._bytes[4] );   // 2 는 아래 끝

    viewParams.setValueRange( 3.0f, 3.0f ); // 0 폭은 나눌 수 없다 — 위 끝을 민다
    SW_EXPECT_TRUE( viewParams._rangeHigh > viewParams._rangeLow );
}

/**
 * @brief [RenderTargetViewSettingsTest] 분포는 보이는 값을 센다 — 채널 하나는 그 채널(노출 뒤), 자동 범위는 최솟값 ~ 최댓값이라 끝 값도 끝 칸에 들고, 고정 범위 밖은 끝 칸에 몰아 세며, NaN 은 세지 않는다.
 *        결함이면 히스토그램이 미리보기와 다른 값을 세거나 범위 밖 값을 잃는다
 */
SW_TEST_CASE( RenderTargetViewSettingsTest, HistogramCountsTheShownValues )
{
    const float32     nan = std::numeric_limits<float32>::quiet_NaN();
    const float32     arrPixel[16]{ 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 3.0f, 0.0f, 0.0f, 1.0f, nan, 0.0f, 0.0f, 1.0f };
    vector<uint8>     bytes;
    RHITextureMipSpan layout{};
    makeRow( arrPixel, 4, bytes, layout );

    RenderTargetViewParams viewParams;
    viewParams._channel = RenderTargetChannel::Red;
    RenderTargetHistogram histogram;
    SW_REQUIRE_TRUE( histogram.rebuild( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, nullptr ) );
    SW_EXPECT_EQUAL( 0.0f, histogram._low );
    SW_EXPECT_EQUAL( 3.0f, histogram._high );
    SW_EXPECT_EQUAL( 3u, histogram._countedCount );
    SW_EXPECT_EQUAL( 1u, histogram._skippedCount );
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[0] );
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[RenderTargetHistogram::kBucketCount - 1] ); // 최댓값은 끝 칸
    SW_EXPECT_EQUAL( 0u, histogram._outsideCount );

    viewParams._bFixedRange = SW_TRUE;
    viewParams.setValueRange( 0.5f, 2.0f );
    SW_REQUIRE_TRUE( histogram.rebuild( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, nullptr ) );
    SW_EXPECT_EQUAL( 2u, histogram._outsideCount ); // 0 과 3
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[0] );
    SW_EXPECT_EQUAL( 1u, histogram._arrBucket[RenderTargetHistogram::kBucketCount - 1] );
    SW_EXPECT_EQUAL( 3u, histogram._countedCount );

    vector<uint8> shortByte( 4 );
    SW_EXPECT_FALSE( histogram.rebuild( shortByte, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, nullptr ) );
    SW_EXPECT_EQUAL( 0u, histogram._countedCount );
}

/**
 * @brief [RenderTargetViewSettingsTest] 한 번 고른 픽셀 읽개는 `readPixel` 과 같은 값을 읽고, 좌표 · 바이트 · 형식이 벗어나면 읽지 않는다
 */
SW_TEST_CASE( RenderTargetViewSettingsTest, TexelReaderReadsLikeReadPixel )
{
    const float32     arrPixel[8]{ 0.25f, 0.5f, 0.75f, 1.0f, 2.0f, 3.0f, 4.0f, 1.0f };
    vector<uint8>     bytes;
    RHITextureMipSpan layout{};
    makeRow( arrPixel, 2, bytes, layout );

    const RenderTargetReadback::TexelReader reader = RenderTargetReadback::makeTexelReader( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false );
    float4                                  read{};
    float4                                  expected{};
    SW_REQUIRE_TRUE( reader.read( 1, 0, read ) );
    SW_REQUIRE_TRUE( RenderTargetReadback::readPixel( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, 1, 0, expected ) );
    SW_EXPECT_EQUAL( expected._x, read._x );
    SW_EXPECT_EQUAL( expected._z, read._z );
    SW_EXPECT_FALSE( reader.read( 2, 0, read ) );
    SW_EXPECT_FALSE( reader.read( 0, 1, read ) );

    const vector<uint8> shortByte( 16 ); // 첫 픽셀만 든다
    SW_EXPECT_FALSE( RenderTargetReadback::makeTexelReader( shortByte, layout, RHIFormat::R32G32B32A32_FLOAT, false ).read( 1, 0, read ) );
    SW_EXPECT_FALSE( RenderTargetReadback::makeTexelReader( bytes, layout, RHIFormat::BC7_UNORM, false ).read( 0, 0, read ) );
}

/**
 * @brief [RenderTargetViewSettingsTest] 큰 값에서도 범위 폭이 0 이 되지 않는다 — 같은 값만 든 HDR 타깃(모두 1000)의 분포는 한 칸에 모이고 버려지는 값이 없다.
 *        결함이면 절대 폭(1e-6)이 반올림에 묻혀 폭이 0 이 되고, 칸 배율이 무한이라 NaN 을 정수로 바꾼다
 */
SW_TEST_CASE( RenderTargetViewSettingsTest, LargeValuesKeepAPositiveRange )
{
    RenderTargetViewParams viewParams;
    viewParams.setValueRange( 1000.0f, 1000.0f );
    SW_EXPECT_TRUE( viewParams._rangeHigh > viewParams._rangeLow );
    viewParams.setValueRange( -4096.0f, -4096.0f );
    SW_EXPECT_TRUE( viewParams._rangeHigh > viewParams._rangeLow );

    const float32     arrPixel[8]{ 1000.0f, 0.0f, 0.0f, 1.0f, 1000.0f, 0.0f, 0.0f, 1.0f };
    vector<uint8>     bytes;
    RHITextureMipSpan layout{};
    makeRow( arrPixel, 2, bytes, layout );
    viewParams          = RenderTargetViewParams{};
    viewParams._channel = RenderTargetChannel::Red;
    RenderTargetHistogram histogram;
    SW_REQUIRE_TRUE( histogram.rebuild( bytes, layout, RHIFormat::R32G32B32A32_FLOAT, false, viewParams, nullptr ) );
    SW_EXPECT_TRUE( histogram._high > histogram._low );
    SW_EXPECT_EQUAL( 2u, histogram._countedCount );
    SW_EXPECT_EQUAL( 0u, histogram._skippedCount );
    SW_EXPECT_EQUAL( 2u, histogram._arrBucket[0] );
}

SW_TEST_CASE( RenderTargetViewSettingsTest, ExposureClampsAndDepthAlwaysUsesSnapshot )
{
    RenderTargetViewParams viewParams;
    SW_EXPECT_FALSE( viewParams.needsSnapshotImage( false ) ); // RGBA · 노출 0 은 GPU 텍스처 그대로
    SW_EXPECT_TRUE( viewParams.needsSnapshotImage( true ) );   // 깊이는 늘 스냅숏
    viewParams.setExposure( 100.0f );
    SW_EXPECT_EQUAL( RenderTargetViewParams::kMaxExposure, viewParams._exposure );
}

SW_TEST_CASE( RenderTargetViewSettingsTest, HistogramIsShownOnlyForWhatItCounted )
{
    RenderTargetHistogramResult result;
    result._texture = RHITextureHandle{ 7 };
    result._mip     = 1;

    RenderTargetViewParams viewParams;
    SW_EXPECT_FALSE( result.isHistogramCurrent( result._texture, 1, viewParams ) ); // 아직 센 것이 없다
    result._bBuilt = true;
    SW_EXPECT_TRUE( result.isHistogramCurrent( result._texture, 1, viewParams ) );
    SW_EXPECT_FALSE( result.isHistogramCurrent( RHITextureHandle{ 8 }, 1, viewParams ) );
    SW_EXPECT_FALSE( result.isHistogramCurrent( result._texture, 0, viewParams ) );

    // 세는 값을 바꾸는 설정 — 옛 분포를 보이면 고정 범위가 옛 채널의 범위로 채워진다.
    viewParams._channel = RenderTargetChannel::Green;
    SW_EXPECT_FALSE( result.isHistogramCurrent( result._texture, 1, viewParams ) );
    viewParams                  = RenderTargetViewParams{};
    viewParams._bLinearizeDepth = SW_FALSE;
    SW_EXPECT_FALSE( result.isHistogramCurrent( result._texture, 1, viewParams ) );
    viewParams              = RenderTargetViewParams{};
    viewParams._bFixedRange = SW_TRUE;
    SW_EXPECT_FALSE( result.isHistogramCurrent( result._texture, 1, viewParams ) );

    // 끌어서 고치는 설정 — 다시 셀 때까지 지난 분포를 둔다.
    viewParams = RenderTargetViewParams{};
    viewParams.setExposure( 2.0f );
    viewParams.setValueRange( -1.0f, 5.0f );
    viewParams.setDepthPlanes( 1.0f, 50.0f );
    SW_EXPECT_TRUE( result.isHistogramCurrent( result._texture, 1, viewParams ) );
}

SW_TEST_FILE_END()
