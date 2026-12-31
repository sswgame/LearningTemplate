// FrameJobTest — 주인이 프레임 안에서 워커에 넘기고 뒤에서 기다리는 일. 작업 풀이 있든 없든 계약이 같다.
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Delegate/Delegate.h"

#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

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

/** @brief [FrameJobTest] 백그라운드로 넘긴 일도 `finish` 가 한 번 내주고, 넘긴 것이 없거나 합류한 뒤에는 `isDone` 이다 */
SW_TEST_CASE( FrameJobTest, BackgroundLaunchFinishesOnce )
{
    SnapshotFrameJob<uint32, uint32> job{ "TestBackgroundFrameJob", []( const uint32& input, uint32& outOutput )
    { outOutput = input * 2; } };
    SW_EXPECT_TRUE( job.isDone() );
    job.launchBackground( []( uint32& outInput, uint32& )
    {
        outInput = 21;
        return true;
    } );
    const uint32* const pOutput = job.finish(); // 끝나지 않았으면 기다린다
    SW_REQUIRE_NOT_NULL( pOutput );
    SW_EXPECT_EQUAL( 42u, *pOutput );
    SW_EXPECT_TRUE( job.isDone() );
    SW_EXPECT_TRUE( job.finish() == nullptr );
}

/** @brief [FrameJobTest] `SnapshotFrameJob` 은 채운 입력으로 본문을 돌리고 출력은 합류해야 내준다. 입력은 다음 넘김까지 남고, 채우기가 false 면 넘기지 않는다 */
SW_TEST_CASE( FrameJobTest, SnapshotJobKeepsInputAndReturnsOutputOnce )
{
    SnapshotFrameJob<uint32, uint32> job{ "TestSnapshotFrameJob", []( const uint32& input, uint32& outOutput )
    { outOutput += input; } };
    SW_EXPECT_TRUE( job.finish() == nullptr );

    job.launch( []( uint32& inoutInput, uint32& )
    {
        inoutInput = 3;
        return true;
    } );
    SW_EXPECT_EQUAL( 3u, job.getInput() );
    const uint32* pOutput = job.finish();
    SW_REQUIRE_NOT_NULL( pOutput );
    SW_EXPECT_EQUAL( 3u, *pOutput );
    SW_EXPECT_TRUE( job.finish() == nullptr );

    job.launch( []( uint32& inoutInput, uint32& )
    {
        inoutInput += 1; // 앞 입력에 이어 고친다
        return true;
    } );
    pOutput = job.finish();
    SW_REQUIRE_NOT_NULL( pOutput );
    SW_EXPECT_EQUAL( 7u, *pOutput );

    job.launch( []( uint32&, uint32& )
    { return false; } );
    SW_EXPECT_FALSE( job.getFrameJob()->isPending() );

    job.reset();
    SW_EXPECT_EQUAL( 0u, job.getInput() );
}

SW_TEST_FILE_END()
