#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Renderer/Frame/View/TemporalJitterSequence.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTemporalJitterSequence )

// TAA 서브픽셀 지터(RN-2) — 표본은 픽셀 안에 고르게 퍼져 평균이 0 근처이고, 지터를 실은 래스터 위치에서 이번 지터를 빼면 지터 없는 위치(화면 속도의 기준)와 같다.

using namespace sw;

namespace
{
    /** @struct TemporalJitterSequenceTestAccess @brief `TemporalJitterSequence` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TemporalJitterSequenceTestAccess
    {
        static constexpr const utf8* kGetPixelOffset = "getPixelOffset";

        static float2 getPixelOffset( uint32 sampleIndex ) { return test::ReflectedMethod<float2( uint32 )>::callStatic<TemporalJitterSequence>( kGetPixelOffset, sampleIndex ); }
    };

    struct TemporalJitterSequenceTestUtil
    {
        static float2 projectToNdc( const float3& worldPosition, const float4x4& viewProj )
        {
            const float4 clip = float4::transform( float4{ worldPosition._x, worldPosition._y, worldPosition._z, 1.0f }, viewProj );
            return float2{ clip._x / clip._w, clip._y / clip._w };
        }

        static float4x4 makeViewProjection()
        {
            const float4x4 view       = float4x4::makeLookAt( float3{ 2.0f, 3.0f, -6.0f }, float3{ 0.0f, 0.5f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f } );
            const float4x4 projection = float4x4::makePerspectiveFieldOfView( 1.0f, 16.0f / 9.0f, 0.1f, 100.0f );
            return view * projection;
        }
    };
} // namespace

/** @brief [TemporalJitterSequenceTest] 한 바퀴의 표본은 모두 픽셀 안(-0.5 .. 0.5)이고 서로 다르며, 평균은 1/16 px 안이다(한쪽으로 치우친 그림이 남지 않는다). */
SW_TEST_CASE( TemporalJitterSequenceTest, SamplesStayInsidePixelWithNearZeroMean )
{
    float2 sum{};
    for ( uint32 sampleIndex = 0; sampleIndex < TemporalJitterSequence::kSampleCount; ++sampleIndex )
    {
        const float2 offset = TemporalJitterSequenceTestAccess::getPixelOffset( sampleIndex );
        SW_EXPECT_TRUE( -0.5f <= offset._x && offset._x <= 0.5f );
        SW_EXPECT_TRUE( -0.5f <= offset._y && offset._y <= 0.5f );
        for ( uint32 otherIndex = 0; otherIndex < sampleIndex; ++otherIndex )
        {
            const float2 other = TemporalJitterSequenceTestAccess::getPixelOffset( otherIndex );
            SW_EXPECT_FALSE( other._x == offset._x && other._y == offset._y );
        }
        sum._x += offset._x;
        sum._y += offset._y;
    }
    const float32 count = static_cast<float32>( TemporalJitterSequence::kSampleCount );
    SW_EXPECT_NEAR( 0.0, sum._x / count, 1.0 / 16.0 );
    SW_EXPECT_NEAR( 0.0, sum._y / count, 1.0 / 16.0 );
}

/** @brief [TemporalJitterSequenceTest] 지터를 실은 위치에서 이번 지터를 빼면 지터 없는 위치다 — 서 있는 카메라 · 물체의 화면 속도가 지터 때문에 0 이 아니게 되지 않는다. */
SW_TEST_CASE( TemporalJitterSequenceTest, VelocityExcludesJitter )
{
    const float4x4 viewProj = TemporalJitterSequenceTestUtil::makeViewProjection();
    const float3   arrPoint[]{
        float3{ 0.0f,   0.5f,  0.0f},
        float3{ 1.5f, -0.25f,  3.0f},
        float3{-2.0f,   1.0f, 20.0f},
    };
    for ( uint32 sampleIndex = 0; sampleIndex < TemporalJitterSequence::kSampleCount; ++sampleIndex )
    {
        const float2   ndcOffset = TemporalJitterSequence::computeNdcOffset( sampleIndex, 1280u, 720u );
        const float4x4 raster    = TemporalJitterSequence::applyToViewProjection( viewProj, ndcOffset );
        SW_EXPECT_TRUE( ndcOffset._x != 0.0f || ndcOffset._y != 0.0f );
        for ( const float3& point : arrPoint )
        {
            const float2 still    = TemporalJitterSequenceTestUtil::projectToNdc( point, viewProj );
            const float2 jittered = TemporalJitterSequenceTestUtil::projectToNdc( point, raster );
            // 래스터는 지터만큼 옮겨졌다(원근 깊이와 무관하게 같은 화면 거리).
            SW_EXPECT_NEAR( ndcOffset._x, jittered._x - still._x, 1.0e-5 );
            SW_EXPECT_NEAR( ndcOffset._y, jittered._y - still._y, 1.0e-5 );
            // 화면 속도 = (이번 래스터 위치 - 이번 지터) - 지난 위치(지터 없음). 카메라 · 물체가 서 있으면 0 이다.
            SW_EXPECT_NEAR( 0.0, ( jittered._x - ndcOffset._x ) - still._x, 1.0e-5 );
            SW_EXPECT_NEAR( 0.0, ( jittered._y - ndcOffset._y ) - still._y, 1.0e-5 );
        }
    }
}

/** @brief [TemporalJitterSequenceTest] 지터는 한 픽셀 안이다(NDC 로 2 / 크기 이하), 크기가 없으면 지터도 없다. */
SW_TEST_CASE( TemporalJitterSequenceTest, NdcOffsetIsWithinOnePixel )
{
    for ( uint32 sampleIndex = 0; sampleIndex < TemporalJitterSequence::kSampleCount; ++sampleIndex )
    {
        const float2 ndcOffset = TemporalJitterSequence::computeNdcOffset( sampleIndex, 640u, 360u );
        SW_EXPECT_TRUE( MathUtil::abs( ndcOffset._x ) <= 1.0f / 640.0f );
        SW_EXPECT_TRUE( MathUtil::abs( ndcOffset._y ) <= 1.0f / 360.0f );
    }
    const float2 none = TemporalJitterSequence::computeNdcOffset( 3u, 0u, 0u );
    SW_EXPECT_TRUE( none._x == 0.0f && none._y == 0.0f );
}

/** @brief [TemporalJitterSequenceTest] 다시 시작하면 앞서 흐른 프레임 수와 상관없이 다음 프레임이 표본 0 이고 차례대로 돈다 — 앞 씬의 프레임 수가 다음 씬의 그림을 바꾸지 않는다. */
SW_TEST_CASE( TemporalJitterSequenceTest, RestartBeginsAtFirstSample )
{
    TemporalJitterSequence jitter;
    for ( uint32 frame = 0; frame < 5u; ++frame )
    {
        jitter.advanceFrame();
    }
    jitter.restart();
    SW_EXPECT_EQUAL( 0u, jitter.getNextSampleIndex( TemporalJitterSequence::kSampleCount ) );
    for ( uint32 frame = 0; frame < TemporalJitterSequence::kSampleCount * 2u; ++frame )
    {
        jitter.advanceFrame();
        SW_EXPECT_EQUAL( frame % TemporalJitterSequence::kSampleCount, jitter.getSampleIndex( TemporalJitterSequence::kSampleCount ) );
    }
}

/**
 * @brief [TemporalJitterSequenceTest] 위상은 렌더러에 하나라 언제 생긴 뷰든 같은 바퀴 길이면 같은 표본을 쓰고, 바퀴 길이가 다른 뷰는 두 길이의 최소공배수마다 함께 처음에 닿는다
 * @details 사진 앞 정착이 모든 뷰의 다음 표본 0 을 함께 기다리므로, 함께 0 이 되는 프레임이 늘 있어야 한다. 원점 바로 앞 프레임의 번호(부호 없는 -1)도 2 의 거듭제곱 바퀴에서는 마지막 표본이다.
 */
SW_TEST_CASE( TemporalJitterSequenceTest, ViewsWithDifferentCyclesMeetAtTheCycleStart )
{
    TemporalJitterSequence jitter;
    jitter.restart();
    SW_EXPECT_EQUAL( TemporalJitterSequence::kSampleCount - 1u, jitter.getSampleIndex( TemporalJitterSequence::kSampleCount ) );
    uint32 sharedStartCount = 0;
    for ( uint32 frame = 0; frame < 32u * 3u; ++frame )
    {
        jitter.advanceFrame();
        const bool bShortCycleStart = jitter.getNextSampleIndex( TemporalJitterSequence::kSampleCount ) == 0u;
        const bool bLongCycleStart  = jitter.getNextSampleIndex( 32u ) == 0u;
        SW_EXPECT_TRUE( bLongCycleStart == false || bShortCycleStart ); // 32 의 처음은 늘 8 의 처음이다
        sharedStartCount += bLongCycleStart ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 3u, sharedStartCount );
}

/** @brief [TemporalJitterSequenceTest] 시간 업스케일의 바퀴 표본 수는 8 / 배율²(올림)이고 8 .. 64 로 잘린다 — 배율 1 이면 업스케일 없는 8 이다 */
SW_TEST_CASE( TemporalJitterSequenceTest, PhaseCountGrowsWithUpscaleRatio )
{
    SW_EXPECT_EQUAL( TemporalJitterSequence::kSampleCount, TemporalJitterSequence::computePhaseCount( 1.0f ) );
    SW_EXPECT_EQUAL( 32u, TemporalJitterSequence::computePhaseCount( 0.5f ) );
    SW_EXPECT_EQUAL( 15u, TemporalJitterSequence::computePhaseCount( 0.75f ) ); // 8 / 0.5625 = 14.2
    SW_EXPECT_EQUAL( TemporalJitterSequence::kMaxSampleCount, TemporalJitterSequence::computePhaseCount( 0.25f ) );
    SW_EXPECT_EQUAL( TemporalJitterSequence::kSampleCount, TemporalJitterSequence::computePhaseCount( 0.0f ) );
}

/** @brief [TemporalJitterSequenceTest] 디더 문턱 오프셋은 첫 표본이 0 이고(TAA 없는 문턱과 같다), 8 표본이 1/8 칸을 하나씩 덮는다 */
SW_TEST_CASE( TemporalJitterSequenceTest, DitherOffsetCoversEighthsFromZero )
{
    SW_EXPECT_EQUAL( 0.0f, TemporalJitterSequence::getDitherOffset( 0u ) );
    uint32 coveredMask = 0;
    for ( uint32 sampleIndex = 0; sampleIndex < TemporalJitterSequence::kSampleCount; ++sampleIndex )
    {
        const float32 offset = TemporalJitterSequence::getDitherOffset( sampleIndex );
        SW_EXPECT_TRUE( 0.0f <= offset && offset < 1.0f );
        coveredMask |= 1u << static_cast<uint32>( offset * 8.0f );
    }
    SW_EXPECT_EQUAL( 0xFFu, coveredMask );
}

/** @brief [TemporalJitterSequenceTest] 바퀴가 길면 그 수만큼 다른 자리를 돈 뒤 처음으로 돌아온다 */
SW_TEST_CASE( TemporalJitterSequenceTest, LongerCycleWrapsAtPhaseCount )
{
    TemporalJitterSequence jitter;
    jitter.restart();
    jitter.advanceFrame();
    SW_EXPECT_EQUAL( 0u, jitter.getSampleIndex( 32u ) );
    for ( uint32 frame = 1; frame < 32u; ++frame )
    {
        jitter.advanceFrame();
        SW_EXPECT_EQUAL( frame, jitter.getSampleIndex( 32u ) );
    }
    jitter.advanceFrame();
    SW_EXPECT_EQUAL( 0u, jitter.getSampleIndex( 32u ) );
}

SW_TEST_FILE_END()
