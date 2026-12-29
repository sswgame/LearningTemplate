#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogCapture.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationLogCapture )

using namespace sw;

// `Log.Count` 를 기다리는 `<WaitUntil>` 은 그리며 기다린다. 기다리는 줄을 렌더 스레드가 그린 프레임에서 남길 수 있어(`RHIContractCheck.Done`), 그리지 않는 프레임으로 기다리면 오지 않는다.
// 줄 수는 CPU 가 세므로 백엔드 판정(`Render`)은 아니다 — `Render` 로 되돌리면 이 값만 보는 게임 규칙 시나리오가 네 백엔드에서 돈다.
SW_TEST_CASE( AutomationLogCaptureTest, LogCountWatchFollowsRenderedFrames )
{
    const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::find( "Log.Count" );
    SW_REQUIRE_NOT_NULL( pRegistration );
    SW_EXPECT_TRUE( pRegistration->_source == AutomationReadSource::DrawnFrame );
    SW_EXPECT_TRUE( AutomationWatchRegistration::needsDrawnFrame( pRegistration->_source ) );
    SW_EXPECT_TRUE( AutomationWatchRegistration::needsDrawnFrame( AutomationReadSource::Render ) );
    SW_EXPECT_FALSE( AutomationWatchRegistration::needsDrawnFrame( AutomationReadSource::Simulation ) );
    SW_EXPECT_FALSE( AutomationWatchRegistration::needsDrawnFrame( AutomationReadSource::HostFrame ) );
}

// `Log.SimulationCount` 는 `Log.Count` 와 같은 줄을 세되 Simulation 으로 등록돼, 게임 스레드가 남기는 줄의 대기가 그리지 않고 배속을 받는다.
SW_TEST_CASE( AutomationLogCaptureTest, SimulationLogCountReadsTheSameLinesWithoutDrawing )
{
    const AutomationWatchRegistration* pDrawn   = AutomationWatchRegistry::find( "Log.Count" );
    const AutomationWatchRegistration* pStepped = AutomationWatchRegistry::find( "Log.SimulationCount" );
    SW_REQUIRE_NOT_NULL( pDrawn );
    SW_REQUIRE_NOT_NULL( pStepped );
    SW_EXPECT_TRUE( pStepped->_source == AutomationReadSource::Simulation );
    SW_EXPECT_FALSE( pStepped->_bWallClock ); // 게임 초 시한을 받는다
    SW_EXPECT_TRUE( pStepped->_bNeedsKey );

    AutomationLogCapture capture;
    capture.start();
    SW_LOG_INFO_ID( "Test.AutomationSimulationCount", "first" );
    SW_LOG_INFO_ID( "Test.AutomationSimulationCount", "second" );
    SW_LOG_INFO_ID( "Test.AutomationSimulationOther", "other id" );
    capture.stop();

    AutomationWatchQuery query = AutomationWatchQuery::make( nullptr, string_view{}, "Test.AutomationSimulationCount" );
    query._pLogCounter         = &capture;
    AutomationWatchValue drawn{};
    AutomationWatchValue stepped{};
    SW_EXPECT_TRUE( pDrawn->_pQueryFunction( query, drawn ) );
    SW_EXPECT_TRUE( pStepped->_pQueryFunction( query, stepped ) );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( stepped._number ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( drawn._number ), static_cast<uint32>( stepped._number ) );

    // 수집기가 없는 문맥(녹화기)에서는 `Log.Count` 처럼 값이 없다.
    query._pLogCounter = nullptr;
    SW_EXPECT_FALSE( pStepped->_pQueryFunction( query, stepped ) );
}

// 그리지 않는 프레임만으로 시한에 닿은 `<WaitUntil>` 은 한 프레임을 그려 다시 읽는다. 그린 뒤에야 바뀐 값은 등록 오류, 그대로인 값은 시한 실패다.
// shortcut: 실행기를 프레임 단위로 돌리는 테스트 틀이 없어 판정(`AutomationStepTimeline`)만 본다. 틀이 생기면 가짜 감시 값을 등록해 `shouldHoldForCondition` 까지 돌린다.
SW_TEST_CASE( AutomationLogCaptureTest, DrawnProbeTellsRenderWrittenWatchFromTimeout )
{
    AutomationStepTimeline timeline;
    timeline._bSimulationOnlyWait = SW_TRUE;

    // 렌더 스레드가 쓰는 줄 수처럼 그린 프레임에서만 오르는 값이다.
    timeline._noDrawStartValue = "3";
    timeline.startDrawnProbe( "3", 120 );
    SW_EXPECT_FALSE( timeline._bSimulationOnlyWait != 0 ); // 다음 프레임은 그린다
    SW_EXPECT_TRUE( timeline._bDrawnProbe != 0 );
    SW_EXPECT_TRUE( timeline.finishDrawnProbe( false, "4" ) == AutomationFailureType::WatchSourceMismatch );
    SW_EXPECT_FALSE( timeline._bDrawnProbe != 0 );

    // 그린 프레임에서 조건이 맞은 값도 같다(글이 같아도 `increaseFrom` 같은 기억 값 비교가 맞을 수 있다).
    timeline._noDrawStartValue = "3";
    timeline.startDrawnProbe( "3", 120 );
    SW_EXPECT_TRUE( timeline.finishDrawnProbe( true, "3" ) == AutomationFailureType::WatchSourceMismatch );

    // 정말 바뀌지 않는 값은 지금처럼 시한 실패다.
    timeline._noDrawStartValue = "3";
    timeline.startDrawnProbe( "3", 120 );
    SW_EXPECT_TRUE( timeline.finishDrawnProbe( false, "3" ) == AutomationFailureType::WaitTimeout );

    // 그리지 않는 동안에도 바뀌던 값(속도 · 자리)은 그린 프레임에서 또 바뀌어도 시한 실패다.
    timeline._noDrawStartValue = "1";
    timeline.startDrawnProbe( "3", 120 );
    SW_EXPECT_TRUE( timeline.finishDrawnProbe( false, "4" ) == AutomationFailureType::WaitTimeout );
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::WatchSourceMismatch, "x", {} ).getResult() == AutomationResult::Failed );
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

// 결함: 상한을 넘은 줄을 말없이 버려 그 뒤의 경고 · 오류를 로그 게이트가 보지 못하고 통과시켰다. 버린 줄이 있으면 게이트가 진다.
SW_TEST_CASE( AutomationLogCaptureTest, LinesPastTheCaptureLimitFailTheLogGate )
{
    AutomationLogCapture capture{ 2 };
    capture.start();
    SW_LOG_INFO_ID( "Test.AutomationCaptureLimit", "first" );
    SW_LOG_INFO_ID( "Test.AutomationCaptureLimit", "second" );
    const AutomationLogPolicy policy;
    SW_EXPECT_FALSE( capture.evaluateLines( policy ).hasUnhandled() );
    SW_LOG_INFO_ID( "Test.AutomationCaptureLimit", "dropped" );
    capture.stop();

    const AutomationLogCheckResult result = capture.evaluateLines( policy );
    SW_REQUIRE_EQUAL( size_t{ 1 }, result._unhandledList.size() );
    SW_EXPECT_TRUE( result._unhandledList[0].find( "Automation.LogCaptureOverflow" ) != string::npos );
}

SW_TEST_FILE_END()
