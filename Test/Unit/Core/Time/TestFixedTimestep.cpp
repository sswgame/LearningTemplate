// FixedTimestep — 쌓인 시간만큼 고정 스텝을 내고 남은 시간이 보간 비가 되는지, 긴 프레임을 상한에서 자르는지, 스텝을 나눠도 반올림으로 밀리지 않는지.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Time/FixedTimestep.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>
#include <type_traits>

SW_TEST_FILE_BEGIN( TestFixedTimestep )

using namespace sw;

// 걸음 누적기는 프레임의 게임 시간을 받는다 — 실제 시간 · 맨 float 는 컴파일되지 않고, 한 걸음 길이는 형식으로 나온다(결함 511b3359 · 41653ecd 의 바탕).
static_assert( std::is_invocable_v<decltype( &FixedTimestep::consume ), FixedTimestep&, RealSeconds> == false && std::is_invocable_v<decltype( &FixedTimestep::consume ), FixedTimestep&, float32> == false, "a step accumulator takes game time" );
static_assert( std::is_same_v<decltype( FixedTimestep{}.getStep() ), StepSeconds>, "one step comes out as a step length" );

SW_TEST_CASE( FixedTimestepTest, StepsAndAlpha )
{
    FixedTimestep timestep( 0.01f, 0.08f );
    SW_EXPECT_EQUAL( 0, timestep.consume( GameSeconds{ 0.005f } ).getCount() );
    SW_EXPECT_NEAR( 0.5f, timestep.getAlpha(), 1e-4f );
    SW_EXPECT_EQUAL( 1, timestep.consume( GameSeconds{ 0.0075f } ).getCount() ); // 0.0125 → 한 스텝, 0.0025 남음
    SW_EXPECT_NEAR( 0.25f, timestep.getAlpha(), 1e-3f );
    SW_EXPECT_EQUAL( 3, timestep.consume( GameSeconds{ 0.03f } ).getCount() );
    SW_EXPECT_NEAR( 0.25f, timestep.getAlpha(), 1e-3f );

    // 60 Hz 프레임을 60 Hz 스텝으로, 1/60 초를 1/180 초 스텝 셋으로 — 반올림 오차가 스텝 하나를 다음 프레임으로 밀지 않는다.
    FixedTimestep sixty( 1.0f / 60.0f, 0.25f );
    FixedTimestep subStep( 1.0f / 60.0f / 3.0f, 0.25f );
    int32          sixtySteps = 0;
    for ( int32 frameIndex = 0; frameIndex < 600; ++frameIndex )
    {
        sixtySteps += sixty.consume( GameSeconds{ 1.0f / 60.0f } ).getCount();
        SW_EXPECT_EQUAL( 3, subStep.consume( GameSeconds{ 1.0f / 60.0f } ).getCount() );
    }
    SW_EXPECT_EQUAL( 600, sixtySteps );
}

/**
 * @brief [FixedTimestepTest] 범위 `for` 는 이번에 낼 스텝 수만큼 돌며 스텝 길이를 준다. 낼 스텝이 없으면 돌지 않는다
 */
SW_TEST_CASE( FixedTimestepTest, RangeGivesOneStepLengthPerStep )
{
    FixedTimestep timestep( 0.25f, 1.0f );
    int32          visitCount = 0;
    float32        stepped    = 0.0f;
    for ( const StepSeconds stepTime : timestep.consume( GameSeconds{ 0.75f } ) )
    {
        ++visitCount;
        stepped += stepTime.count();
    }
    SW_EXPECT_EQUAL( 3, visitCount );
    SW_EXPECT_NEAR( 0.75f, stepped, 1e-6f );
    for ( const StepSeconds stepTime : timestep.consume( GameSeconds{ 0.1f } ) )
    {
        stepped += stepTime.count();
    }
    SW_EXPECT_NEAR( 0.75f, stepped, 1e-6f );
}

SW_TEST_CASE( FixedTimestepTest, LongFrameIsClampedAndBadDeltaIgnored )
{
    FixedTimestep timestep( 0.01f, 0.04f ); // 프레임당 4 스텝
    SW_EXPECT_EQUAL( 4, timestep.consume( GameSeconds{ 1.0f } ).getCount() );
    SW_EXPECT_TRUE( timestep.getAlpha() < 1.0f );
    SW_EXPECT_EQUAL( 1, timestep.consume( GameSeconds{ 0.01f } ).getCount() ); // 다음 프레임은 평소대로 — 따라잡지 않는다

    SW_EXPECT_EQUAL( 0, timestep.consume( GameSeconds{ -1.0f } ).getCount() );
    // NaN 시간 길이는 `GameSeconds` 를 만들 때 멈춘다. 맨 float 인 배속만 여기서 거른다.
    const float32 notANumber = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_EQUAL( 0, timestep.consumeScaled( GameSeconds{ 0.01f }, notANumber, 8 ).getCount() );
    SW_EXPECT_TRUE( timestep.getAlpha() < 1.0f ); // NaN 이 누적기에 들어가지 않았다
}

