// FrameJobTest — 주인이 프레임 안에서 워커에 넘기고 뒤에서 기다리는 일. 작업 풀이 있든 없든 계약이 같다.
#include "pch.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Delegate/Delegate.h"

#include "Engine/Base/FrameJob.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameJob )

using namespace sw;

/** @brief [FrameJobTest] 기다리기 전에 여러 번 넘길 수 있고, `finish` 는 넘긴 묶음마다 한 번만 true 다 */
SW_TEST_CASE( FrameJobTest, FinishReportsEachLaunchedBatchOnce )
{
    atomic<uint32> runCount{ 0 };
    const auto     body         = [&runCount]()
    { runCount.fetch_add( 1, std::memory_order_relaxed ); };
    const auto     parallelBody = [&runCount]( uint32 begin, uint32 end )
    { runCount.fetch_add( end - begin, std::memory_order_relaxed ); };
    FrameJob       job{ "TestFrameJob" };
    SW_EXPECT_FALSE( job.isPending() );
    SW_EXPECT_FALSE( job.finish() );

    job.launch( SW_DELEGATE_LAMBDA( Delegate<void()>, body ) );
    job.launchParallel( 64, SW_DELEGATE_LAMBDA( Delegate<void( uint32, uint32 )>, parallelBody ) );
    SW_EXPECT_TRUE( job.isPending() );
    job.wait();
    SW_EXPECT_EQUAL( 65u, runCount.load( std::memory_order_relaxed ) );
    SW_EXPECT_TRUE( job.isPending() ); // 기다림은 결과를 남긴다
    SW_EXPECT_TRUE( job.finish() );
    SW_EXPECT_FALSE( job.finish() );
    SW_EXPECT_FALSE( job.isPending() );
}

SW_TEST_FILE_END()
