#include "pch.h"

#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/TemporalMath.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutoExposureHistogram )

// 자동 노출 히스토그램(auto_exposure.hlsl) — log2 휘도 칸 고르기와 백분위 컷 평균. 칸마다의 식은 셰이더와 같은 파일(temporal_math.hlsli)을 C++ 로 컴파일해 부른다.

using namespace sw;

namespace
{
    /** @brief 히스토그램 측정의 CPU 기준 구현입니다. 제품 코드는 부르지 않는다. 고리는 auto_exposure.hlsl `SW_AUTO_EXPOSURE_PERCENTILE_MEAN_LOG` 와 같은 모양이라 셰이더를 고치면 함께 고친다. */
    struct AutoExposureReference
    {
        /** @brief 휘도가 드는 칸입니다(`TemporalMath::computeHistogramBin`). 칸이 없으면 0 이다. */
        static uint32 computeHistogramBin( float32 luminance, float32 logMin, float32 logMax, uint32 binCount )
        {
            if ( binCount == 0 )
                return 0;
            return static_cast<uint32>( shadermath::TemporalMath::computeHistogramBin( luminance, logMin, logMax, static_cast<float32>( binCount ) ) );
        }

        /** @brief 아래 · 위 몫을 버린 칸 가운데 값 평균입니다. 남는 몫이 없으면 아래 경계가 든 칸의 가운데, 표본이 없으면 범위 가운데다. */
        static float32 computeHistogramPercentileMeanLog( vector_reference<const uint32> listBinCount, float32 logMin, float32 logMax, float32 lowPercent, float32 highPercent )
        {
            using shadermath::TemporalMath;
            const float32 binCount = static_cast<float32>( listBinCount.size() );
            float32       total    = 0.0f;
            for ( const uint32 count : listBinCount )
            {
                total += static_cast<float32>( count );
            }
            if ( total <= 0.0f )
                return 0.5f * ( logMin + logMax );
            const float32 lowCount     = TemporalMath::computeHistogramLowCount( total, lowPercent );
            const float32 highCount    = TemporalMath::computeHistogramHighCount( total, lowPercent, highPercent );
            float32       sumLog       = 0.0f;
            float32       sumWeight    = 0.0f;
            float32       cumulative   = 0.0f;
            float32       lowBinCenter = 0.5f * ( logMin + logMax );
            bool          bLowBinFound = false;
            for ( size_t bin = 0; bin < listBinCount.size(); ++bin )
            {
                const float32 count  = static_cast<float32>( listBinCount[bin] );
                const float32 start  = cumulative;
                const float32 end    = cumulative + count;
                const float32 center = TemporalMath::computeHistogramBinCenterLog( static_cast<float32>( bin ), logMin, logMax, binCount );
                const float32 kept   = TemporalMath::computeHistogramKeptCount( start, end, lowCount, highCount );
                sumLog += kept * center;
                sumWeight += kept;
                const bool bReachesLow = count > 0.0f && end >= lowCount;
                if ( bLowBinFound == false && bReachesLow )
                {
                    lowBinCenter = center;
                    bLowBinFound = true;
                }
                cumulative = end;
            }
            return sumWeight > 0.0f ? sumLog / sumWeight : lowBinCenter;
        }
    };
} // namespace

/** @brief [AutoExposureHistogramTest] 칸은 log2 휘도 범위를 고르게 나누고, 범위 밖 · 검은 텍셀은 끝 칸에 든다 */
SW_TEST_CASE( AutoExposureHistogramTest, BinCoversTheLogRangeAndClampsOutside )
{
    constexpr uint32 kBinCount = 16;
    SW_EXPECT_EQUAL( 0u, AutoExposureReference::computeHistogramBin( 0.0f, -8.0f, 8.0f, kBinCount ) );               // 검은 텍셀
    SW_EXPECT_EQUAL( 0u, AutoExposureReference::computeHistogramBin( 1.0e-4f, -8.0f, 8.0f, kBinCount ) );            // 아래 끝 밖(log2 ≈ -13.3)
    SW_EXPECT_EQUAL( 8u, AutoExposureReference::computeHistogramBin( 1.0f, -8.0f, 8.0f, kBinCount ) );               // log2 0 → 가운데 칸의 시작
    SW_EXPECT_EQUAL( 9u, AutoExposureReference::computeHistogramBin( 2.5f, -8.0f, 8.0f, kBinCount ) );               // log2 ≈ 1.32
    SW_EXPECT_EQUAL( kBinCount - 1u, AutoExposureReference::computeHistogramBin( 1.0e6f, -8.0f, 8.0f, kBinCount ) ); // 위 끝 밖
    SW_EXPECT_EQUAL( 0u, AutoExposureReference::computeHistogramBin( 1.0f, -8.0f, 8.0f, 0 ) );                       // 칸 없음
}

