#include "pch.h"

#include "Core/Identity/SlotHandle.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSlotHandle )

using namespace sw;

SW_TEST_CASE( SlotHandleTest, PackedRoundTripAndInvalid )
{
    SlotHandle invalid;
    SW_EXPECT_FALSE( invalid.isValid() );
    SW_EXPECT_EQUAL( 0u, invalid.getPacked() );

    const SlotHandle handle = SlotHandle::make( 7u, 3u );
    SW_EXPECT_TRUE( handle.isValid() );
    SW_EXPECT_EQUAL( 7u, handle.index() );
    SW_EXPECT_EQUAL( 3u, handle.generation() );
    SW_EXPECT_EQUAL( handle, SlotHandle::fromPacked( handle.getPacked() ) );
    SW_EXPECT_NOT_EQUAL( handle, SlotHandle::make( 7u, 4u ) );
}

/**
 * @brief [SlotHandleTest] 한 바퀴 도는 세대를 알아본다 — 핸들 표는 그 칸을 빈 칸 목록에 돌려놓지 않는다(돌린 칸을 다시 쓰면 한 바퀴 전 핸들이 새 값을 가리킨다)
 * @details 표 안에서 2^31 번 넣고 빼는 것은 단위 테스트로 너무 길어, 표가 쓰는 판정만 경계에서 본다.
 */
SW_TEST_CASE( SlotHandleTest, LastGenerationIsRecognizedAtTheMaskBoundary )
{
    SW_EXPECT_TRUE( sw::SlotHandle::isLastGeneration( 0x7FFF'FFFFu, 0x7FFF'FFFFu ) );
    SW_EXPECT_FALSE( sw::SlotHandle::isLastGeneration( 0x7FFF'FFFEu, 0x7FFF'FFFFu ) );
    SW_EXPECT_FALSE( sw::SlotHandle::isLastGeneration( 1u, 0x7FFF'FFFFu ) );
    SW_EXPECT_TRUE( sw::SlotHandle::isLastGeneration( 0xFFFF'FFFFu ) );
}

SW_TEST_FILE_END()
