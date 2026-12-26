// DedicatedWorker — 받은 순서대로 한 스레드에서 처리하고, stop 은 받은 일을 버리지 않고 모두 넘긴 뒤 합류하며, 그 뒤의 submit 은 거절하는지.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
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

/**
 * @brief 일은 워커를 띄운 태그가 아니라 넣은 스레드의 할당 태그로 처리된다
 */
SW_TEST_CASE( DedicatedWorkerTest, ProcessesEachJobUnderItsSubmittersMemoryTag )
{
    using Worker = DedicatedWorker<int32>;
    vector<MemoryTag> listTag;
    Worker            worker;
    {
        const ScopedMemoryTag startTag{ MemoryTag::Shader };
        worker.start( ThreadTestAccess::getKey(), "TestWorker", SW_DELEGATE_LAMBDA( Worker::ProcessDelegate, [&listTag]( int32& job, bool bStopping )
        {
            (void)job;
            (void)bStopping;
            listTag.push_back( Memory::getCurrentMemoryTag() );
        } ) );
    }
    constexpr MemoryTag kArrTag[] = { MemoryTag::Texture, MemoryTag::Audio };
    for ( const MemoryTag tag : kArrTag )
    {
        const ScopedMemoryTag submitTag{ tag };
        int32                 job = 0;
        SW_EXPECT_TRUE( worker.submit( job ) );
    }
    worker.stop();

    SW_REQUIRE_EQUAL( SW_COUNT_OF( kArrTag ), listTag.size() );
    SW_EXPECT_TRUE( listTag[0] == kArrTag[0] );
    SW_EXPECT_TRUE( listTag[1] == kArrTag[1] );
}

SW_TEST_FILE_END()
