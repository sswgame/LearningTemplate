// SplashStartupHandshakeTest — Win32 · 리눅스 스플래시가 같이 쓰는 시작 합의(nogpu). 스레드 없이 알림 순서만 본다.
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/Platform/Window/SplashStartupHandshake.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSplashStartupHandshake )

using namespace sw;

/** @brief [SplashStartupHandshakeTest] 먼저 온 알림이 남고, 기다림은 그 결과를 곧 돌려준다. */
SW_TEST_CASE( SplashStartupHandshakeTest, FirstReportWins )
{
    SplashStartupHandshake ready;
    SW_REQUIRE_TRUE( ready.markReady() );
    ready.markFailed(); // 이미 알렸다 — 바뀌지 않는다
    bool bReady = false;
    SW_REQUIRE_TRUE( ready.waitUntilReported( Duration::zero(), bReady ) );
    SW_REQUIRE_TRUE( bReady );

    SplashStartupHandshake failed;
    failed.markFailed();
    SW_REQUIRE_FALSE( failed.markReady() );
    SW_REQUIRE_TRUE( failed.waitUntilReported( Duration::zero(), bReady ) );
    SW_REQUIRE_FALSE( bReady );
}

/** @brief [SplashStartupHandshakeTest] 시한을 넘기면 실패로 굳고, 뒤늦은 준비 알림은 false 를 받아 스레드가 창을 부순다. */
SW_TEST_CASE( SplashStartupHandshakeTest, TimeoutRejectsLateReady )
{
    SplashStartupHandshake handshake;
    bool                   bReady = true;
    SW_REQUIRE_FALSE( handshake.waitUntilReported( Duration::zero(), bReady ) );
    SW_REQUIRE_FALSE( bReady );
    SW_REQUIRE_FALSE( handshake.markReady() );
}

SW_TEST_FILE_END()
