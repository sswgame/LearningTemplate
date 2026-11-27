// 프레임 링(`FrameSlotFenceRing` · `RHITimestampRing`) 범위 검사 — 링 칸 수를 넘는 칸 번호가 개발 구성에서 단언으로 잡히고, 경계 안은 잡히지 않는지(음성 대조).
#include "pch.h"

#include "Core/TestFramework/ScopedAssertCapture.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/RHI/Backend/FrameSlotFenceRing.h"
#include "Engine/Graphics/RHI/Backend/RHITimestampRing.h"

using namespace sw;

/**
 * @brief [RHIRingBoundsTest] FrameSlotFenceRing — 칸 밖 펜스 읽기 · 쓰기는 단언하고(배포는 가드가 0 · 무시) 링을 바꾸지 않는다
 */
SW_TEST_CASE( RHIRingBoundsTest, FrameSlotFenceRingSlotIsChecked )
{
    FrameSlotFenceRing ring;
    constexpr uint32   kLastSlot = constant::render::kMaxFrameCountInFlight - 1;
    {
        const test::ScopedAssertCapture assertCapture;
        ring.setFenceValue( kLastSlot, 5 );
        SW_EXPECT_EQUAL( uint64{ 5 }, ring.getFenceValue( kLastSlot ) );
        SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
    }
    {
        const test::ScopedAssertCapture assertCapture;
        ring.setFenceValue( kLastSlot + 1, 9 );
        SW_EXPECT_EQUAL( uint64{ 0 }, ring.getFenceValue( kLastSlot + 1 ) );
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
    }
    SW_EXPECT_EQUAL( uint64{ 5 }, ring.getFenceValue( kLastSlot ) );
}

/**
 * @brief [RHIRingBoundsTest] RHITimestampRing — 칸 밖 마스크 읽기는 단언한다(주소만 만든다)
 */
SW_TEST_CASE( RHIRingBoundsTest, TimestampRingSlotIsChecked )
{
    RHITimestampRing ring;
    {
        const test::ScopedAssertCapture assertCapture;
        (void)&ring.getSlotMask( RHITimestampRing::kSlotCount - 1 );
        SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
    }
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
    {
        const test::ScopedAssertCapture assertCapture;
        (void)&ring.getSlotMask( RHITimestampRing::kSlotCount );
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
    }
}

/**
 * @brief [RHIRingBoundsTest] RHITimestampRing — 컴퓨트 큐 리스트가 적은 슬롯은 두 마스크에 함께 남고, 칸을 다시 쓰면 둘 다 빈다
 */
SW_TEST_CASE( RHIRingBoundsTest, TimestampRingSeparatesComputeQueueSlots )
{
    RHITimestampRing ring;
    ring.markWritten( 3 );
    ring.markComputeQueueWritten( 7 );
    (void)ring.closeFrame( 1 );
    SW_EXPECT_TRUE( ring.getSlotMask( 1 ).test( 3 ) && ring.getSlotMask( 1 ).test( 7 ) );
    SW_EXPECT_FALSE( ring.getComputeQueueMask( 1 ).test( 3 ) );
    SW_EXPECT_TRUE( ring.getComputeQueueMask( 1 ).test( 7 ) );
    ring.beginFrame( 1 );
    SW_EXPECT_FALSE( ring.getSlotMask( 1 ).any() );
    SW_EXPECT_FALSE( ring.getComputeQueueMask( 1 ).any() );
}
