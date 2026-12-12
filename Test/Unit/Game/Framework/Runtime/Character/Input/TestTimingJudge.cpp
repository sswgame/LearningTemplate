#include "pch.h"

#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Framework/TestCaseRegistration.h"

// TimingJudgeTest: 이른 쪽 · 늦은 쪽 폭이 따로인 창에서 놓침(`hasExpired`)과 가장 이른 누름(`getEarliestWidth`)이 판정(`judge`)과 어긋나지 않는지. nogpu.

using namespace sw;

/** @brief [TimingJudgeTest] 맨 뒤 창(두 폭의 합이 가장 큰 것)보다 늦은 쪽 · 이른 쪽이 넓은 창이 있어도, 판정이 맞히는 누름을 놓침 · 이른 누름으로 치지 않는다 */
SW_TEST_CASE( TimingJudgeTest, ExpiryAndEarliestFollowTheWidestSide )
{
    TimingWindow lateWindow;
    lateWindow._grade             = hashed_string( "Late" );
    lateWindow._earlyWidthSeconds = Duration::fromMilliseconds( 10 );
    lateWindow._lateWidthSeconds  = Duration::fromMilliseconds( 200 );
    TimingWindow earlyWindow;
    earlyWindow._grade             = hashed_string( "Early" );
    earlyWindow._earlyWidthSeconds = Duration::fromMilliseconds( 300 );
    earlyWindow._lateWidthSeconds  = Duration::fromMilliseconds( 50 );

    TimingJudge judge;
    judge.setWindows( { lateWindow, earlyWindow } ); // 합 210 ms · 350 ms 라 맨 뒤 창의 늦은 폭은 50 ms 뿐이다

    const float32 kTarget = 1.0f;
    SW_REQUIRE_TRUE( judge.judge( kTarget, kTarget + 0.1f ).isHit() ); // 늦은 쪽 100 ms 는 앞 창이 맞힌다
    SW_EXPECT_FALSE( judge.hasExpired( kTarget, kTarget + 0.1f ) );
    SW_EXPECT_TRUE( judge.hasExpired( kTarget, kTarget + 0.25f ) );
    SW_EXPECT_FALSE( judge.judge( kTarget, kTarget + 0.25f ).isHit() );

    SW_EXPECT_NEAR( 0.3f, judge.getEarliestWidth(), 1e-5f );
    SW_REQUIRE_TRUE( judge.judge( kTarget, kTarget - 0.29f ).isHit() );
}

/** @brief [TimingJudgeTest] 맨 뒤 창이 늦은 쪽으로 넓으면 가장 이른 폭은 앞 창의 이른 폭이다(맨 뒤 창의 이른 폭이 아니다) */
SW_TEST_CASE( TimingJudgeTest, EarliestWidthIsNotTheLastWindowEarlyWidth )
{
    TimingWindow earlyWindow;
    earlyWindow._grade             = hashed_string( "Early" );
    earlyWindow._earlyWidthSeconds = Duration::fromMilliseconds( 300 );
    earlyWindow._lateWidthSeconds  = Duration::fromMilliseconds( 10 );
    TimingWindow lateWindow;
    lateWindow._grade             = hashed_string( "Late" );
    lateWindow._earlyWidthSeconds = Duration::fromMilliseconds( 50 );
    lateWindow._lateWidthSeconds  = Duration::fromMilliseconds( 300 );

    TimingJudge judge;
    judge.setWindows( { earlyWindow, lateWindow } ); // 합 310 ms · 350 ms 라 맨 뒤 창의 이른 폭은 50 ms 뿐이다

    const float32 kTarget = 1.0f;
    SW_REQUIRE_TRUE( judge.judge( kTarget, kTarget - 0.29f ).isHit() ); // 이른 쪽 290 ms 는 앞 창이 맞힌다
    SW_EXPECT_NEAR( 0.3f, judge.getEarliestWidth(), 1e-5f );
    SW_EXPECT_FALSE( judge.hasExpired( kTarget, kTarget + 0.29f ) );
}