/** @brief [AutoExposureHistogramTest] 컷이 없으면(0 · 100 %) 칸 가운데 값의 표본 가중 평균이다 */
SW_TEST_CASE( AutoExposureHistogramTest, NoCutIsTheWeightedMeanOfBinCenters )
{
    // 범위 [0, 4) 를 네 칸 — 가운데는 0.5, 1.5, 2.5, 3.5.
    const vector<uint32> listBin{ 1, 0, 0, 3 };
    SW_EXPECT_NEAR( ( 0.5f + 3.0f * 3.5f ) / 4.0f, AutoExposureReference::computeHistogramPercentileMeanLog( listBin, 0.0f, 4.0f, 0.0f, 100.0f ), 1.0e-5f );
}

/** @brief [AutoExposureHistogramTest] 아래 · 위 몫을 버리면 끝의 소수(하늘 · 검은 띠)가 평균을 끌지 못한다 — 경계에 걸친 칸은 걸친 몫만 센다 */
SW_TEST_CASE( AutoExposureHistogramTest, PercentileCutDropsTheTails )
{
    // 10 표본: 어두운 끝 1, 가운데 8, 밝은 끝 1. 10 % · 90 % 컷이면 가운데 칸만 남는다.
    const vector<uint32> listBin{ 1, 8, 0, 1 };
    SW_EXPECT_NEAR( 1.5f, AutoExposureReference::computeHistogramPercentileMeanLog( listBin, 0.0f, 4.0f, 10.0f, 90.0f ), 1.0e-5f );
    // 25 % · 100 % — 아래 2.5 표본을 버린다: 첫 칸 1 전부, 둘째 칸 1.5. 남는 것은 둘째 칸 6.5 · 넷째 칸 1.
    const float32 expected = ( 6.5f * 1.5f + 1.0f * 3.5f ) / 7.5f;
    SW_EXPECT_NEAR( expected, AutoExposureReference::computeHistogramPercentileMeanLog( listBin, 0.0f, 4.0f, 25.0f, 100.0f ), 1.0e-5f );
}

/** @brief [AutoExposureHistogramTest] 두 백분위가 같거나 뒤집히면 아래 경계가 든 칸의 가운데, 표본이 없으면 범위 가운데다 */
SW_TEST_CASE( AutoExposureHistogramTest, DegenerateInputsHaveDefinedResults )
{
    const vector<uint32> listBin{ 2, 0, 2, 0 };
    SW_EXPECT_NEAR( 2.5f, AutoExposureReference::computeHistogramPercentileMeanLog( listBin, 0.0f, 4.0f, 60.0f, 60.0f ), 1.0e-5f );
    SW_EXPECT_NEAR( 2.5f, AutoExposureReference::computeHistogramPercentileMeanLog( listBin, 0.0f, 4.0f, 60.0f, 10.0f ), 1.0e-5f );
    const vector<uint32> listEmpty( 4, 0u );
    SW_EXPECT_NEAR( 2.0f, AutoExposureReference::computeHistogramPercentileMeanLog( listEmpty, 0.0f, 4.0f, 10.0f, 90.0f ), 1.0e-5f );
}

/** @brief [AutoExposureHistogramTest] 칸 고르기와 평균이 맞물린다 — 한 휘도만 있는 화면의 평균은 그 휘도가 든 칸의 가운데다 */
SW_TEST_CASE( AutoExposureHistogramTest, SingleLuminanceRoundTripsToItsBinCenter )
{
    constexpr uint32 kBinCount = FrameAutoExposure::kHistogramBinCount;
    vector<uint32>   listBin( kBinCount, 0u );
    const uint32     bin   = AutoExposureReference::computeHistogramBin( 0.18f, -10.0f, 6.0f, kBinCount );
    listBin[bin]           = 100;
    const float32 binWidth = 16.0f / static_cast<float32>( kBinCount );
    SW_EXPECT_NEAR( -10.0f + ( static_cast<float32>( bin ) + 0.5f ) * binWidth, AutoExposureReference::computeHistogramPercentileMeanLog( listBin, -10.0f, 6.0f, 10.0f, 90.0f ), 1.0e-5f );
    SW_EXPECT_NEAR( MathUtil::log2( 0.18f ), AutoExposureReference::computeHistogramPercentileMeanLog( listBin, -10.0f, 6.0f, 10.0f, 90.0f ), binWidth * 0.5f );
}

SW_TEST_FILE_END()
