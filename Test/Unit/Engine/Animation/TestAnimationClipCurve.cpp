// 클립 실수 곡선의 키 줄이기(`AnimationClipCurve::reduceKeys`) — 선형 보간으로 되살아나는 키만 빼고, 어느 시각에서도 허용 오차를 넘지 않는지 본다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/AnimationClip.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationClipCurve )

using namespace sw;

namespace
{
    constexpr uint32  kKeyCount = 61;
    constexpr float32 kLastKeyTime = 2.0f;

    /** @brief 키 @p keyIndex 의 시각입니다(같은 간격). */
    float32 makeKeyTime( uint32 keyIndex )
    {
        return kLastKeyTime * static_cast<float32>( keyIndex ) / static_cast<float32>( kKeyCount - 1 );
    }

    /** @brief 한 바퀴 사인(진폭 1)을 같은 간격 키로 구운 곡선입니다 — 임포트가 표본마다 키를 낸 모프 가중치 곡선의 모양이다. */
    AnimationClipCurve makeSineCurve()
    {
        AnimationClipCurve curve{};
        for ( uint32 keyIndex = 0; keyIndex < kKeyCount; ++keyIndex )
        {
            const float32 time = makeKeyTime( keyIndex );
            curve._listKey.push_back( AnimationClipCurve::Key{ time, MathUtil::sin( time * MathUtil::kPi ) } );
        }
        return curve;
    }
} // namespace

/**
 * @brief [AnimationClipCurveTest] 한 직선 위의 키는 양 끝만 남고, 굽은 곡선은 키가 줄되 원래 키 시각과 그 사이에서 허용 오차를 넘지 않는다
 */
SW_TEST_CASE( AnimationClipCurveTest, ReduceKeysStaysWithinTheTolerance )
{
    AnimationClipCurve line{};
    for ( uint32 keyIndex = 0; keyIndex < kKeyCount; ++keyIndex )
    {
        line._listKey.push_back( AnimationClipCurve::Key{ makeKeyTime( keyIndex ), makeKeyTime( keyIndex ) } ); // 기울기가 있어야 보간을 본다
    }
    SW_EXPECT_EQUAL( kKeyCount - 2u, line.reduceKeys( 1.0e-6f ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, line._listKey.size() );
    SW_EXPECT_NEAR( 0.0f, line._listKey[0]._time, 0.0f );
    SW_EXPECT_NEAR( kLastKeyTime, line._listKey[1]._time, 0.0f );

    constexpr float32        kTolerance = 0.01f;
    const AnimationClipCurve original   = makeSineCurve();
    AnimationClipCurve       reduced    = original;
    const uint32             removed    = reduced.reduceKeys( kTolerance );
    SW_EXPECT_TRUE( removed > 0u );
    SW_EXPECT_EQUAL( original._listKey.size(), reduced._listKey.size() + removed );
    SW_EXPECT_TRUE( reduced._listKey.size() >= 5u ); // 사인 한 바퀴는 양 끝 · 두 꼭대기 · 가운데 없이는 0.01 안에 들 수 없다
    // 두 곡선 모두 키 사이가 선형이라 차이는 원래 키 시각에서 가장 크다. 키 사이 가운데도 함께 본다.
    for ( uint32 probeIndex = 0; probeIndex < ( kKeyCount - 1 ) * 2 + 1; ++probeIndex )
    {
        const float32 time = kLastKeyTime * static_cast<float32>( probeIndex ) / static_cast<float32>( ( kKeyCount - 1 ) * 2 );
        SW_EXPECT_NEAR( original.evaluate( time ), reduced.evaluate( time ), kTolerance + 1.0e-5f );
    }

    // 허용 오차가 진폭보다 크면 양 끝만 남는다.
    AnimationClipCurve flat = original;
    flat.reduceKeys( 2.0f );
    SW_EXPECT_EQUAL( size_t{ 2 }, flat._listKey.size() );
}

/**
 * @brief [AnimationClipCurveTest] 시각이 같은 키(계단)와 키가 둘 이하인 곡선은 그대로다
 */
SW_TEST_CASE( AnimationClipCurveTest, ReduceKeysKeepsStepsAndShortCurves )
{
    AnimationClipCurve step{};
    step._listKey = vector<AnimationClipCurve::Key>{
        {0.0f, 0.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
        {2.0f, 1.0f}
    };
    SW_EXPECT_EQUAL( 0u, step.reduceKeys( 0.1f ) );
    SW_EXPECT_EQUAL( size_t{ 4 }, step._listKey.size() );
    SW_EXPECT_NEAR( 0.0f, step.evaluate( 0.75f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, step.evaluate( 1.25f ), 1.0e-6f );

    AnimationClipCurve pair{};
    pair._listKey = vector<AnimationClipCurve::Key>{
        {0.0f, 0.0f},
        {1.0f, 1.0f}
    };
    SW_EXPECT_EQUAL( 0u, pair.reduceKeys( 10.0f ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, pair._listKey.size() );
}

SW_TEST_FILE_END()
