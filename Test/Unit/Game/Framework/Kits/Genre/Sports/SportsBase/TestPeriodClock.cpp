// 경기 구간의 시계 — 죽은 공에서 멈춤 · 구간 넘기기 · 연장(시간 제한 있음과 없음)
#include "pch.h"

#include "Core/Base/Constants.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/PeriodClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPeriodClock )

using namespace sw;

namespace
{
    constexpr StepSeconds kClockStep{ constant::time::kDefaultFixedStepSeconds };
    constexpr int32       kStepsPerSecond = 60;

    /** @brief 2 초 구간 둘과 1 초 연장입니다. */
    struct PeriodClockTest
    {
        PeriodRules _rules{};
        PeriodClock _clock{};

        PeriodClockTest()
        {
            _rules._periodCount    = 2;
            _rules._periodLength   = Duration::fromSeconds( 2 );
            _rules._overtimeLength = Duration::fromSeconds( 1 );
        }

        /** @brief @p stepCount 걸음 안에 구간이 끝난 횟수입니다. */
        int32 advance( int32 stepCount )
        {
            int32 finishedCount = 0;
            for ( int32 step = 0; step < stepCount; ++step )
            {
                finishedCount += _clock.update( kClockStep ) ? 1 : 0;
            }
            return finishedCount;
        }
    };
} // namespace

/** @brief [PeriodClockTest] 구간은 멈춘 채로 열리고, 죽은 공 동안은 흐르지 않는다 */
SW_TEST_CASE_F( PeriodClockTest, DeadBallStopsTheClock )
{
    _clock.initialize( _rules );
    SW_EXPECT_EQUAL( 0, advance( kStepsPerSecond ) );
    SW_EXPECT_NEAR( 2.0f, _clock.getRemaining(), 1.0e-4f );
    _clock.resume();
    SW_EXPECT_EQUAL( 0, advance( kStepsPerSecond ) );
    SW_EXPECT_NEAR( 1.0f, _clock.getRemaining(), 0.02f );
    _clock.pause();
    SW_EXPECT_EQUAL( 0, advance( kStepsPerSecond * 5 ) );
    SW_EXPECT_NEAR( 1.0f, _clock.getRemaining(), 0.02f );
}

/** @brief [PeriodClockTest] 구간의 끝은 한 걸음에만 알리고, 정규 구간을 다 쓰면 연장으로 간다 */
SW_TEST_CASE_F( PeriodClockTest, PeriodsRunIntoOvertime )
{
    _clock.initialize( _rules );
    _clock.resume();
    SW_EXPECT_EQUAL( 1, advance( kStepsPerSecond * 3 ) );
    SW_EXPECT_FALSE( _clock.isRunning() );
    SW_REQUIRE_TRUE( _clock.tryStartNextPeriod() );
    SW_EXPECT_EQUAL( 1, _clock.getPeriod() );
    _clock.resume();
    SW_EXPECT_EQUAL( 1, advance( kStepsPerSecond * 3 ) );
    SW_EXPECT_FALSE( _clock.tryStartNextPeriod() );
    _clock.startOvertime();
    SW_EXPECT_TRUE( _clock.isOvertime() );
    _clock.resume();
    SW_EXPECT_EQUAL( 1, advance( kStepsPerSecond * 2 ) );
    SW_EXPECT_FALSE( _clock.tryStartNextPeriod() ); // 연장 뒤에는 정규 구간이 없다
}

/** @brief [PeriodClockTest] 길이 0 인 연장은 시간으로 끝나지 않는다 */
SW_TEST_CASE_F( PeriodClockTest, UnlimitedOvertimeNeverRunsOut )
{
    _rules._overtimeLength = Duration::zero();
    _clock.initialize( _rules );
    _clock.startOvertime();
    _clock.resume();
    SW_EXPECT_EQUAL( 0, advance( kStepsPerSecond * 10 ) );
    SW_EXPECT_NEAR( 0.0f, _clock.getRemaining(), 1.0e-6f );
}

SW_TEST_FILE_END()
