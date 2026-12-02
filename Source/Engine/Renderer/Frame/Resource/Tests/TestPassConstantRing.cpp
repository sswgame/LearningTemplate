/**
 * @file TestPassConstantRing.cpp
 * @brief 뷰 · 프레임마다 한 번 올리는 상수 버퍼(ViewCB · FrameCB)의 슬롯 표(`SharedConstantBufferTable`)입니다 — 뷰마다 제 슬롯을 받고, 한 뷰의 패스들은 슬롯 하나를 나눠 쓰는가.
 */
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Renderer/Frame/Resource/PassConstantRing.h"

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
