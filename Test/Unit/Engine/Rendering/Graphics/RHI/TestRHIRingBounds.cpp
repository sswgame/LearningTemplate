// 프레임 링(`RHITimestampRing`) 범위 검사 — 링 칸 수를 넘는 칸 번호가 개발 구성에서 단언으로 잡히고, 경계 안은 잡히지 않는지(음성 대조).
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHITimestampRing.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIRingBounds )

using namespace sw;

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

SW_TEST_FILE_END()
