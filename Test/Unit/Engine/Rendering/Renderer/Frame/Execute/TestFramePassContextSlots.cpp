// FramePassContextSlotsTest: 패스 컨텍스트 칸(`FramePassContextSlots`)은 const 목록에서 고칠 칸을 내주고, 늘려도 있던 칸을 옮기지 않는다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFramePassContextSlots )

using namespace sw;

/**
 * @brief [FramePassContextSlotsTest] 칸을 늘려도 앞 칸의 주소와 값이 남고, const 목록으로 받은 칸을 고칠 수 있다
 * @details 변이: 칸을 값으로 든 벡터로 되돌리면 늘릴 때 칸이 옮겨 주소 비교가 지고, 병렬 기록은 다시 const_cast 로 레이스 탐지기를 피해야 한다.
 */
SW_TEST_CASE( FramePassContextSlotsTest, GrowKeepsSlotsAndConstListYieldsWritableSlot )
{
    FramePassContextSlots slots;
    slots.ensureCount( 2 );
    SW_REQUIRE_TRUE( slots.size() == 2 );

    const FramePassContextSlots& constSlots = slots;
    FramePassContext&            first      = constSlots.getSlot( 1 );
    first._passName                         = hashed_string( "FramePassContextSlotsTest.Pass" );

    slots.ensureCount( 64 );
    SW_EXPECT_TRUE( slots.size() == 64 );
    SW_EXPECT_TRUE( &slots.getSlot( 1 ) == &first );
    SW_EXPECT_TRUE( slots.getSlot( 1 )._passName == hashed_string( "FramePassContextSlotsTest.Pass" ) );

    slots.ensureCount( 8 ); // 줄이지 않는다
    SW_EXPECT_TRUE( slots.size() == 64 );
}

SW_TEST_FILE_END()
