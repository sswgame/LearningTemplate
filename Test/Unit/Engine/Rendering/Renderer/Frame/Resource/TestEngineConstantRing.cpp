/**
 * @file TestEngineConstantRing.cpp
 * @brief 뷰 · 프레임마다 한 번 올리는 상수 버퍼(ViewCB · FrameCB)의 슬롯 표(`SharedConstantBufferTable`)입니다 — 뷰마다 제 슬롯을 받고, 한 뷰의 패스들은 슬롯 하나를 나눠 쓰는가.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantRing.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEngineConstantRing )

using namespace sw;

namespace
{
    /** @struct EngineConstantRingTestAccess @brief `EngineConstantRing` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EngineConstantRingTestAccess
    {
        static constexpr const utf8* kArrFrameSlotsField = "_arrFrameSlots";
        static constexpr const utf8* kCurrentFrameSlotsField = "_currentFrameSlots";
        static constexpr const utf8* kEnsureCapacity = "ensureCapacity";

        static uint32 getSlotCount( const EngineConstantRing& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<array<EngineConstantRing::FrameSlots, constant::render::kMaxFrameCountInFlight>>( self, kArrFrameSlotsField )[test::ReflectedFieldRead::read<uint32>( self, kCurrentFrameSlotsField )]._listSlot.size() ); }
        static void   ensureCapacity( EngineConstantRing& self, IRHIDevice* pDevice, uint32 needed ) { test::ReflectedMethod<void( IRHIDevice*, uint32 )>::call( self, kEnsureCapacity, pDevice, needed ); }
    };

    struct EngineConstantRingTestUtil
    {
        /** @brief 슬롯을 잡았다고 치는 만들기입니다. 부를 때마다 @p inoutNext 번 슬롯을 내고 @p inoutMakeCount 를 셉니다. */
        static SharedConstantBufferTable::Entry find( SharedConstantBufferTable& table, uint64 layoutHash, uint32& inoutNext, uint32& inoutMakeCount )
        {
            return table.getOrCreate( layoutHash, [&]()
            {
                ++inoutMakeCount;
                SharedConstantBufferTable::Entry made{};
                made._index = RHIBufferSRVIndex{ inoutNext++ };
                return made;
            } );
        }
    };
} // namespace

/**
 * @brief [EngineConstantRingTest] 뷰가 둘인 프레임(CCTV 렌더 텍스처 뒤 주 시점): 두 뷰는 서로 다른 ViewCB 슬롯을 받고, 한 뷰 안의 패스들은 같은 슬롯을 다시 쓴다. FrameCB 는 프레임 내내 하나다
 * @details 뷰마다 제 표를 가진다(`FrameGraphExecutor::ViewRecord` — 뷰들을 워커가 동시에 기록한다). 표가 칸을 남기지 않으면 패스마다 슬롯을 새로 잡아 첫 단언이 진다.
 */
SW_TEST_CASE( EngineConstantRingTest, EachViewGetsItsOwnViewConstantBuffer )
{
    using Util                      = EngineConstantRingTestUtil;
    constexpr uint64   kViewLayout  = 0x1234u;
    constexpr uint64   kFrameLayout = 0x5678u;
    EngineConstantRing ring;
    ring.beginFrame();
    uint32 next      = 10;
    uint32 makeCount = 0;

    // CCTV 뷰 — 패스 셋이 ViewCB 를 찾는다
    SharedConstantBufferTable              extraViewTable;
    const SharedConstantBufferTable::Entry extraViewFirst  = Util::find( extraViewTable, kViewLayout, next, makeCount );
    const SharedConstantBufferTable::Entry extraViewSecond = Util::find( extraViewTable, kViewLayout, next, makeCount );
    const SharedConstantBufferTable::Entry extraViewThird  = Util::find( extraViewTable, kViewLayout, next, makeCount );
    SW_EXPECT_EQUAL( 1u, makeCount );
    SW_EXPECT_TRUE( extraViewFirst._index == extraViewSecond._index && extraViewSecond._index == extraViewThird._index );
    const SharedConstantBufferTable::Entry frameInExtraView = Util::find( ring.getFrameTable(), kFrameLayout, next, makeCount );

    // 주 시점 — 같은 배치라도 제 ViewCB 를 새로 올린다. FrameCB 는 그대로다
    SharedConstantBufferTable              mainViewTable;
    const uint32                           makeCountBeforeMain = makeCount;
    const SharedConstantBufferTable::Entry mainView            = Util::find( mainViewTable, kViewLayout, next, makeCount );
    SW_EXPECT_EQUAL( makeCountBeforeMain + 1u, makeCount );
    SW_EXPECT_TRUE( mainView._index != extraViewFirst._index );
    const SharedConstantBufferTable::Entry frameInMain = Util::find( ring.getFrameTable(), kFrameLayout, next, makeCount );
    SW_EXPECT_EQUAL( makeCountBeforeMain + 1u, makeCount );
    SW_EXPECT_TRUE( frameInMain._index == frameInExtraView._index );

    // 기록 상태를 다음 뷰가 다시 쓰면(`beginViewRecord`) 표를 비운다 — 패스 문맥이 기억한 앞 뷰의 슬롯은 무효다
    const uint32 extraViewGeneration = extraViewTable.getGeneration();
    extraViewTable.reset();
    SW_EXPECT_TRUE( extraViewTable.getGeneration() != extraViewGeneration );

    // 다음 프레임은 링이 되감겨 FrameCB 도 다시 올린다
    ring.beginFrame();
    const SharedConstantBufferTable::Entry nextFrame = Util::find( ring.getFrameTable(), kFrameLayout, next, makeCount );
    SW_EXPECT_TRUE( nextFrame._index != frameInExtraView._index );
}

