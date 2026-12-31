// GPUSceneSlotBufferTest — 칸 순 인스턴스 버퍼의 CPU 사본: 바뀐 칸 구간만 비교해 올리고, 배치 번호가 그대로인 재구성은 올리지 않으며, 빠진 칸은 구멍 · 다시 쓴 칸은 차례로 가른다(nogpu).
#include "pch.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestInstance.h"

SW_TEST_FILE_BEGIN( TestGPUSceneSlotBuffer )

using namespace sw;

namespace
{
    struct SlotBufferTestUtil
    {
        /** @brief x 축 @p x 에 놓인 인스턴스입니다(칸 차례 @p serial). */
        static GPUInstance makeInstance( float32 x, uint32 serial = 1u )
        {
            GPUInstance instance   = test::GPUTestInstance::makeAt( x );
            instance._slotSerial   = serial;
            instance._boundsRadius = 1.0f;
            return instance;
        }

        /** @brief 칸 s 의 인스턴스가 x = s 인 칸 순 배열입니다(@p holeSlot 칸은 구멍). */
        static vector<GPUInstance> makeSlots( uint32 slotCount, uint32 holeSlot = constant::InvalidIndex::kUint32 )
        {
            vector<GPUInstance> listSlot;
            for ( uint32 slot = 0; slot < slotCount; ++slot )
            {
                listSlot.push_back( slot == holeSlot ? GPUSceneSlotBuffer::makeHole() : makeInstance( static_cast<float32>( slot ) ) );
            }
            return listSlot;
        }

        /** @brief 바뀐 칸 구간을 모으고 올렸다고 기록합니다. */
        static bool takeRuns( GPUSceneSlotBuffer& buffer, vector<GPUInstanceDirtyRange>& outListRun )
        {
            const bool bScatter = buffer.getDirtySlots().collectRuns( outListRun );
            buffer.getDirtySlots().clear();
            return bScatter;
        }
    };
} // namespace

