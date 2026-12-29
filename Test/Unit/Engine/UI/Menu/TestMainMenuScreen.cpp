// MainMenuTest — 메인 메뉴의 명령 함수가 할 일을 못 하면 거절로 답한다(`UIScreen::refuseCommand`, nogpu).
#include "pch.h"

#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Menu/MainMenuScreen.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/UI/WidgetTree/UITestLeaf.h"

SW_TEST_FILE_BEGIN( TestMainMenuScreen )

using namespace sw;

/** @brief [MainMenuTest] 화면 스택 밖의 메뉴는 옵션 · 끝내기 명령을 거절한다 — 처리한 것으로 답하면 화면 디스패치의 "처리되지 않은 명령" 알림이 사라진다 */
SW_TEST_CASE( MainMenuTest, CommandsOutsideTheStackAreRefused )
{
    MainMenuScreen screen{ UIScreenDef{}, make_unique<CanvasPanel>() };
    Widget&        button = UITestUtil::addLeaf( *TypeCastUtil::castTo<PanelWidget>( screen.getTree().getRoot() ), float2{ 10.0f, 10.0f } );
    SW_EXPECT_FALSE( screen.onCommand( hashed_string( "OpenOptions" ), button ) );
    SW_EXPECT_FALSE( screen.onCommand( hashed_string( "QuitGame" ), button ) );
    // 거절은 그 호출에만 남는다 — 다음 명령은 제 답을 한다.
    SW_EXPECT_TRUE( screen.onCommand( hashed_string( "Close" ), button ) );
    SW_EXPECT_TRUE( screen.isClosing() );
}

SW_TEST_FILE_END()
