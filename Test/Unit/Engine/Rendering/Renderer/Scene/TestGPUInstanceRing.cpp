// GPUInstanceRingTest — 인스턴스 배열 링의 따라잡기: 사이 발행에서 배열이 줄었다 다시 늘면, 늘어난 칸이 구간에 없어도 그 뒤를 발행본에 맞춘다(nogpu).
#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Rendering/Renderer/Scene/GPUInstanceRing.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestInstance.h"

SW_TEST_FILE_BEGIN( TestGPUInstanceRing )

using namespace sw;

/**
 * @brief [GPUInstanceRingTest] 길이 5 로 발행된 슬롯을 길이 3 · 5 발행 뒤에 다시 쓰면, 구간에 없는 꼬리 [3, 5) 도 마지막 발행본과 같다
 * @details 칸 순 배열은 칸이 끝에 붙어 길이가 바뀐다 — 예전에는 길이가 다르면 통째로 복사했고, 길이만 같으면 구간만 복사해 줄었다 는 사이의 꼬리를 낡은 채로 두었다.
 */
SW_TEST_CASE( GPUInstanceRingTest, ShrinkThenGrowCatchesUpTheTail )
{
    GPUInstanceRing ring;

    // 발행 1 — 슬롯 A, 길이 5. 손잡이를 쥐어 다음 두 발행이 다른 슬롯을 고르게 한다.
    vector<GPUInstance>& listFirst = ring.allocateWriteSlot();
    for ( uint32 slot = 0; slot < 5u; ++slot )
    {
        listFirst.push_back( test::GPUTestInstance::makeAt( static_cast<float32>( slot ) ) );
    }
    shared_ptr<const vector<GPUInstance>> pFirst = ring.publish( true, {} );

    // 발행 2 — 슬롯 B, 길이 3(바뀐 구간 없음).
    ring.syncWriteFromPublished();
    ring.allocateWriteSlot().resize( 3u );
    (void)ring.publish( false, {} );

    // 발행 3 — 슬롯 C, 길이 5. 늘어난 칸은 구간에 싣지 않는다(빌더가 끝에 붙인 구멍 칸처럼).
    ring.syncWriteFromPublished();
    vector<GPUInstance>& listThird = ring.allocateWriteSlot();
    listThird.push_back( test::GPUTestInstance::makeAt( 30.0f ) );
    listThird.push_back( test::GPUTestInstance::makeAt( 40.0f ) );
    (void)ring.publish( false, {} );

    // 슬롯 A 를 놓고 다시 쓴다 — A 는 길이 5 였지만 [3, 5) 는 낡았다.
    pFirst.reset();
    ring.syncWriteFromPublished();
    const vector<GPUInstance>& listCaughtUp   = ring.allocateWriteSlot();
    const vector<GPUInstance>* pListPublished = ring.getPublished();
    SW_REQUIRE_TRUE( pListPublished != nullptr );
    SW_REQUIRE_EQUAL( pListPublished->size(), listCaughtUp.size() );
    SW_EXPECT_NEAR( 30.0f, listCaughtUp[3]._world._41, 0.0f );
    SW_EXPECT_NEAR( 40.0f, listCaughtUp[4]._world._41, 0.0f );
    SW_EXPECT_EQUAL( 0, Memory::compare( listCaughtUp.data(), pListPublished->data(), listCaughtUp.size() * sizeof( GPUInstance ) ) );
}

/**
 * @brief [GPUInstanceRingTest] 길이가 그대로면 바뀐 구간만 맞춘다(구간 밖은 슬롯의 옛 내용이 이미 같다)
 */
SW_TEST_CASE( GPUInstanceRingTest, SameLengthCopiesOnlyDirtyRuns )
{
    GPUInstanceRing ring;

    vector<GPUInstance>& listFirst = ring.allocateWriteSlot();
    for ( uint32 slot = 0; slot < 4u; ++slot )
    {
        listFirst.push_back( test::GPUTestInstance::makeAt( static_cast<float32>( slot ) ) );
    }
    (void)ring.publish( true, {} );

    // 발행 2 — 새 슬롯(통째로 맞춘 뒤) 칸 2 만 바꾼다.
    ring.syncWriteFromPublished();
    ring.allocateWriteSlot()[2] = test::GPUTestInstance::makeAt( 20.0f );
    (void)ring.publish( false, {
                                   GPUInstanceDirtyRange{ 2u, 1u }
    } );

    // 발행 1 의 슬롯이 다시 골라진다 — 칸 2 만 따라잡으면 발행본과 같다.
    ring.syncWriteFromPublished();
    const vector<GPUInstance>& listCaughtUp = ring.allocateWriteSlot();
    SW_REQUIRE_EQUAL( size_t( 4 ), listCaughtUp.size() );
    SW_EXPECT_NEAR( 20.0f, listCaughtUp[2]._world._41, 0.0f );
    SW_EXPECT_NEAR( 1.0f, listCaughtUp[1]._world._41, 0.0f );
}