/**
 * @brief [GPUSceneSlotBufferTest] 처음은 전체를 올리고, 그 뒤 한 인스턴스가 움직이면 그 칸 하나만 올린다
 * @details 빌더가 준 바뀐 칸 구간만 본다 — 구간 밖의 칸은 비교하지 않는다.
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, MovedInstanceUploadsOnlyItsSlot )
{
    using Util = SlotBufferTestUtil;
    GPUSceneSlotBuffer            buffer;
    vector<GPUInstance>           listSlot = Util::makeSlots( 4u, 3u );
    vector<GPUInstanceDirtyRange> listRun;
    buffer.apply( listSlot, {}, true );
    SW_EXPECT_FALSE( Util::takeRuns( buffer, listRun ) ); // 처음 — 전체
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( buffer.getSlots().size() ) );
    SW_EXPECT_NEAR( 2.0f, buffer.getSlots()[2]._world._41, 0.0f );
    SW_EXPECT_EQUAL( GPUSceneSlotBuffer::kHoleBatchIndex, buffer.getSlots()[3]._meshBatchIndex );

    listSlot[0]._world._41 = 10.0f;
    buffer.apply( listSlot, {
                                GPUInstanceDirtyRange{ 0u, 1u }
    },
                  false );
    SW_REQUIRE_TRUE( Util::takeRuns( buffer, listRun ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRun.size() );
    SW_EXPECT_EQUAL( 0u, listRun[0]._start );
    SW_EXPECT_EQUAL( 1u, listRun[0]._count );
    SW_EXPECT_NEAR( 10.0f, buffer.getSlots()[0]._world._41, 0.0f );
}

/**
 * @brief [GPUSceneSlotBufferTest] 병렬로 나뉘는 칸 수에서 겹치는 구간을 받아도 구간 안의 바뀐 칸만 받고, 바뀐 칸 목록은 칸 차례다
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, ParallelSizedOverlappingRangesTakeOnlyChangedSlotsInRanges )
{
    using Util = SlotBufferTestUtil;
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 ); // 워커가 없으면 직렬끼리 견주게 된다
    constexpr uint32    kSlotCount = 40000u; // 구간을 합치면 블록 393 개. 나눌지는 비용 재기가 정한다
    GPUSceneSlotBuffer  buffer;
    vector<GPUInstance> listSlot = Util::makeSlots( kSlotCount );
    vector<uint32>      listChanged;
    buffer.apply( listSlot, {}, true );
    buffer.takeChangedSlots( listChanged );
    buffer.getDirtySlots().clear();

    for ( uint32 slot = 0; slot < kSlotCount; slot += 2u )
    {
        listSlot[slot]._world._41 += 1.0f;
    }
    // 차례가 섞였고 겹치며 끝이 칸 수를 넘는다.
    buffer.apply( listSlot, {
                                GPUInstanceDirtyRange{ 30000u, 20000u },
                                GPUInstanceDirtyRange{ 0u, 15000u },
                                GPUInstanceDirtyRange{ 100u, 50u },
                                GPUInstanceDirtyRange{ 14990u, 100u }
    },
                  false );
    buffer.takeChangedSlots( listChanged );

    vector<uint32> listExpected;
    for ( uint32 slot = 0; slot < kSlotCount; slot += 2u )
    {
        if ( slot < 15090u || slot >= 30000u )
            listExpected.push_back( slot );
    }
    SW_REQUIRE_EQUAL( listExpected.size(), listChanged.size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( listExpected.data(), listChanged.data(), listExpected.size() * sizeof( uint32 ) ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( listExpected.size() ), buffer.getDirtySlots().getCount() );
    SW_EXPECT_NEAR( 3.0f, buffer.getSlots()[2]._world._41, 0.0f );
    SW_EXPECT_NEAR( 20000.0f, buffer.getSlots()[20000]._world._41, 0.0f ); // 구간 밖은 지난 값
}

/**
 * @brief [GPUSceneSlotBufferTest] 전체로 받아도 내용이 같은 칸은 올리지 않고, 빠진 칸은 구멍으로 그 칸만 올린다
 * @details 배치를 다시 나눠도 배치 번호가 그대로인 칸은 그대로다 — 빌더가 "전체" 로 보내도 비교가 가른다.
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, SameContentUploadsNothingAndRemovedSlotBecomesHole )
{
    using Util = SlotBufferTestUtil;
    GPUSceneSlotBuffer            buffer;
    vector<GPUInstanceDirtyRange> listRun;
    buffer.apply( Util::makeSlots( 3u ), {}, true );
    (void)Util::takeRuns( buffer, listRun );

    buffer.apply( Util::makeSlots( 3u ), {}, true );
    SW_REQUIRE_TRUE( Util::takeRuns( buffer, listRun ) );
    SW_EXPECT_TRUE( listRun.empty() );

    buffer.apply( Util::makeSlots( 3u, 1u ), {
                                                 GPUInstanceDirtyRange{ 1u, 1u }
    },
                  false ); // 칸 1 이 빠졌다
    SW_REQUIRE_TRUE( Util::takeRuns( buffer, listRun ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRun.size() );
    SW_EXPECT_EQUAL( 1u, listRun[0]._start );
    SW_EXPECT_EQUAL( 1u, listRun[0]._count );
    SW_EXPECT_EQUAL( GPUSceneSlotBuffer::kHoleBatchIndex, buffer.getSlots()[1]._meshBatchIndex );
}

/**
 * @brief [GPUSceneSlotBufferTest] 칸이 늘면 구간에 없어도 새 칸을 받아 올리고, 올리지 못한 변경은 다음 업로드까지 쌓인다
 * @details 업로드를 건너뛴 프레임(빈 장면 · 장치 없음)의 변경을 잃으면 GPU 의 칸이 낡은 채로 남는다.
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, GrownSlotsAndSkippedUploadsAccumulate )
{
    using Util = SlotBufferTestUtil;
    GPUSceneSlotBuffer            buffer;
    vector<GPUInstanceDirtyRange> listRun;
    buffer.apply( Util::makeSlots( 2u ), {}, true );
    (void)Util::takeRuns( buffer, listRun );

    vector<GPUInstance> listSlot = Util::makeSlots( 4u );
    listSlot[0]._world._41       = 5.0f;
    buffer.apply( listSlot, {
                                GPUInstanceDirtyRange{ 0u, 1u }
    },
                  false ); // 올리지 않는다
    listSlot[1]._world._41 = 6.0f;
    buffer.apply( listSlot, {
                                GPUInstanceDirtyRange{ 1u, 1u }
    },
                  false );
    SW_REQUIRE_TRUE( Util::takeRuns( buffer, listRun ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRun.size() );
    SW_EXPECT_EQUAL( 0u, listRun[0]._start );
    SW_EXPECT_EQUAL( 4u, listRun[0]._count ); // 칸 0 · 1(쌓인 변경) + 칸 2 · 3(새 칸)
    SW_EXPECT_NEAR( 3.0f, buffer.getSlots()[3]._world._41, 0.0f );
}

/**
 * @brief [GPUSceneSlotBufferTest] 칸을 묶어 적어도 하나씩 적은 것과 같다 — 되풀이된 칸 · 이미 적힌 칸은 한 번이고, 비운 뒤에는 다시 적힌다
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, MarkAllCountsEverySlotOnce )
{
    GPUSceneDirtySlots            dirty;
    vector<GPUInstanceDirtyRange> listRun;
    dirty.resize( 8u );
    dirty.clear(); // 처음의 "전체" 표시를 내린다
    dirty.mark( 2u );
    const vector<uint32> listSlot{ 5u, 2u, 3u, 5u };
    dirty.markAll( listSlot );
    dirty.markAll( span<const uint32>{} );
    SW_EXPECT_EQUAL( 3u, dirty.getCount() );
    SW_REQUIRE_TRUE( dirty.collectRuns( listRun ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRun.size() );
    SW_EXPECT_EQUAL( 2u, listRun[0]._start );
    SW_EXPECT_EQUAL( 2u, listRun[0]._count );
    SW_EXPECT_EQUAL( 5u, listRun[1]._start );
    SW_EXPECT_EQUAL( 1u, listRun[1]._count );

    dirty.clear();
    dirty.markAll( listSlot );
    SW_EXPECT_EQUAL( 3u, dirty.getCount() );
}

/**
 * @brief [GPUSceneSlotBufferTest] 바뀐 칸이 많든 적든 뒤섞인 차례로 적은 칸을 오름차순 구간으로 낸다
 * @details 많으면 표시를 훑고 적으면 정렬한다. 변이: 훑기가 끝 칸을 빠뜨리거나, 적을 때 정렬을 빼면 구간이 갈린다.
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, CollectRunsAscendsForDenseAndSparseSlots )
{
    constexpr uint32 kSlotCount = 1000u;
    for ( const uint32 step : { 3u, 100u } )
    {
        // step 칸마다 두 칸(끝 두 칸 포함)을 뒤에서부터 적는다.
        GPUSceneDirtySlots dirty;
        dirty.resize( kSlotCount );
        dirty.clear();
        vector<uint32> listSlot;
        uint32         expectedCount = 0;
        for ( uint32 end = kSlotCount; end >= step; end -= step )
        {
            listSlot.push_back( end - 1u );
            listSlot.push_back( end - 2u );
            ++expectedCount;
        }
        dirty.markAll( listSlot );

        vector<GPUInstanceDirtyRange> listRun;
        SW_REQUIRE_TRUE( dirty.collectRuns( listRun ) );
        SW_REQUIRE_EQUAL( static_cast<size_t>( expectedCount ), listRun.size() );
        uint32 mismatchCount = 0;
        for ( uint32 index = 0; index < expectedCount; ++index )
        {
            const uint32 expectedStart = kSlotCount - ( expectedCount - 1u - index ) * step - 2u;
            mismatchCount += listRun[index]._start != expectedStart || listRun[index]._count != 2u ? 1u : 0u;
        }
        SW_EXPECT_EQUAL( 0u, mismatchCount );

        dirty.clear();
        SW_REQUIRE_TRUE( dirty.collectRuns( listRun ) );
        SW_EXPECT_TRUE( listRun.empty() );
    }
}

/**
 * @brief [GPUSceneSlotBufferTest] 같은 칸을 다른 물체가 같은 내용으로 받아도(차례만 다르다) 그 칸을 다시 올린다
 * @details 칸 번호에 묶인 GPU 상태(인스턴스 LOD 전환 — gpu_cull.hlsl 이 상태에 차례를 함께 적는다)가 다시 시작하려면 GPU 의 차례가 바뀌어야 한다.
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, ReusedSlotWithNewSerialIsReuploaded )
{
    using Util = SlotBufferTestUtil;
    GPUSceneSlotBuffer            buffer;
    vector<GPUInstanceDirtyRange> listRun;
    vector<GPUInstance>           listSlot{ Util::makeInstance( 0.0f, 1u ), Util::makeInstance( 1.0f, 1u ) };
    buffer.apply( listSlot, {}, true );
    (void)Util::takeRuns( buffer, listRun );

    listSlot[1] = Util::makeInstance( 1.0f, 2u ); // 같은 자리 · 같은 내용, 다른 차례
    buffer.apply( listSlot, {
                                GPUInstanceDirtyRange{ 1u, 1u }
    },
                  false );
    SW_REQUIRE_TRUE( Util::takeRuns( buffer, listRun ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRun.size() );
    SW_EXPECT_EQUAL( 1u, listRun[0]._start );
    SW_EXPECT_EQUAL( 2u, buffer.getSlots()[1]._slotSerial );
}

/**
 * @brief [GPUSceneSlotBufferTest] 미리 찬 구간 목록에 칸 0 을 붙이면 새 구간이 되고, 끝 구간에 맞닿은 칸만 그 구간을 늘린다
 * @details 빌더의 더티 갱신이 "직전 칸 = -1" 로 이어짐을 판정해, 구성원 고치기가 채운 목록 뒤의 칸 0 변경을 끝 구간에 잘못 셈해 빠뜨렸다.
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, AppendSlotJudgesContinuityByLastRunEnd )
{
    vector<GPUInstanceDirtyRange> listRun{ GPUInstanceDirtyRange{ 5u, 1u } };
    SW_REQUIRE_TRUE( GPUInstanceDirtyRange::appendSlot( listRun, 0u, 16u ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRun.size() );
    SW_EXPECT_EQUAL( 1u, listRun[0]._count );
    SW_EXPECT_EQUAL( 0u, listRun[1]._start );
    SW_EXPECT_EQUAL( 1u, listRun[1]._count );

    SW_REQUIRE_TRUE( GPUInstanceDirtyRange::appendSlot( listRun, 1u, 16u ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRun.size() );
    SW_EXPECT_EQUAL( 2u, listRun[1]._count );

    SW_EXPECT_FALSE( GPUInstanceDirtyRange::appendSlot( listRun, 9u, 2u ) ); // 새 구간이 필요한데 상한이다
    SW_EXPECT_EQUAL( size_t( 2 ), listRun.size() );
}

/**
 * @brief [GPUSceneSlotBufferTest] 칸을 묶어 붙이면 하나씩 붙인 것과 구간 · 상한 판정이 같고, 섞인 차례로 나눠 적은 바뀐 칸도 오름차순 구간으로 모인다
 * @details 변이: 묶음의 첫 칸을 끝 구간에 잇지 않으면 구간 수가 갈리고, `collectRuns` 가 정렬을 건너뛰면 나눠 적은 칸이 구간 셋이 된다.
 */