/**
 * @brief [EngineConstantRingTest] 슬롯을 못 잡은 만들기(링 고갈)는 표에 남지 않는다 — 다음 패스가 다시 잡아 본다. 배치가 다르면 칸이 따로다
 */
SW_TEST_CASE( EngineConstantRingTest, FailedMakeIsNotRememberedAndLayoutsAreSeparate )
{
    SharedConstantBufferTable table;
    const SharedConstantBufferTable::Entry failed = table.getOrCreate( 1u, []()
    { return SharedConstantBufferTable::Entry{}; } );
    SW_EXPECT_TRUE( failed._index == kInvalidDescriptorIndex );
    uint32                                 next      = 3;
    uint32                                 makeCount = 0;
    const SharedConstantBufferTable::Entry retried   = EngineConstantRingTestUtil::find( table, 1u, next, makeCount );
    SW_EXPECT_EQUAL( 1u, makeCount );
    SW_EXPECT_TRUE( retried._index != kInvalidDescriptorIndex );

    const SharedConstantBufferTable::Entry otherLayout = EngineConstantRingTestUtil::find( table, 2u, next, makeCount );
    SW_EXPECT_EQUAL( 2u, makeCount );
    SW_EXPECT_TRUE( otherLayout._index != retried._index );
}

/**
 * @brief [EngineConstantRingTest] 올린 칸은 올린 패스의 값 번호와 함께 찾힌다: 같은 뷰의 뒤 패스가 번호를 견줘 바이트를 다시 만들지 않고 그 슬롯을 건다. 다른 배치 · 비운 표에는 없다
 * @details 변이: 칸이 값 번호를 남기지 않으면 첫 단언이(패스마다 ViewCB 를 다시 채운다), `reset` 뒤에도 찾히면 셋째 단언이 진다(앞 뷰의 뷰-투영을 건다).
 */
SW_TEST_CASE( EngineConstantRingTest, UploadedEntryIsFoundWithItsValuesVersion )
{
    constexpr uint64          kViewLayout    = 0x1234u;
    constexpr uint32          kValuesVersion = 5u;
    SharedConstantBufferTable table;
    SW_EXPECT_FALSE( table.find( kViewLayout ).has_value() );

    const SharedConstantBufferTable::Entry made = table.getOrCreate( kViewLayout, []()
    {
        SharedConstantBufferTable::Entry entry{};
        entry._index         = RHIBufferSRVIndex{ 7u };
        entry._valuesVersion = kValuesVersion;
        return entry;
    } );
    const optional<SharedConstantBufferTable::Entry> found = table.find( kViewLayout );
    SW_REQUIRE_TRUE( found.has_value() );
    SW_EXPECT_TRUE( found->_index == made._index && found->_valuesVersion == kValuesVersion );
    SW_EXPECT_FALSE( table.find( kViewLayout + 1u ).has_value() );

    table.reset();
    SW_EXPECT_FALSE( table.find( kViewLayout ).has_value() );
}

/**
 * @brief [EngineConstantRingTest] 슬롯은 덩어리 버퍼를 자른 구간이다: 한 덩어리의 슬롯은 같은 버퍼 · 256 B 정렬 오프셋 · 서로 다른 디스크립터를 갖고, 칸이 모자라면 덩어리 단위로 늘며 상한 없이 늘어난다
 * @details 변이: 슬롯마다 버퍼를 만들면 첫 단언이, 오프셋을 칸 크기로 늘리지 않으면 둘째 단언이, 늘리기가 덩어리를 붙이지 않으면 셋째 단언이 진다.
 */