/**
 * @brief [GPUInstanceRingTest] 나눠 복사하는 크기(수천 칸)에서도 통째 · 구간 · 꼬리 따라잡기 결과가 발행본과 바이트까지 같다
 * @details 길이와 구간의 시작 · 끝이 복사 블록 경계에 맞지 않게 둔다.
 */
SW_TEST_CASE( GPUInstanceRingTest, LargeCopiesMatchThePublishedArray )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 블록을 나누지 않고 그 자리에서 복사해, 블록 계산이 틀려도 통과한다
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 );

    GPUInstanceRing ring;

    vector<GPUInstance>& listFirst = ring.allocateWriteSlot();
    for ( uint32 slot = 0; slot < 5000u; ++slot )
    {
        listFirst.push_back( test::GPUTestInstance::makeAt( static_cast<float32>( slot ) ) );
    }
    shared_ptr<const vector<GPUInstance>> pFirst = ring.publish( true, {} );

    // 발행 2 — 새 슬롯이라 통째 복사. 구간 [1000, 3500) 을 바꾼다.
    ring.syncWriteFromPublished();
    vector<GPUInstance>& listSecond = ring.allocateWriteSlot();
    SW_REQUIRE_EQUAL( pFirst->size(), listSecond.size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( listSecond.data(), pFirst->data(), listSecond.size() * sizeof( GPUInstance ) ) );
    for ( uint32 slot = 1000u; slot < 3500u; ++slot )
    {
        listSecond[slot] = test::GPUTestInstance::makeAt( static_cast<float32>( slot + 10000u ) );
    }
    (void)ring.publish( false, {
                                   GPUInstanceDirtyRange{ 1000u, 2500u }
    } );

    // 발행 3 — 꼬리를 2000 칸 붙인다.
    ring.syncWriteFromPublished();
    vector<GPUInstance>& listThird = ring.allocateWriteSlot();
    for ( uint32 slot = 5000u; slot < 7000u; ++slot )
    {
        listThird.push_back( test::GPUTestInstance::makeAt( static_cast<float32>( slot ) ) );
    }
    (void)ring.publish( false, {} );

    // 발행 1 의 슬롯 — 구간과 꼬리를 따라잡는다.
    pFirst.reset();
    ring.syncWriteFromPublished();
    const vector<GPUInstance>& listCaughtUp   = ring.allocateWriteSlot();
    const vector<GPUInstance>* pListPublished = ring.getPublished();
    SW_REQUIRE_TRUE( pListPublished != nullptr );
    SW_REQUIRE_EQUAL( pListPublished->size(), listCaughtUp.size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( listCaughtUp.data(), pListPublished->data(), listCaughtUp.size() * sizeof( GPUInstance ) ) );
}

/** @brief [GPUInstanceRingTest] 슬롯과 발행 이력이 다 찬 뒤의 발행은 할당하지 않는다(이력 줄의 구간 배열을 되쓴다) */
SW_TEST_CASE( GPUInstanceRingTest, SettledPublishDoesNotAllocate )
{
    GPUInstanceRing ring;
    ring.allocateWriteSlot().push_back( test::GPUTestInstance::makeAt( 0.0f ) );
    (void)ring.publish( true, {} );
    const vector<GPUInstanceDirtyRange> listDirty{
        GPUInstanceDirtyRange{ 0u, 1u }
    };
    uint64 allocationCount = 0;
    for ( uint32 round = 0; round < 64u; ++round )
    {
        const test::ScopedAllocationCount allocations;
        ring.syncWriteFromPublished();
        ring.allocateWriteSlot()[0] = test::GPUTestInstance::makeAt( static_cast<float32>( round ) );
        (void)ring.publish( false, listDirty );
        if ( round >= 32u ) // 앞 반은 슬롯 · 이력을 채운다
            allocationCount += allocations.getCount();
    }
    SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount );
}

/** @brief [GPUInstanceRingTest] 렌더 큐가 모든 슬롯을 쥐면 상한에서 더 자라지 않고 `canAllocateWriteSlot` 가 false 다. 하나를 놓으면 다시 잡힌다 */
SW_TEST_CASE( GPUInstanceRingTest, FullRingAppliesBackpressure )
{
    GPUInstanceRing                                    ring;
    vector<shared_ptr<const vector<GPUInstance>>> listHeld;
    for ( size_t slot = 0; slot < GPUInstanceRing::kMaxSlotCount; ++slot )
    {
        SW_EXPECT_TRUE( ring.canAllocateWriteSlot() );
        ring.allocateWriteSlot().push_back( test::GPUTestInstance::makeAt( static_cast<float32>( slot ) ) );
        listHeld.push_back( ring.publish( true, vector<GPUInstanceDirtyRange>{} ) ); // 렌더 큐의 패킷이 쥔 발행본
    }
    SW_EXPECT_FALSE( ring.canAllocateWriteSlot() );
    listHeld.erase( listHeld.begin() ); // 가장 오래된 패킷을 렌더 스레드가 놓는다
    SW_EXPECT_TRUE( ring.canAllocateWriteSlot() );
}

SW_TEST_FILE_END()
