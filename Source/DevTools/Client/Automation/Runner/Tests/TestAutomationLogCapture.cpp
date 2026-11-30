#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "DevTools/Client/Automation/Runner/AutomationLogCapture.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"

using namespace sw;

// `Log.Count` 를 기다리는 `<WaitUntil>` 은 그리며 기다린다. 기다리는 줄을 렌더 스레드가 그린 프레임에서 남길 수 있어(`RHIContractCheck.Done`), 그리지 않는 프레임으로 기다리면 오지 않는다.
SW_TEST_CASE( AutomationLogCaptureTest, LogCountWatchFollowsRenderedFrames )
{
    const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::find( "Log.Count" );
    SW_REQUIRE_NOT_NULL( pRegistration );
    SW_EXPECT_TRUE( pRegistration->_source == AutomationReadSource::Render );
}

// 줄의 프레임은 받은 순간이 아니라 남긴 순간의 것이다 — 미룬 줄이 다음 프레임의 `<ExpectLog>` 를 맞추지 않는다.
SW_TEST_CASE( AutomationLogCaptureTest, DeferredLineCountsForTheFrameItWasLoggedIn )
{
    AutomationLogCapture capture;
    capture.start();
    capture.setFrameIndex( 1 );
    {
        const ScopedDeferredLog deferredLog;
        SW_LOG_INFO_ID( "Test.AutomationDeferredFrame", "deferred" );
        capture.setFrameIndex( 2 );
    }
    SW_LOG_INFO_ID( "Test.AutomationDeferredFrame", "direct" );
    capture.stop();

    SW_EXPECT_EQUAL( 2u, capture.countLinesWithID( "Test.AutomationDeferredFrame", "", 1 ) );
    SW_EXPECT_EQUAL( 1u, capture.countLinesWithID( "Test.AutomationDeferredFrame", "", 2 ) );
    SW_EXPECT_EQUAL( 1u, capture.countLinesWithID( "Test.AutomationDeferredFrame", "direct", 2 ) );
}
