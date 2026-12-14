// DedicatedWorker — 받은 순서대로 한 스레드에서 처리하고, stop 은 받은 일을 버리지 않고 모두 넘긴 뒤 합류하며, 그 뒤의 submit 은 거절하는지.
#include "pch.h"

#include "Core/Task/DedicatedWorker.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestDedicatedWorker )

using namespace sw;

SW_TEST_CASE( DedicatedWorkerTest, ProcessesInOrderAndDrainsOnStop )
{
    using Worker = DedicatedWorker<int32>;
    vector<int32> listProcessed;
    Worker        worker;
    worker.start( ThreadTestAccess::getKey(), "TestWorker", SW_DELEGATE_LAMBDA( Worker::ProcessDelegate, [&listProcessed]( int32& job, bool bStopping )
    {
        (void)bStopping; // 정지 뒤에 꺼낸 일도 처리 함수에 온다 — 여기서는 모두 센다
        listProcessed.push_back( job );
    } ) );

    constexpr int32 kJobCount = 200;
    for ( int32 index = 0; index < kJobCount; ++index )
    {
        int32 job = index;
        SW_EXPECT_TRUE( worker.submit( job ) );
    }
    worker.stop(); // 합류한 뒤라 listProcessed 를 이 스레드가 읽어도 된다

    SW_REQUIRE_EQUAL( static_cast<size_t>( kJobCount ), listProcessed.size() );
    for ( int32 index = 0; index < kJobCount; ++index )
    {
        SW_EXPECT_EQUAL( index, listProcessed[static_cast<size_t>( index )] );
    }
    SW_EXPECT_EQUAL( 0u, worker.getQueuedCount() );

    int32 lateJob = 7;
    SW_EXPECT_FALSE( worker.submit( lateJob ) );
    worker.stop(); // 두 번 불러도 된다
}

SW_TEST_CASE( DedicatedWorkerTest, RejectedJobKeepsValue )
{
    // 거절된 일은 옮겨지지 않아 부르는 쪽이 그대로 실패 처리에 쓴다(시작 전 워커는 받지 않는다).
    DedicatedWorker<string> worker;
    string                  job{ "a job long enough to live outside the small buffer" };
    SW_EXPECT_FALSE( worker.submit( job ) );
    SW_EXPECT_EQUAL( string( "a job long enough to live outside the small buffer" ), job );
}

SW_TEST_FILE_END()
