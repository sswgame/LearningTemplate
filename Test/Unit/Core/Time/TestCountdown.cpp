// Countdown · RateAccumulator — 끝난 걸음에 한 번 알리고 늦음을 한 간격까지 잇는지, 반복 빈도가 프레임률에 매이지 않는지, 비율의 분수 몫을 넘기는지.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Countdown.h"

#include "Framework/TestCaseRegistration.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestCountdown )

using namespace sw;

// 결함 이력 모양 1(쿨다운 · 지속 시간에 실제 시간 · 맨 float 가 흘렀다 — a67dcef0 · 308250fe): 게임 시간만 받고, 한 걸음은 게임 시간으로 넓어진다.
static_assert( std::is_invocable_v<decltype( &Countdown::update ), Countdown&, GameSeconds> && std::is_invocable_v<decltype( &Countdown::update ), Countdown&, StepSeconds>, "game time and one fixed step flow a countdown" );
static_assert( std::is_invocable_v<decltype( &Countdown::update ), Countdown&, RealSeconds> == false && std::is_invocable_v<decltype( &Countdown::update ), Countdown&, float32> == false, "wall clock time or a bare float does not" );
static_assert( std::is_invocable_v<decltype( &Countdown::start ), Countdown&, float32> == false && std::is_constructible_v<Countdown, float32> == false, "a deadline length is a Duration, not bare float seconds" );
static_assert( std::is_invocable_v<decltype( &RealCountdown::update ), RealCountdown&, RealSeconds> && std::is_invocable_v<decltype( &RealCountdown::update ), RealCountdown&, GameSeconds> == false &&
                   std::is_invocable_v<decltype( &RealCountdown::update ), RealCountdown&, float32> == false,
               "a real-time countdown takes only real time" );
// 두 판은 한 몸통에 시계 꼬리표만 다르다. 서로 바뀌지 않으므로 실제 시간 판 안에서 게임 시간으로 바꿔 흘리는 길이 없다.
static_assert( std::is_same_v<Countdown, CountdownT<GameClockTag>> && std::is_same_v<RealCountdown, CountdownT<RealClockTag>>, "one body, the clock is the tag" );
static_assert( std::is_convertible_v<Countdown, RealCountdown> == false && std::is_convertible_v<RealCountdown, Countdown> == false, "game and real countdowns must not mix" );

/**
 * @brief [CountdownTest] 진행률은 부르는 쪽이 넘긴 전체 길이에서 지난 비율이다. 막 걸면 0, 끝나면 1, 전체보다 길게 남으면 0 이다
 * @details 전체 길이는 정의가 가진 사실이라 남은 시간 칸에 함께 들지 않는다(상태 바이트는 `_remaining` 하나 그대로).
 */
SW_TEST_CASE( CountdownTest, ProgressIsElapsedShareOfTheGivenTotal )
{
    static_assert( sizeof( Countdown ) == sizeof( float32 ), "a countdown carries only the remaining time" );
    const Duration total = Duration::fromSeconds( 4 );
    Countdown      build( total );
    SW_EXPECT_NEAR( 0.0f, build.getProgress( total ), 1.0e-6f );
    (void)build.update( GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 0.25f, build.getProgress( total ), 1.0e-6f );
    SW_EXPECT_TRUE( build.update( GameSeconds{ 3.5f } ) );
    SW_EXPECT_NEAR( 1.0f, build.getProgress( total ), 1.0e-6f ); // 늦음(음수)은 1 을 넘기지 않는다
    build.start( Duration::fromSeconds( 8 ) );
    SW_EXPECT_NEAR( 0.0f, build.getProgress( total ), 1.0e-6f );

    RealCountdown fade( Duration::fromSeconds( 2 ) );
    (void)fade.update( RealSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 0.25f, fade.getProgress( Duration::fromSeconds( 2 ) ), 1.0e-6f );
}

/**
 * @brief [CountdownTest] `updateRepeatCount` 는 한 걸음에 밀린 간격 수만큼(상한까지) 내고, 상한을 넘은 밀림은 버린다
 * @details 0.25 초 간격을 1 초 걸음으로 돌리면 걸음마다 넷이고, 상한 3 이면 셋 뒤 남은 시간은 0 이라 다음 걸음에 다시 낸다.
 */
