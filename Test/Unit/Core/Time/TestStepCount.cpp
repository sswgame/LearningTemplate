// StepCountTest — 올라가는 정수 걸음 시계: 하나씩 오르고, 지난 걸음 수 · 지난 게임 시간을 내며, 꼬리표가 다른 시계와 섞이지 않는다(nogpu).
#include "pch.h"

#include "Core/Base/expected.h"
#include "Core/Time/FixedStepTimer.h"

#include "Framework/TestCaseRegistration.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestStepCount )

using namespace sw;

namespace
{
    struct MatchStepTag;
    struct ReplayStepTag;
    using MatchStepCount  = StepCount<MatchStepTag>;
    using ReplayStep = StepCount<ReplayStepTag>;
} // namespace

// 정수에서 만들 때는 시계를 그 자리에 적는다. 다른 시계의 걸음은 바뀌지 않는다.
static_assert( std::is_convertible_v<uint64, MatchStepCount> == false, "a raw integer is not a step of a known clock" );
static_assert( std::is_convertible_v<MatchStepCount, ReplayStep> == false && std::is_convertible_v<ReplayStep, MatchStepCount> == false, "steps of different clocks must not mix" );
static_assert( sizeof( MatchStepCount ) == sizeof( uint64 ), "a step count is one uint64" );

/** @brief [StepCountTest] 0 에서 하나씩 오르고, 앞선 걸음과의 차이를 정수로 내며, 지난 시간은 걸음 수 × 걸음 길이다 */
SW_TEST_CASE( StepCountTest, AdvancesAndMeasuresStepsSince )
{
    MatchStepCount now;
    SW_EXPECT_EQUAL( uint64{ 0 }, now.getTicks() );
    const MatchStepCount start = now;
    for ( int32 stepIndex = 0; stepIndex < 3; ++stepIndex )
    {
        now.advance();
    }
    SW_EXPECT_EQUAL( uint64{ 3 }, now.getTicks() );
    SW_EXPECT_EQUAL( uint64{ 3 }, now.getStepsSince( start ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, now.getStepsSince( now ) );
    SW_EXPECT_TRUE( start < now && now != start );
    SW_EXPECT_NEAR( 0.05f, now.getElapsed( StepSeconds{ 1.0f / 60.0f } ).count(), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, now.getElapsedSince( MatchStepCount{ 1 }, StepSeconds{ 0.25f } ).count(), 1.0e-6f );

    // 맨 float 누적은 걸음마다 반올림이 쌓인다. 걸음 수에서 한 번 곱하면 한 시간(21 만 6 천 걸음) 뒤도 그 시각이다.
    const MatchStepCount hourLater{ 216000 };
    SW_EXPECT_NEAR( 3600.0f, hourLater.getElapsed( StepSeconds{ 1.0f / 60.0f } ).count(), 1.0e-3f );

    // "아직 없음" 은 마법값이 아니라 빈 optional 이다.
    optional<MatchStepCount> lastServed;
    SW_EXPECT_FALSE( lastServed.has_value() );
    lastServed = now;
    SW_EXPECT_EQUAL( uint64{ 0 }, now.getStepsSince( *lastServed ) );
}

SW_TEST_FILE_END()
