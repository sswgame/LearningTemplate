// Win32SplashBackendTest — 스플래시 창은 기동 스레드가 막혀도 답한다(감사 P-13). Windows 클라이언트 빌드만(데스크톱 세션이 있어야 창을 만든다).
// 이미지(textures/splash.dds)는 읽지 않는다 — `initialize` 는 에셋을 읽지 않고(`loadSplashImage` 는 부른 쪽의 몫), 이미지 없는 빈 스플래시로 창 응답만 본다.
#include "pch.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Platform/Window/Windows/Win32SplashBackend.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Window/SplashWindowTestAccess.h"

SW_TEST_FILE_BEGIN( TestWin32SplashBackend )

using namespace sw;

namespace
{
    /** @brief 이 프로세스의 스플래시 창을 찾습니다(창 종류 이름 — Win32SplashBackend.cpp 의 `kSplashClassName`). 없으면 nullptr 입니다. */
    struct Win32SplashBackendTestUtil
    {
        HWND _hFound{ nullptr };

        static BOOL CALLBACK visitWindow( HWND hWnd, LPARAM lParam )
        {
            DWORD processID = 0;
            (void)GetWindowThreadProcessId( hWnd, &processID );
            wchar_t arrClassName[64]{};
            if ( processID != GetCurrentProcessId() || GetClassNameW( hWnd, arrClassName, 64 ) == 0 )
                return TRUE;
            if ( wcscmp( arrClassName, L"SWSplashWindowClass" ) != 0 )
                return TRUE;
            reinterpret_cast<Win32SplashBackendTestUtil*>( lParam )->_hFound = hWnd;
            return FALSE;
        }

        static HWND findSplashWindow()
        {
            Win32SplashBackendTestUtil util;
            (void)EnumWindows( &Win32SplashBackendTestUtil::visitWindow, reinterpret_cast<LPARAM>( &util ) );
            return util._hFound;
        }
    };
} // namespace

/**
 * @brief [Win32SplashBackendTest] 스플래시 창은 부른 스레드가 아닌 전용 스레드가 갖고, 부른 스레드가 메시지를 돌리지 않아도 메시지에 답한다.
 * @details 예전에는 기동 스레드가 창을 갖고 `updateStatus` 안에서만 메시지를 처리해 5 초를 넘는 단계(RHI 장치 생성)마다 "응답 없음" 이 떴다.
 *          부른 스레드의 창이면 `SendMessageTimeoutW` 가 프로시저를 바로 불러 늘 답하므로, 소유 스레드를 먼저 본다.
 */
SW_TEST_CASE( Win32SplashBackendTest, WindowAnswersWithoutTheCallerPumping )
{
    SplashWindow splash{ make_unique<Win32SplashBackend>() };
    SW_REQUIRE_TRUE( SplashWindowTestAccess::initialize( splash, "SplashTest", "Testing", 160, 90 ) );
    SW_EXPECT_TRUE( SplashWindowTestAccess::isOpen( splash ) );
    const HWND hWnd = Win32SplashBackendTestUtil::findSplashWindow();
    SW_REQUIRE_TRUE( hWnd != nullptr );
    SW_EXPECT_TRUE( GetWindowThreadProcessId( hWnd, nullptr ) != GetCurrentThreadId() );

    splash.updateStatus( "Still testing", 0.5f );
    DWORD_PTR result = 0;
    SW_EXPECT_TRUE( SendMessageTimeoutW( hWnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &result ) != 0 );

    splash.dismiss();
    SW_EXPECT_FALSE( IsWindow( hWnd ) != FALSE );
    SW_EXPECT_FALSE( SplashWindowTestAccess::isOpen( splash ) );
}

SW_TEST_FILE_END()