SW_TEST_CASE( CountdownTest, CountdownRepeatCountCatchesUpToTheCap )
{
    const Duration interval = Duration::fromMilliseconds( 250 );
    Countdown      pool;
    pool.start( interval );
    SW_EXPECT_EQUAL( 0, pool.updateRepeatCount( GameSeconds{ 0.2f }, interval, 8 ) );
    SW_EXPECT_EQUAL( 1, pool.updateRepeatCount( GameSeconds{ 0.1f }, interval, 8 ) ); // 0.3 초 — 늦은 0.05 를 다음 간격에서 뺀다
    SW_EXPECT_NEAR( 0.2f, pool.getRemaining(), 1.0e-5f );
    SW_EXPECT_EQUAL( 4, pool.updateRepeatCount( GameSeconds{ 1.0f }, interval, 8 ) );
    SW_EXPECT_EQUAL( 3, pool.updateRepeatCount( GameSeconds{ 10.0f }, interval, 3 ) );
    SW_EXPECT_NEAR( 0.0f, pool.getRemaining(), 1.0e-6f ); // 넘친 밀림은 버렸다
    SW_EXPECT_EQUAL( 0, pool.updateRepeatCount( GameSeconds{ 0.0f }, interval, 3 ) );
    SW_EXPECT_EQUAL( 1, pool.updateRepeatCount( GameSeconds{ 0.01f }, interval, 3 ) );
}

