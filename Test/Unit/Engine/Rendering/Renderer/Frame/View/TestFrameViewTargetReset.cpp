// FrameViewTargetResetTest: 뷰 상태 되돌리기(`FrameViewTarget::resetState`)는 풀 밖의 모든 멤버를 갓 만든 값으로 바꾸고 주소와 풀은 그대로 둔다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameViewTargetReset )

using namespace sw;

/**
 * @brief [FrameViewTargetResetTest] 기록 · 사각형 · 목록 멤버가 갓 만든 값으로 돌아가고, 풀 크기와 객체 주소는 남는다
 * @details 변이: 멤버를 하나씩 되돌리는 목록으로 바꾸고 한 멤버를 빠뜨리면 그 값이 남아 진다. 소멸자 + placement new 로 되돌리면 풀 크기가 0 이 되어 진다.
 */
SW_TEST_CASE( FrameViewTargetResetTest, ResetStateKeepsPoolAndAddress )
{
    FrameViewTarget view;
    view._transientPool.setSize( 8, 8, 8, 8 );
    view._bHasHistory       = SW_TRUE;
    view._bHistoryReset     = SW_FALSE;
    view._viewID            = 7;
    view._stillFrameCount   = 30;
    view._rect              = RHILogicalExtent{ 4, 4 };
    view._previousRectScale = float2{ 0.5f, 0.5f };
    view._listPassDisabled.push_back( SW_TRUE );
    const FrameViewTarget* const pBefore = &view;

    view.resetState();

    SW_EXPECT_TRUE( &view == pBefore );
    SW_EXPECT_TRUE( view._transientPool.getWidth() == 8 );
    SW_EXPECT_TRUE( view._bHasHistory == SW_FALSE );
    SW_EXPECT_TRUE( view._bHistoryReset == SW_TRUE );
    SW_EXPECT_TRUE( view._viewID == 0 );
    SW_EXPECT_TRUE( view._stillFrameCount == 0 );
    SW_EXPECT_TRUE( view._rect._width == 0 && view._rect._height == 0 );
    SW_EXPECT_TRUE( view._previousRectScale._x == 1.0f && view._previousRectScale._y == 1.0f );
    SW_EXPECT_TRUE( view._listPassDisabled.empty() );
}

SW_TEST_FILE_END()
