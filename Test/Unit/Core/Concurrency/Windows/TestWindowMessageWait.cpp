/**
 * @file TestWindowMessageWait.cpp
 * @brief 창을 가진 스레드가 다른 스레드를 기다리는 동안 그 창에 온 보낸 메시지를 처리하는지(`WindowMessageWait` · `ThreadUtil::dispatchSentWindowMessages`) 봅니다.
 */
#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/condition_variable.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestRunner.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestWindowMessageWait )

using namespace sw;

namespace
{
    /** @brief 메시지만 받는 창 하나입니다(화면에 뜨지 않는다). 받은 `WM_APP` 에 @p wParam 더하기 1 로 답한다. */
    struct MessageOnlyWindow
    {
        static constexpr const utf16* kClassName = L"SWTestMessageWait";

        HWND _hWnd{ nullptr };

        MessageOnlyWindow()
        {
            WNDCLASSW windowClass{};
            windowClass.lpfnWndProc   = &MessageOnlyWindow::processMessage;
            windowClass.hInstance     = GetModuleHandleW( nullptr );
            windowClass.lpszClassName = kClassName;
            (void)RegisterClassW( &windowClass );
            _hWnd = CreateWindowExW( 0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, windowClass.hInstance, nullptr );
        }
        ~MessageOnlyWindow()
        {
            if ( _hWnd != nullptr )
                (void)DestroyWindow( _hWnd );
            (void)UnregisterClassW( kClassName, GetModuleHandleW( nullptr ) );
        }

        static LRESULT CALLBACK processMessage( HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam )
        {
            return message == WM_APP ? static_cast<LRESULT>( wParam + 1 ) : DefWindowProcW( hWnd, message, wParam, lParam );
        }
    };
} // namespace

/**
 * @brief [WindowMessageWaitTest] 기다리는 스레드의 창에 `SendMessage` 한 스레드도 끝난다 — 스왑체인을 짓거나 표시하는 드라이버가 이 모양이고, 처리하지 않으면 둘이 서로를 기다린다
 * @details 기다리는 쪽이 조건 변수에서 그냥 자면 보낸 스레드가 답을 받지 못해 조건이 서지 않는다(변이: `WindowMessageWait::wait` 를 조건 변수의 `wait` 로 바꾸면 테스트가 시한에 끝난다).
 */
SW_TEST_CASE( WindowMessageWaitTest, AnswersMessagesSentByTheThreadItWaitsFor )
{
    MessageOnlyWindow window;
    SW_REQUIRE_NOT_NULL( window._hWnd );
    mutex              lock;
    condition_variable event;
    LRESULT            answer{ 0 };
    bool               bDone = false;
    thread             sender{ ThreadTestAccess::getKey(), "TestWorker", [&]
    {
        const LRESULT received = SendMessageW( window._hWnd, WM_APP, 41, 0 );
        {
            scoped_lock<mutex> guard{ lock };
            answer = received;
            bDone  = true;
        }
        event.notify_one();
    } };
    {
        unique_lock<mutex> guard{ lock };
        WindowMessageWait::wait( event, guard, [&bDone]()
        { return bDone; } );
    }
    sender.join();
    SW_EXPECT_EQUAL( 42, static_cast<int32>( answer ) );
}

/**
 * @brief [WindowMessageWaitTest] 보낸 메시지만 처리하고 큐에 쌓인 메시지(입력 · 타이머 · 닫기)는 그대로 둔다 — 창 처리는 메인 루프의 제자리에서 한다
 */
SW_TEST_CASE( WindowMessageWaitTest, LeavesPostedMessagesInTheQueue )
{
    MessageOnlyWindow window;
    SW_REQUIRE_NOT_NULL( window._hWnd );
    SW_REQUIRE_TRUE( PostMessageW( window._hWnd, WM_APP, 7, 0 ) != FALSE );
    ThreadUtil::dispatchSentWindowMessages();
    MSG message{};
    SW_REQUIRE_TRUE( PeekMessageW( &message, window._hWnd, WM_APP, WM_APP, PM_REMOVE ) != FALSE );
    SW_EXPECT_EQUAL( 7, static_cast<int32>( message.wParam ) );
}

SW_TEST_FILE_END()
