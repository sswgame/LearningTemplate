// X11WindowTest — X 서버 없이 보는 X11 창의 규칙(nogpu, Linux 클라이언트 빌드만): Xlib 스레드 초기화, 창 없는 초점 요청, 클립보드 답 가리기.
#include "pch.h"

#include "Engine/Platform/Window/Linux/X11Window.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestX11Window )

using namespace sw;

/**
 * @brief [X11WindowTest] Xlib 스레드 초기화는 다시 불러도 성공이다 — 주 창과 스플래시가 같은 함수를 부른다(스플래시 없이 뜨는 실행도 주 창이 한다).
 */
SW_TEST_CASE( X11WindowTest, XlibThreadsInitializeAgainSucceeds )
{
    SW_EXPECT_TRUE( X11Window::initializeXlibThreads() );
    SW_EXPECT_TRUE( X11Window::initializeXlibThreads() );
}

/**
 * @brief [X11WindowTest] 창을 만들기 전 · 내린 뒤의 초점 요청은 서버를 부르지 않고 false 다(Display 없이 `XGetWindowAttributes` 를 부르지 않는다).
 */
SW_TEST_CASE( X11WindowTest, RequestInputFocusWithoutWindowFails )
{
    X11Window window;
    SW_EXPECT_FALSE( window.requestInputFocus() );
}

/**
 * @brief [X11WindowTest] 클립보드 답은 선택 · 형식이 요청과 같고 속성이 같거나 0(거절)일 때만 받는다 — 끌어 놓기(`XdndSelection`)나 다른 형식의 답은 클립보드 답이 아니다.
 */
SW_TEST_CASE( X11WindowTest, SelectionReplyMatchesOnlyItsRequest )
{
    constexpr uint64      kClipboard = 10;
    constexpr uint64      kXdnd      = 11;
    constexpr uint64      kUTF8      = 20;
    constexpr uint64      kURIList   = 21;
    constexpr uint64      kProperty  = 30;
    const X11SelectionKey request{ kClipboard, kUTF8, kProperty };

    SW_EXPECT_TRUE( ( X11SelectionKey{ kClipboard, kUTF8, kProperty }.isAnswerTo( request ) ) );
    SW_EXPECT_TRUE( ( X11SelectionKey{ kClipboard, kUTF8, 0 }.isAnswerTo( request ) ) ); // 주인이 변환을 거절했다
    SW_EXPECT_FALSE( ( X11SelectionKey{ kXdnd, kURIList, kProperty }.isAnswerTo( request ) ) );
    SW_EXPECT_FALSE( ( X11SelectionKey{ kClipboard, kURIList, kProperty }.isAnswerTo( request ) ) );
    SW_EXPECT_FALSE( ( X11SelectionKey{ kClipboard, kUTF8, kProperty + 1 }.isAnswerTo( request ) ) );
}

SW_TEST_FILE_END()
