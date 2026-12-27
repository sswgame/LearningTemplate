#include "pch.h"

#include "Engine/Platform/Window/GenericWindow.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Window/FakeWindow.h"

SW_TEST_FILE_BEGIN( TestWindowFocus )

// 포커스 상태(`hasFocus`)의 전이는 `GenericWindow` 의 몫이라 플랫폼 없는 창(`FakeWindow`)으로 본다. 창 시스템에 묻는 값은 테스트가 넣는다 — 진짜 전경 창은 테스트를 띄운 방법에 따라 달라 읽지 않는다.

using namespace sw;

/**
 * @brief [WindowFocusTest] 창 시스템에 물은 포커스가 그대로면 상태를 건드리지 않고, 바뀐 때만 따른다 — 전경 권한 없이 뜬 창(물은 값이 처음부터 false)은 포커스를 얻지 않는다.
 * @details 고치기 전의 Win32 창은 큐 안 활성화 통보(`WM_ACTIVATEAPP`)로 포커스를 켜서, 함께 띄운 네 백엔드 창이 모두 전경(`FramePacingState::Foreground`)으로 판정됐다.
 */
SW_TEST_CASE( WindowFocusTest, FollowsThePlatformOnlyWhenItChanges )
{
    FakeWindow window;
    SW_EXPECT_FALSE( window.hasFocus() );
    window.simulatePlatformFocus( false ); // 전경을 얻지 못한 채 떴다
    window.simulatePlatformFocus( false );
    SW_EXPECT_FALSE( window.hasFocus() );

    window.simulatePlatformFocus( true ); // 사용자가 창을 눌렀다
    SW_EXPECT_TRUE( window.hasFocus() );
    window.simulatePlatformFocus( true );
    SW_EXPECT_TRUE( window.hasFocus() );

    window.simulatePlatformFocus( false ); // 다른 앱이 전경을 가져갔다
    SW_EXPECT_FALSE( window.hasFocus() );
}

/**
 * @brief [WindowFocusTest] 자동화가 낸 포커스 사건은 창 시스템의 포커스가 실제로 바뀔 때까지 남는다 — 전경에 있는 창에서도 `KillFocus` 로 배경 상태를 만든다(`engine.background_frame_rate`).
 * @details 변이: 물을 때마다 상태를 덮으면 첫 기대가, 물은 값의 바뀜을 놓치면 뒤 두 기대가 진다.
 */
SW_TEST_CASE( WindowFocusTest, SimulatedEventStaysUntilThePlatformChanges )
{
    FakeWindow window;
    window.simulatePlatformFocus( true );
    window.simulateFocusEvent( false ); // 시나리오의 KillFocus
    window.simulatePlatformFocus( true ); // 다음 프레임 — 전경은 그대로다
    SW_EXPECT_FALSE( window.hasFocus() );

    window.simulatePlatformFocus( false ); // 전경을 실제로 잃었다가
    SW_EXPECT_FALSE( window.hasFocus() );
    window.simulatePlatformFocus( true ); // 다시 얻으면 창 시스템의 값이 덮는다
    SW_EXPECT_TRUE( window.hasFocus() );

    // 띄우지 않은 창(물은 값이 늘 false)에서 시나리오의 SetFocus 도 같은 길로 남는다
    FakeWindow hiddenWindow;
    hiddenWindow.simulatePlatformFocus( false );
    hiddenWindow.simulateFocusEvent( true );
    hiddenWindow.simulatePlatformFocus( false );
    SW_EXPECT_TRUE( hiddenWindow.hasFocus() );
}

SW_TEST_FILE_END()
