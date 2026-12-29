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
 * @details 변이: `beginView` 가 뷰 표를 비우지 않으면 주 시점이 CCTV 의 뷰-투영으로 그려져 둘째 단언이, 표가 칸을 남기지 않으면 패스마다 슬롯을 새로 잡아 첫 단언이 진다.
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
    ring.beginView();
    const uint32                           extraViewGeneration = ring.getViewTable().getGeneration();
    const SharedConstantBufferTable::Entry extraViewFirst      = Util::find( ring.getViewTable(), kViewLayout, next, makeCount );
    const SharedConstantBufferTable::Entry extraViewSecond     = Util::find( ring.getViewTable(), kViewLayout, next, makeCount );
    const SharedConstantBufferTable::Entry extraViewThird      = Util::find( ring.getViewTable(), kViewLayout, next, makeCount );
    SW_EXPECT_EQUAL( 1u, makeCount );
    SW_EXPECT_TRUE( extraViewFirst._index == extraViewSecond._index && extraViewSecond._index == extraViewThird._index );
    const SharedConstantBufferTable::Entry frameInExtraView = Util::find( ring.getFrameTable(), kFrameLayout, next, makeCount );

    // 주 시점 — 같은 배치라도 제 ViewCB 를 새로 올린다. FrameCB 는 그대로다
    ring.beginView();
    SW_EXPECT_TRUE( ring.getViewTable().getGeneration() != extraViewGeneration ); // 패스 문맥이 기억한 CCTV 슬롯은 무효다
    const uint32                           makeCountBeforeMain = makeCount;
    const SharedConstantBufferTable::Entry mainView            = Util::find( ring.getViewTable(), kViewLayout, next, makeCount );
    SW_EXPECT_EQUAL( makeCountBeforeMain + 1u, makeCount );
    SW_EXPECT_TRUE( mainView._index != extraViewFirst._index );
    const SharedConstantBufferTable::Entry frameInMain = Util::find( ring.getFrameTable(), kFrameLayout, next, makeCount );
    SW_EXPECT_EQUAL( makeCountBeforeMain + 1u, makeCount );
    SW_EXPECT_TRUE( frameInMain._index == frameInExtraView._index );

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
    EngineConstantRing ring;
    ring.beginFrame();
    SharedConstantBufferTable& table = ring.getViewTable();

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
 * @brief [EngineConstantRingTest] 올린 칸은 올린 패스의 값 번호와 함께 찾힌다: 같은 뷰의 뒤 패스가 번호를 견줘 바이트를 다시 만들지 않고 그 슬롯을 건다. 다른 배치 · 다음 뷰에는 없다
 * @details 변이: 칸이 값 번호를 남기지 않으면 첫 단언이(패스마다 ViewCB 를 다시 채운다), `beginView` 뒤에도 찾히면 셋째 단언이 진다(앞 뷰의 뷰-투영을 건다).
 */
SW_TEST_CASE( EngineConstantRingTest, UploadedEntryIsFoundWithItsValuesVersion )
{
    constexpr uint64   kViewLayout    = 0x1234u;
    constexpr uint32   kValuesVersion = 5u;
    EngineConstantRing ring;
    ring.beginFrame();
    ring.beginView();
    SharedConstantBufferTable& table = ring.getViewTable();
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

    ring.beginView();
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
 * @brief [EngineConstantRingTest] 링은 고갈되지 않는다: 직렬 기록에서 몫을 넘긴 슬롯은 덩어리를 붙여 새 칸으로 주고(앞 슬롯을 나눠 주지 않는다), 다음 프레임 예약은 잰 최고 수위의 두 배를 붙인다
 * @details 변이: 몫을 넘긴 `allocate` 가 앞 칸을 다시 주면 칸이 겹쳐 첫 단언이, 예약이 최고 수위를 보지 않으면 둘째 단언이, 첫 프레임을 잰 것으로 치면 셋째 단언이 진다.
 */
SW_TEST_CASE( EngineConstantRingTest, AcquirePastCapacityGrowsInsteadOfSkipping )
{
    test::FakeRHIDevice device;
    EngineConstantRing  ring;
    SW_REQUIRE_TRUE( ring.initialize( &device ) );
    SW_EXPECT_FALSE( ring.hasMeasuredFrame() ); // 잰 프레임이 없으면 병렬로 기록하지 않는다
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
    const auto readHighWater = [&ring]() // `PROPERTY( NoSave )` 개발 구성 칸
    { return test::ReflectedFieldRead::readReference<atomic<uint32>>( ring, "_highWater" ).load(); };
    SW_EXPECT_EQUAL( requestCount, readHighWater() );

    // 다음 프레임: 잰 수가 있다 — 예약은 그 두 배를 붙여 병렬 기록이 늘리지 않게 한다
    ring.beginFrame();
    SW_EXPECT_TRUE( ring.hasMeasuredFrame() );
    ring.reserveForRecording();
    SW_EXPECT_TRUE( EngineConstantRingTestAccess::getSlotCount( ring ) >= readHighWater() * 2u );
    ring.release( &device );
}

SW_TEST_FILE_END()