SW_TEST_CASE( GPUSceneSlotBufferTest, AppendSlotsMatchesAppendingOneByOne )
{
    const vector<uint32> listSlot{ 6u, 7u, 7u, 9u, 10u, 11u, 0u, 1u };
    for ( const uint32 maxRunCount : { 16u, 3u } )
    {
        vector<GPUInstanceDirtyRange> listOneByOne{ GPUInstanceDirtyRange{ 5u, 1u } };
        vector<GPUInstanceDirtyRange> listBatched = listOneByOne;
        bool                          bExpected   = true;
        for ( const uint32 slot : listSlot )
        {
            bExpected = bExpected && GPUInstanceDirtyRange::appendSlot( listOneByOne, slot, maxRunCount );
        }
        const bool bBatched = GPUInstanceDirtyRange::appendSlots( listBatched, listSlot, maxRunCount );
        SW_EXPECT_TRUE( bBatched == bExpected );
        SW_REQUIRE_EQUAL( listOneByOne.size(), listBatched.size() );
        SW_EXPECT_EQUAL( 0, Memory::compare( listOneByOne.data(), listBatched.data(), listBatched.size() * sizeof( GPUInstanceDirtyRange ) ) );
    }

    GPUSceneDirtySlots            dirty;
    vector<GPUInstanceDirtyRange> listRun;
    dirty.resize( 8u );
    dirty.clear();
    dirty.markAll( vector<uint32>{ 4u, 5u } );
    dirty.markAll( vector<uint32>{ 2u, 3u, 7u } );
    SW_REQUIRE_TRUE( dirty.collectRuns( listRun ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRun.size() );
    SW_EXPECT_EQUAL( 2u, listRun[0]._start );
    SW_EXPECT_EQUAL( 4u, listRun[0]._count );
    SW_EXPECT_EQUAL( 7u, listRun[1]._start );
}

SW_TEST_FILE_END()