/**
 * @brief [FixedTimestepTest] 배속 걸음은 한 번에 상한까지만 내고 남은 밀림은 버린다. 배속에는 위 끝이 없어 상한이 없으면 1e9 배속이 한 프레임을 끝없이 돌린다
 */
SW_TEST_CASE( FixedTimestepTest, ScaledStepsStopAtTheCapAndDropTheRest )
{
    FixedTimestep timestep( 0.01f, 0.04f );
    SW_EXPECT_EQUAL( 8, timestep.consumeScaled( GameSeconds{ 0.04f }, 2.0f, 16 ).getCount() ); // 상한 아래면 배속만큼
    SW_EXPECT_EQUAL( 16, timestep.consumeScaled( GameSeconds{ 0.04f }, 1.0e9f, 16 ).getCount() );
    SW_EXPECT_NEAR( 0.0f, timestep.getAlpha(), 1.0e-6f ); // 남은 밀림은 다음 프레임으로 넘기지 않는다
    SW_EXPECT_EQUAL( 1, timestep.consume( GameSeconds{ 0.01f } ).getCount() );

    // 상한에 딱 닿은 프레임의 한 스텝 미만 나머지는 남는다 — 버리면 느린 프레임이 이어질 때 그만큼 시간이 빠진다
    FixedTimestep capped( 1.0f, 8.0f );
    SW_EXPECT_EQUAL( 4, capped.consumeScaled( GameSeconds{ 4.5f }, 1.0f, 4 ).getCount() );
    SW_EXPECT_NEAR( 0.5f, capped.getAccumulator(), 1.0e-6f );
}

/**
 * @brief [FixedTimestepTest] 쌓인 시간은 0 이상 · 한 스텝과 한 프레임 상한 가운데 큰 것까지만 되돌리고, 거절하면 값을 둔다. 스텝을 바꿔도 쌓인 시간은 남는다
 */
SW_TEST_CASE( FixedTimestepTest, RestoreAccumulatorRefusesOutOfRangeAndConfigureKeepsIt )
{
    FixedTimestep timestep( 0.05f, 0.25f );
    SW_REQUIRE_TRUE( timestep.restoreAccumulator( 0.03f ) );
    SW_EXPECT_FALSE( timestep.restoreAccumulator( -0.01f ) );
    SW_EXPECT_FALSE( timestep.restoreAccumulator( 0.26f ) );
    SW_EXPECT_FALSE( timestep.restoreAccumulator( std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_NEAR( 0.03f, timestep.getAccumulator(), 1.0e-6f );

    timestep.configure( 0.02f, 0.1f );
    SW_EXPECT_NEAR( 0.03f, timestep.getAccumulator(), 1.0e-6f );
    SW_EXPECT_EQUAL( 1, timestep.consume( GameSeconds{ 0.001f } ).getCount() ); // 0.031 → 한 걸음(0.02), 0.011 남음
    SW_EXPECT_NEAR( 0.02f, timestep.getStep().count(), 1.0e-7f );
}

/**
 * @brief [FixedTimestepTest] 고정 스텝은 프레임을 같은 걸음으로 쪼개고 남은 시간을 넘기며, 한 프레임에 받는 시간을 자른다
 */
SW_TEST_CASE( FixedTimestepTest, FixedTimestepCarriesRemainderAndClampsFrames )
{
    FixedTimestep timestep( 0.1f, 0.25f );
    SW_EXPECT_EQUAL( 0, timestep.consume( GameSeconds{ 0.05f } ).getCount() );
    SW_EXPECT_EQUAL( 1, timestep.consume( GameSeconds{ 0.06f } ).getCount() ); // 0.11 — 한 걸음, 0.01 남는다
    SW_EXPECT_NEAR( 0.1f, timestep.getAlpha(), 1.0e-3f );
    SW_EXPECT_EQUAL( 2, timestep.consume( GameSeconds{ 10.0f } ).getCount() ); // 0.25 로 잘린다 → 0.26
    SW_EXPECT_EQUAL( 0, timestep.consume( GameSeconds{ -1.0f } ).getCount() );
    timestep.reset();
    SW_EXPECT_NEAR( 0.0f, timestep.getAlpha(), 1.0e-6f );

    // 프레임을 어떻게 쪼개도 걸음 수의 합은 같다.
    FixedTimestep coarse( 1.0f / 60.0f, 0.25f );
    FixedTimestep fine( 1.0f / 60.0f, 0.25f );
    int32          coarseSteps = 0;
    int32          fineSteps   = 0;
    for ( int32 frameIndex = 0; frameIndex < 30; ++frameIndex )
    {
        coarseSteps += coarse.consume( GameSeconds{ 1.0f / 30.0f } ).getCount();
    }
    for ( int32 frameIndex = 0; frameIndex < 144; ++frameIndex )
    {
        fineSteps += fine.consume( GameSeconds{ 1.0f / 144.0f } ).getCount();
    }
    SW_EXPECT_TRUE( MathUtil::abs( coarseSteps - fineSteps ) <= 1 );
}

SW_TEST_FILE_END()
