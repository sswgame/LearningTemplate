/**
 * @file TestPassConstantRing.cpp
 * @brief 뷰 · 프레임마다 한 번 올리는 상수 버퍼(ViewCB · FrameCB)의 슬롯 표(`SharedConstantBufferTable`)입니다 — 뷰마다 제 슬롯을 받고, 한 뷰의 패스들은 슬롯 하나를 나눠 쓰는가.
 */
#include "pch.h"

#include "Engine/Renderer/Frame/Resource/PassConstantRing.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Graphics/RHI/FakeRHIDevice.h"

using namespace sw;

namespace
{
    struct PassConstantRingTestUtil
    {
        /** @brief 슬롯을 잡았다고 치는 만들기입니다. 부를 때마다 @p inoutNext 번 슬롯을 내고 @p inoutMakeCount 를 셉니다. */
        static SharedConstantBufferTable::Entry find( SharedConstantBufferTable& table, uint64 layoutHash, uint32& inoutNext, uint32& inoutMakeCount )
        {
            return table.findOrMake( layoutHash, [&]()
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
 * @brief [PassConstantRingTest] 뷰가 둘인 프레임(CCTV 렌더 텍스처 뒤 주 시점): 두 뷰는 서로 다른 ViewCB 슬롯을 받고, 한 뷰 안의 패스들은 같은 슬롯을 다시 쓴다. FrameCB 는 프레임 내내 하나다
 * @details 변이: `beginView` 가 뷰 표를 비우지 않으면 주 시점이 CCTV 의 뷰-투영으로 그려져 둘째 단언이, 표가 칸을 남기지 않으면 패스마다 슬롯을 새로 잡아 첫 단언이 진다.
 */
SW_TEST_CASE( PassConstantRingTest, EachViewGetsItsOwnViewConstantBuffer )
{
    using Util                    = PassConstantRingTestUtil;
    constexpr uint64 kViewLayout  = 0x1234u;
    constexpr uint64 kFrameLayout = 0x5678u;
    PassConstantRing ring;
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
 * @brief [PassConstantRingTest] 슬롯을 못 잡은 만들기(링 고갈)는 표에 남지 않는다 — 다음 패스가 다시 잡아 본다. 배치가 다르면 칸이 따로다
 */
SW_TEST_CASE( PassConstantRingTest, FailedMakeIsNotRememberedAndLayoutsAreSeparate )
{
    PassConstantRing ring;
    ring.beginFrame();
    SharedConstantBufferTable& table = ring.getViewTable();

    const SharedConstantBufferTable::Entry failed = table.findOrMake( 1u, []()
    { return SharedConstantBufferTable::Entry{}; } );
    SW_EXPECT_TRUE( failed._index == kInvalidDescriptorIndex );
    uint32                                 next      = 3;
    uint32                                 makeCount = 0;
    const SharedConstantBufferTable::Entry retried   = PassConstantRingTestUtil::find( table, 1u, next, makeCount );
    SW_EXPECT_EQUAL( 1u, makeCount );
    SW_EXPECT_TRUE( retried._index != kInvalidDescriptorIndex );

    const SharedConstantBufferTable::Entry otherLayout = PassConstantRingTestUtil::find( table, 2u, next, makeCount );
    SW_EXPECT_EQUAL( 2u, makeCount );
    SW_EXPECT_TRUE( otherLayout._index != retried._index );
}

/**
 * @brief [PassConstantRingTest] 슬롯은 덩어리 버퍼를 자른 구간이다: 한 덩어리의 슬롯은 같은 버퍼 · 256 B 정렬 오프셋 · 서로 다른 디스크립터를 갖고, 칸이 모자라면 덩어리 단위로 늘며 상한 없이 늘어난다
 * @details 변이: 슬롯마다 버퍼를 만들면 첫 단언이, 오프셋을 칸 크기로 늘리지 않으면 둘째 단언이, 늘리기가 덩어리를 붙이지 않으면 셋째 단언이 진다. 고갈은 앞 슬롯을 나눠 주지 않고 false 다.
 */
SW_TEST_CASE( PassConstantRingTest, SlotsAreAlignedSlicesOfSharedChunks )
{
    test::FakeRHIDevice device;
    PassConstantRing    ring;
    SW_REQUIRE_TRUE( ring.initialize( &device ) );
    SW_EXPECT_EQUAL( PassConstantRing::kInitialSlotCount, ring.getSlotCount() );
    ring.beginFrame();

    PassConstantRing::Slot first{};
    PassConstantRing::Slot second{};
    SW_REQUIRE_TRUE( ring.acquire( first ) );
    SW_REQUIRE_TRUE( ring.acquire( second ) );
    SW_EXPECT_TRUE( first._range._buffer == second._range._buffer );
    SW_EXPECT_EQUAL( first._range._offset + PassConstantRing::kSlotBytes, second._range._offset );
    SW_EXPECT_EQUAL( 0u, second._range._offset % constant::render::kConstantBufferAlignment );
    SW_EXPECT_EQUAL( PassConstantRing::kSlotBytes, second._range._size );
    SW_EXPECT_TRUE( first._index != second._index );

    // 4096 칸 상한이 없다 — 덩어리를 붙여 그 위로 는다
    const uint32 needed = 4096u + 1u;
    ring.ensureCapacity( &device, needed );
    const uint32 grown = ring.getSlotCount();
    SW_EXPECT_TRUE( grown >= needed && grown % PassConstantRing::kSlotsPerChunk == 0 );

    // 이번 프레임 몫을 다 쓰면 앞 슬롯을 나눠 주지 않는다
    ring.beginFrame();
    PassConstantRing::Slot slot{};
    for ( uint32 index = 1; index < grown; ++index )
    {
        SW_REQUIRE_TRUE( ring.acquire( slot ) );
    }
    SW_EXPECT_FALSE( ring.acquire( slot ) );
    ring.release( &device );
    SW_EXPECT_EQUAL( 0u, ring.getSlotCount() );
}
