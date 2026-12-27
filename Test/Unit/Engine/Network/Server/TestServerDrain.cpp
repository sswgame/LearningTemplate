// ServerDrain — 오케스트레이터의 종료 신호만 접속이 비기를 기다리고, 기한이 되면 접속이 남아도 내려간다. 시각은 넘겨받아 기다리지 않는다.
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Network/Server/ServerDrain.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestServerDrain )

using namespace sw;

/** @brief 접속이 남았으면 기한 직전까지 기다리고, 기한이 되면 끝난다. 먼저 비면 기한 전에 끝난다. */
SW_TEST_CASE( ServerDrainTest, WaitsUntilEmptyOrTheDeadline )
{
    const MonotonicNanoseconds start = MonotonicNanoseconds{} + Duration::fromSeconds( 100 );
    const Duration             wait  = Duration::fromSeconds( 30 );
    ServerDrain                drain;
    SW_EXPECT_FALSE( drain.isActive() );
    SW_EXPECT_FALSE( drain.isFinished( start, 0 ) ); // 종료 요청이 없으면 접속이 없어도 내려가지 않는다

    SW_EXPECT_TRUE( drain.begin( ShutdownCause::Terminate, wait, start ) == wait );
    SW_EXPECT_TRUE( drain.isActive() );
    SW_EXPECT_FALSE( drain.isFinished( start, 2 ) );
    SW_EXPECT_FALSE( drain.isFinished( start + wait - Duration::fromMilliseconds( 1 ), 1 ) );
    SW_EXPECT_TRUE( drain.isFinished( start + Duration::fromSeconds( 5 ), 0 ) );
    SW_EXPECT_TRUE( drain.isFinished( start + wait, 1 ) );
}

/** @brief 둘째 종료 요청이 기한을 미루지 않는다. */
SW_TEST_CASE( ServerDrainTest, SecondRequestDoesNotExtendTheDeadline )
{
    const MonotonicNanoseconds start = MonotonicNanoseconds{} + Duration::fromSeconds( 100 );
    const Duration             wait  = Duration::fromSeconds( 30 );
    ServerDrain                drain;
    (void)drain.begin( ShutdownCause::ServiceStop, wait, start );
    SW_EXPECT_TRUE( drain.begin( ShutdownCause::Terminate, wait, start + Duration::fromSeconds( 20 ) ) == Duration::zero() );
    SW_EXPECT_TRUE( drain.isFinished( start + wait, 1 ) );
}

/** @brief 사람 · 테스트 · OS 시한이 있는 종료는 접속이 남아도 곧바로 끝난다. */
SW_TEST_CASE( ServerDrainTest, OnlyOrchestratorStopsWait )
{
    constexpr ShutdownCause kImmediateArray[] = { ShutdownCause::None, ShutdownCause::Interrupt, ShutdownCause::Hangup, ShutdownCause::ConsoleClose, ShutdownCause::SystemShutdown,
                                                ShutdownCause::ConsoleCommand, ShutdownCause::TickLimit };
    const MonotonicNanoseconds start = MonotonicNanoseconds{} + Duration::fromSeconds( 100 );
    for ( const ShutdownCause cause : kImmediateArray )
    {
        ServerDrain drain;
        SW_EXPECT_TRUE( drain.begin( cause, Duration::fromSeconds( 30 ), start ) == Duration::zero() );
        SW_EXPECT_TRUE( drain.isFinished( start, 3 ) );
    }
    SW_EXPECT_TRUE( ServerDrain::shouldWaitFor( ShutdownCause::Terminate ) );
    SW_EXPECT_TRUE( ServerDrain::shouldWaitFor( ShutdownCause::ServiceStop ) );
}

SW_TEST_FILE_END()