SW_TEST_CASE( EngineConstantRingTest, SlotsAreAlignedSlicesOfSharedChunks )
{
    test::FakeRHIDevice device;
    EngineConstantRing  ring;
    SW_REQUIRE_TRUE( ring.initialize( &device ) );
    SW_EXPECT_EQUAL( EngineConstantRing::kInitialSlotCount, EngineConstantRingTestAccess::getSlotCount( ring ) );
    ring.beginFrame();

    const EngineConstantRing::Slot first  = ring.allocate();
    const EngineConstantRing::Slot second = ring.allocate();
    SW_EXPECT_TRUE( first._range._buffer == second._range._buffer );
    SW_EXPECT_EQUAL( first._range._offset + EngineConstantRing::kSlotBytes, second._range._offset );
    SW_EXPECT_EQUAL( 0u, second._range._offset % constant::render::kConstantBufferAlignment );
    SW_EXPECT_EQUAL( EngineConstantRing::kSlotBytes, second._range._size );
    SW_EXPECT_TRUE( first._index != second._index );

    // 4096 칸 상한이 없다 — 덩어리를 붙여 그 위로 는다
    const uint32 needed = 4096u + 1u;
    EngineConstantRingTestAccess::ensureCapacity( ring, &device, needed );
    const uint32 grown = EngineConstantRingTestAccess::getSlotCount( ring );
    SW_EXPECT_TRUE( grown >= needed && grown % EngineConstantRing::kSlotsPerChunk == 0 );
    ring.release( &device );
    SW_EXPECT_EQUAL( 0u, EngineConstantRingTestAccess::getSlotCount( ring ) );
}

/**
 * @brief [EngineConstantRingTest] 링은 고갈되지 않는다: 직렬 기록에서 몫을 넘긴 슬롯은 덩어리를 붙여 새 칸으로 주고(앞 슬롯을 나눠 주지 않는다), 병렬 기록 앞의 예약은 이미 나눠 준 슬롯 뒤로 잰 수의 두 배를 남긴다
 * @details 예약이 프레임 머리의 용량만 보면, 그 프레임에 늘어난 뷰들이 앞에서 다 쓰고 뒤의 병렬 기록이 멈춘다. 변이: 몫을 넘긴 `allocate` 가 앞 칸을 다시 주면 칸이 겹쳐 첫 단언이,
 *          예약이 커서를 보지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( EngineConstantRingTest, AcquirePastCapacityGrowsInsteadOfSkipping )
{
    test::FakeRHIDevice device;
    EngineConstantRing  ring;
    SW_REQUIRE_TRUE( ring.initialize( &device ) );
    ring.beginFrame();

    // 첫 프레임: 처음 몫(64 칸)의 세 배를 받는다 — 칸마다 서로 다른 디스크립터 · 구간이다
    const uint32              requestCount = EngineConstantRing::kInitialSlotCount * 3u;
    vector<RHIBufferSRVIndex> listIndex;
    listIndex.reserve( requestCount );
    for ( uint32 index = 0; index < requestCount; ++index )
    {
        listIndex.push_back( ring.allocate()._index );
    }
    bool bAllDistinct = true;
    for ( uint32 left = 0; left < requestCount; ++left )
    {
        for ( uint32 right = left + 1u; right < requestCount; ++right )
        {
            bAllDistinct = bAllDistinct && listIndex[left] != listIndex[right] && listIndex[left] != kInvalidDescriptorIndex;
        }
    }
    SW_EXPECT_TRUE( bAllDistinct );
    SW_EXPECT_TRUE( EngineConstantRingTestAccess::getSlotCount( ring ) >= requestCount );
    const uint32 measuredSlotCount = ring.getAllocatedSlotCount();
    SW_EXPECT_EQUAL( requestCount, measuredSlotCount );

    // 다음 프레임: 앞서 기록한 뷰들이 용량을 거의 다 썼어도 뒤 기록의 몫(잰 수의 두 배)이 남는다
    ring.beginFrame();
    SW_EXPECT_EQUAL( 0u, ring.getAllocatedSlotCount() );
    for ( uint32 index = 0; index < requestCount; ++index )
    {
        (void)ring.allocate();
    }
    ring.reserveForRecording( measuredSlotCount );
    SW_EXPECT_TRUE( EngineConstantRingTestAccess::getSlotCount( ring ) >= requestCount + measuredSlotCount * 2u );
    ring.release( &device );
}

SW_TEST_FILE_END()
