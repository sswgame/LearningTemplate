#include "pch.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestServicePeriodicJob )

/**
 * @brief [ServicePeriodicJobTest] 주기가 있으면 첫 틱에 한 번, 도는 중에는 다시 시작하지 않고, 주기가 지나거나 요청되면 다시 돈다
 */
SW_TEST_CASE( ServicePeriodicJobTest, StartsOnceThenOnPeriodOrRequest )
{
    using sw::UnixMilliseconds;
    sw::ServicePeriodicJob job;
    job.setPeriod( sw::Duration::fromMilliseconds( 1000 ) );

    SW_EXPECT_TRUE( job.tryStart( UnixMilliseconds{ 0 } ) );     // 처음은 주기가 지난 상태
    SW_EXPECT_FALSE( job.tryStart( UnixMilliseconds{ 5000 } ) ); // 도는 중
    job.finish();
    SW_EXPECT_FALSE( job.tryStart( UnixMilliseconds{ 999 } ) );
    SW_EXPECT_TRUE( job.tryStart( UnixMilliseconds{ 1000 } ) ); // 주기
    job.finish();
    job.request();
    SW_EXPECT_TRUE( job.tryStart( UnixMilliseconds{ 1001 } ) ); // 요청
    job.finish();
}

/**
 * @brief [ServicePeriodicJobTest] 벽시계가 한 주기보다 더 되돌아가면 되돌린 만큼 기다리지 않고 바로 돈다
 * @details 다음 시각을 벽시계로 재므로, 한 시간 되돌린 NTP 보정이 주기 작업(보존 쓸기 · 원격 설정 다시 읽기)을 한 시간 세웠다.
 */
SW_TEST_CASE( ServicePeriodicJobTest, ClockRewindDoesNotStallThePeriod )
{
    using sw::UnixMilliseconds;
    sw::ServicePeriodicJob job;
    job.setPeriod( sw::Duration::fromMilliseconds( 1000 ) );

    SW_REQUIRE_TRUE( job.tryStart( UnixMilliseconds{ 3600000 } ) ); // 다음은 3601000
    job.finish();
    SW_EXPECT_FALSE( job.tryStart( UnixMilliseconds{ 3600500 } ) ); // 주기 안
    SW_EXPECT_FALSE( job.tryStart( UnixMilliseconds{ 3600000 } ) ); // 한 주기 안의 되돌림은 그대로 기다린다
    SW_EXPECT_TRUE( job.tryStart( UnixMilliseconds{ 0 } ) );        // 한 시간 되돌렸다
    job.finish();
    SW_EXPECT_FALSE( job.tryStart( UnixMilliseconds{ 500 } ) ); // 되돌린 시계에서 다시 주기를 센다
    SW_EXPECT_TRUE( job.tryStart( UnixMilliseconds{ 1000 } ) );
    job.finish();

    // 다음 시각 칸 하나만 드는 키트 타이머가 쓰는 같은 판정
    const sw::Duration period = sw::Duration::fromMilliseconds( 1000 );
    SW_EXPECT_FALSE( sw::ServicePeriodicJob::isPeriodDue( UnixMilliseconds{ 500 }, UnixMilliseconds{ 1000 }, period ) );
    SW_EXPECT_TRUE( sw::ServicePeriodicJob::isPeriodDue( UnixMilliseconds{ 1000 }, UnixMilliseconds{ 1000 }, period ) );
    SW_EXPECT_FALSE( sw::ServicePeriodicJob::isPeriodDue( UnixMilliseconds{ 0 }, UnixMilliseconds{ 1000 }, period ) );        // 꼭 한 주기 남았다
    SW_EXPECT_TRUE( sw::ServicePeriodicJob::isPeriodDue( UnixMilliseconds{ -1 }, UnixMilliseconds{ 1000 }, period ) );        // 한 주기보다 더 되돌아갔다
}

/**
 * @brief [ServicePeriodicJobTest] 주기가 0 이면 요청으로만 돌고, 차지한 예약 회차는 한 번만 돌려준다
 */
SW_TEST_CASE( ServicePeriodicJobTest, ZeroPeriodRunsOnRequestAndHandsBackHeldRun )
{
    using sw::UnixMilliseconds;
    sw::ServicePeriodicJob job;

    SW_EXPECT_FALSE( job.tryStart( UnixMilliseconds{ 100000 } ) ); // 요청이 없다
    sw::ScheduledRun run;
    run._jobID    = "test.job";
    run._runToken = 7;
    job.holdRun( run );
    SW_EXPECT_TRUE( job.tryStart( UnixMilliseconds{ 100000 } ) );
    job.finish();
    sw::ScheduledRun taken;
    SW_REQUIRE_TRUE( job.takeHeldRun( taken ) );
    SW_EXPECT_EQUAL( uint64{ 7 }, taken._runToken );
    SW_EXPECT_FALSE( job.takeHeldRun( taken ) ); // 한 번만 돌려준다
}

SW_TEST_FILE_END()