namespace
{
    /** @brief 고정 dt 로 @p seconds 동안 끝날 때마다 다시 걸어 낸 횟수입니다(게임 루프 순서 — 흘리고, 끝났으면 내고 다시 건다). */
    int32 countRepeatsFor( Duration interval, float32 framesPerSecond, float32 seconds )
    {
        Countdown     cooldown;
        const float32 deltaTime  = 1.0f / framesPerSecond;
        const int32   frameCount = MathUtil::roundToInt<int32>( seconds * framesPerSecond );
        int32         count      = 0;
        for ( int32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
        {
            cooldown.update( GameSeconds{ deltaTime } );
            if ( cooldown.isActive() )
                continue;
            ++count;
            cooldown.restart( interval );
        }
        return count;
    }
} // namespace

/**
 * @brief [CountdownTest] 남은 시간은 끝난 걸음에 한 번 알리고, 그 걸음에 다시 걸면 지나친 몫(늦음)을 한 간격까지 다음 간격에서 뺀다
 * @details 쉬다가 다시 걸면 늦음을 잇지 않는다(다음 `tick` 이 지운다). 0 이하 걸음은 아무것도 하지 않는다. `extendTo` 는 더 길 때만 늘린다.
 */
SW_TEST_CASE( CountdownTest, CountdownEndsOnceAndRestartCarriesOneIntervalOfLateness )
{
    Countdown countdown;
    SW_EXPECT_FALSE( countdown.isActive() );
    SW_EXPECT_FALSE( countdown.update( GameSeconds{ 0.1f } ) ); // 꺼진 채 흘려도 끝나지 않는다
    countdown.start( Duration::fromSeconds( 1 ) );
    SW_EXPECT_FALSE( countdown.update( GameSeconds{ 0.6f } ) );
    SW_EXPECT_TRUE( countdown.isActive() );
    SW_EXPECT_NEAR( 0.4f, countdown.getRemaining(), 1.0e-5f );
    SW_EXPECT_FALSE( countdown.update( GameSeconds{ 0.0f } ) ); // 0 걸음은 그대로
    SW_EXPECT_TRUE( countdown.update( GameSeconds{ 0.6f } ) );  // 이번 걸음에 끝났다 — 0.2 지나쳤다
    SW_EXPECT_FALSE( countdown.isActive() );
    SW_EXPECT_NEAR( 0.0f, countdown.getRemaining(), 1.0e-6f );
    countdown.restart( Duration::fromSeconds( 1 ) );
    SW_EXPECT_NEAR( 0.8f, countdown.getRemaining(), 1.0e-5f ); // 늦은 0.2 를 뺐다
    SW_EXPECT_FALSE( countdown.update( GameSeconds{ 0.7f } ) );
    SW_EXPECT_TRUE( countdown.update( GameSeconds{ 0.7f } ) );
    SW_EXPECT_FALSE( countdown.update( GameSeconds{ 0.1f } ) ); // 다시 걸지 않았다 — 늦음이 지워지고 다시 알리지 않는다
    countdown.restart( Duration::fromSeconds( 1 ) );
    SW_EXPECT_NEAR( 1.0f, countdown.getRemaining(), 1.0e-6f ); // 쉰 시간은 잇지 않는다

    // 걸음이 간격보다 길면 잇는 몫은 한 간격까지 — 결과가 0 이어도 걸음마다 한 번이지 몰아 내지 않는다.
    countdown.start( Duration::fromMilliseconds( 100 ) );
    SW_EXPECT_TRUE( countdown.update( GameSeconds{ 0.5f } ) );
    countdown.restart( Duration::fromMilliseconds( 250 ) );
    SW_EXPECT_FALSE( countdown.isActive() );
    SW_EXPECT_FALSE( countdown.update( GameSeconds{ 0.5f } ) );
    SW_EXPECT_FALSE( countdown.isActive() );

    // 아직 남아 있을 때 다시 걸면 새로 거는 것과 같다.
    countdown.start( Duration::fromMilliseconds( 500 ) );
    countdown.restart( Duration::fromSeconds( 2 ) );
    SW_EXPECT_NEAR( 2.0f, countdown.getRemaining(), 1.0e-6f );
    countdown.extendTo( Duration::fromSeconds( 1 ) );
    SW_EXPECT_NEAR( 2.0f, countdown.getRemaining(), 1.0e-6f );
    countdown.extendTo( Duration::fromSeconds( 3 ) );
    SW_EXPECT_NEAR( 3.0f, countdown.getRemaining(), 1.0e-6f );
    countdown.clear();
    SW_EXPECT_FALSE( countdown.isActive() );
}

/**
 * @brief [CountdownTest] 끝난 걸음에 `restart` 로 다시 거는 반복은 프레임률과 상관없이 설계 빈도(시간 / 간격)를 낸다
 * @details 0.095 초 간격을 30 · 60 · 144 fps 로 10 초 — 설계 105.26 회 ±1. 늦음을 버리면(`start`) 간격이 `ceil( 간격 / dt ) × dt` 로 늘어
 *          30 · 60 fps 에서 100 회가 된다. 간격보다 긴 프레임(5 fps)은 프레임마다 한 번 — 50 회이고 몰아 내지 않는다.
 */
SW_TEST_CASE( CountdownTest, CountdownRepeatRateDoesNotDependOnFrameRate )
{
    const Duration interval = Duration::fromMilliseconds( 95 );
    const float32  seconds  = 10.0f;
    for ( const float32 framesPerSecond : { 30.0f, 60.0f, 144.0f } )
    {
        SW_EXPECT_NEAR( seconds / interval.toSecondsFloat32(), static_cast<float32>( countRepeatsFor( interval, framesPerSecond, seconds ) ), 1.0f );
    }
    SW_EXPECT_EQUAL( 50, countRepeatsFor( interval, 5.0f, seconds ) );
}

/**
 * @brief [CountdownTest] `tickRepeat` — 누르고 있는 동안 간격마다 한 번, 지나친 몫을 이어 빈도가 걸음 크기에 매이지 않고, 쉬면 늦음을 버린다
 * @details 테스트 게임 둘이 이 줄을 쓴다 — 복셀 광산 블록 놓기(0.25 초 간격, 걸음 0.1 초 상한)와 사격장 적 휘두르기(1.5 초). 손으로 세던 판
 *          (`x -= dt; if ( want && x <= 0 ) x = interval;`)은 0.1 초 걸음에서 놓기 간격을 0.3 초로 늘렸다 — 10 초 누르면 41 이 아니라 34 번.
 */
SW_TEST_CASE( CountdownTest, CountdownTickRepeatKeepsTheHeldRate )
{
    BLOCK( "복셀 광산 블록 놓기 — 0.25 초 간격을 0.1 초 걸음 · 60 fps 로 10 초 누르고 있으면 첫 누름 + 40 번" )
    {
        for ( const float32 deltaTime : { 0.1f, 1.0f / 60.0f } )
        {
            Countdown   placeCooldown;
            const int32 stepCount  = MathUtil::roundToInt<int32>( 10.0f / deltaTime );
            int32       placeCount = 0;
            for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
            {
                placeCount += placeCooldown.updateRepeat( GameSeconds{ deltaTime }, Duration::fromMilliseconds( 250 ), true ) ? 1 : 0;
            }
            SW_EXPECT_NEAR( 41.0f, static_cast<float32>( placeCount ), 1.0f );
        }
    }
    BLOCK( "사격장 적 휘두르기 — 사정거리 밖에서 쉰 시간은 잇지 않는다(들어오면 한 번, 몰아 휘두르지 않는다)" )
    {
        Countdown swingCooldown;
        swingCooldown.start( Duration::fromMilliseconds( 750 ) );
        int32 swingCount = 0;
        for ( int32 stepIndex = 0; stepIndex < 50; ++stepIndex ) // 5 초 사정거리 밖
        {
            swingCount += swingCooldown.updateRepeat( GameSeconds{ 0.1f }, Duration::fromMilliseconds( 1500 ), false ) ? 1 : 0;
        }
        SW_EXPECT_EQUAL( 0, swingCount );
        SW_EXPECT_TRUE( swingCooldown.updateRepeat( GameSeconds{ 0.1f }, Duration::fromMilliseconds( 1500 ), true ) ); // 들어온 걸음에 한 번
        SW_EXPECT_FALSE( swingCooldown.updateRepeat( GameSeconds{ 0.1f }, Duration::fromMilliseconds( 1500 ), true ) );
        SW_EXPECT_NEAR( 1.4f, swingCooldown.getRemaining(), 1.0e-4f );
    }
}

/**
 * @brief [CountdownTest] 비율 누적기는 분수 몫을 다음 걸음으로 넘겨 긴 시간의 합이 비율 × 시간이 된다 — 하나씩 · 정수 부분 통째로
 */
SW_TEST_CASE( CountdownTest, RateAccumulatorCarriesTheFractionAcrossSteps )
{
    RateAccumulator arrival;
    int32           arrivalCount = 0;
    for ( int32 stepIndex = 0; stepIndex < 100; ++stepIndex )
    {
        arrival.add( 0.25f ); // 2 진수로 정확한 몫 — 합이 정확히 25
        while ( arrival.takeOne() )
        {
            ++arrivalCount;
        }
    }
    SW_EXPECT_EQUAL( 25, arrivalCount );
    SW_EXPECT_TRUE( 0.0f <= arrival.getFraction() && arrival.getFraction() < 1.0f );

    RateAccumulator cost;
    int32           costTotal = 0;
    for ( int32 stepIndex = 0; stepIndex < 60; ++stepIndex )
    {
        cost.add( 2.5f / 60.0f * 7.0f ); // 초당 2.5 를 7 초짜리 걸음 60 번
        costTotal += cost.takeWhole();
    }
    SW_EXPECT_TRUE( MathUtil::abs( costTotal - 17 ) <= 1 );
    cost.reset();
    SW_EXPECT_NEAR( 0.0f, cost.getFraction(), 1.0e-6f );
}

/** @brief [CountdownTest] 자식 역할: 비율 누적기에 2^24 를 넘게 쌓는다. 멈춰야 한다(넘긴 뒤에는 `takeOne` 이 1 을 빼도 값이 그대로라 고리가 끝나지 않는다). */
SW_TEST_CHILD_ROLE( CountdownTest, RateAccumulatorPastLimitChild )
{
    RateAccumulator accumulator;
    accumulator.add( RateAccumulator::kMaxFraction );
    accumulator.add( 2.0f );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [CountdownTest] 비율 누적기가 2^24 를 넘는 합을 받으면 까닭을 남기고 프로세스를 멈춘다(0 이 아닌 종료 코드) */
SW_TEST_CASE( CountdownTest, RateAccumulatorPastLimitStopsTheProcess, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "CountdownTest.RateAccumulatorPastLimitChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "RateAccumulator::add went past 2^24" ), child.getOutputTail() );
}

/**
 * @brief [CountdownTest] 비율 누적기는 상한(2^24)까지 받고 정수 부분을 0 쪽으로 잘라 뺀다 - 상한 안에서는 1 을 빼면 값이 줄어 하나씩 빼기가 끝난다
 * @details 상한을 넘는 `add` 는 멈춘다(위 자식 역할 테스트). 여기서는 상한 바로 아래 · 위 끝 · 음수가 정의된 결과를 내는지 본다.
 */
SW_TEST_CASE( CountdownTest, RateAccumulatorStaysWithinTheExactFloatRange )
{
    RateAccumulator atLimit;
    atLimit.add( RateAccumulator::kMaxFraction );
    SW_EXPECT_EQUAL( 16777216, atLimit.takeWhole() );
    SW_EXPECT_EQUAL( 0.0f, atLimit.getFraction() );

    RateAccumulator large;
    large.add( 1000000.75f ); // 2 진수로 정확하다
    SW_EXPECT_TRUE( large.takeOne() );
    SW_EXPECT_EQUAL( 999999.75f, large.getFraction() ); // 상한 안에서는 1 을 빼면 값이 바뀐다
    SW_EXPECT_EQUAL( 999999, large.takeWhole() );
    SW_EXPECT_EQUAL( 0.75f, large.getFraction() );

    RateAccumulator negative;
    negative.add( -2.5f );
    SW_EXPECT_EQUAL( -2, negative.takeWhole() ); // 0 쪽으로 자른다
    SW_EXPECT_EQUAL( -0.5f, negative.getFraction() );
}

SW_TEST_FILE_END()
