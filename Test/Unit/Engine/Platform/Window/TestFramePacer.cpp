#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Window/FramePacer.h"
#include "Engine/Platform/Window/GenericWindow.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Window/FakeWindow.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFramePacer )

using namespace sw;

namespace
{
    /** @struct FramePacerTestAccess @brief `FramePacer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FramePacerTestAccess
    {
        static constexpr const utf8* kResolve = "resolve";
        static constexpr const utf8* kComputeFrameDeadline = "computeFrameDeadline";

        static FramePacingState     resolve( const FramePacer::PacingInputs& inputs, FramePacingRequest request, uint32 editorQuietFrames ) { return test::ReflectedMethod<FramePacingState( const FramePacer::PacingInputs&, FramePacingRequest, uint32 )>::callStatic<FramePacer>( kResolve, inputs, request, editorQuietFrames ); }
        static MonotonicNanoseconds computeFrameDeadline( MonotonicNanoseconds frameStart, int32 frameRateLimit ) { return test::ReflectedMethod<MonotonicNanoseconds( MonotonicNanoseconds, int32 )>::callStatic<FramePacer>( kComputeFrameDeadline, frameStart, frameRateLimit ); }
    };

    FramePacer::PacingInputs makeInputs( bool bAutomationRun, bool bListenHost, bool bMinimized, bool bFocused )
    {
        FramePacer::PacingInputs inputs;
        inputs._bAutomationRun = bAutomationRun;
        inputs._bListenHost    = bListenHost;
        inputs._bMinimized     = bMinimized;
        inputs._bFocused       = bFocused;
        return inputs;
    }

    FramePacingState resolveAuto( const FramePacer::PacingInputs& inputs )
    {
        return FramePacerTestAccess::resolve( inputs, FramePacingRequest::Auto, 0 );
    }

    /** @brief 페이서가 무엇을 기다리라고 했는지 적는 창입니다. 잠들지 않는다 — 기다리는 방법은 창의 몫이다(브라우저는 메인 스레드를 재울 수 없다). */
    class PacingRecordWindow final : public FakeWindow
    {
    public:
        uint32               _frameWaitCount{ 0 };
        uint32               _messageWaitCount{ 0 };
        MonotonicNanoseconds _frameStart{};
        MonotonicNanoseconds _deadline{};

        PacingRecordWindow()
            : FakeWindow{ NativeSurfaceType::WebCanvas }
        {
        }

        void waitForMessages( uint32 /*timeoutMilliseconds*/ ) override { ++_messageWaitCount; }
        void waitForNextFrame( MonotonicNanoseconds frameStart, MonotonicNanoseconds deadline ) override
        {
            ++_frameWaitCount;
            _frameStart = frameStart;
            _deadline   = deadline;
        }
    };
} // namespace

SW_TEST_CASE( FramePacerTest, WindowStateDecidesInteractiveRuns )
{
    SW_EXPECT_TRUE( resolveAuto( makeInputs( false, false, false, true ) ) == FramePacingState::Foreground );
    SW_EXPECT_TRUE( resolveAuto( makeInputs( false, false, false, false ) ) == FramePacingState::Background );
    SW_EXPECT_TRUE( resolveAuto( makeInputs( false, false, true, false ) ) == FramePacingState::Minimized );
    SW_EXPECT_TRUE( resolveAuto( makeInputs( false, false, true, true ) ) == FramePacingState::Minimized );
}

// 시나리오는 대개 포커스 없는 창으로 돈다(여러 작업자 · CI). 그때도 배경 상한 · 최소화 대기 · 유휴 대기에 걸리면 안 된다.
SW_TEST_CASE( FramePacerTest, AutomationRunIsFullSpeedWithoutFocus )
{
    SW_EXPECT_TRUE( resolveAuto( makeInputs( true, false, false, false ) ) == FramePacingState::Automation );
    SW_EXPECT_TRUE( resolveAuto( makeInputs( true, false, true, false ) ) == FramePacingState::Automation );
    SW_EXPECT_TRUE( resolveAuto( makeInputs( true, true, true, false ) ) == FramePacingState::Automation );
    SW_EXPECT_TRUE( FramePacerTestAccess::resolve( makeInputs( true, false, false, false ), FramePacingRequest::Auto, FramePacer::kEditorIdleStabilityFrames ) == FramePacingState::Automation );
}

SW_TEST_CASE( FramePacerTest, ListenHostIsFullSpeedWithoutFocus )
{
    SW_EXPECT_TRUE( resolveAuto( makeInputs( false, true, false, false ) ) == FramePacingState::Server );
    SW_EXPECT_TRUE( resolveAuto( makeInputs( false, true, true, false ) ) == FramePacingState::Server );
}

// 에디터 멀티플레이의 자식 프로세스는 실행 인자(`-gv_framePacing=FullSpeed`)로 전속을 고른다 — 포커스 · 최소화 · 유휴와 상관없다.
SW_TEST_CASE( FramePacerTest, FullSpeedRequestPinsTheState )
{
    SW_EXPECT_TRUE( FramePacerTestAccess::resolve( makeInputs( false, false, false, false ), FramePacingRequest::FullSpeed, 0 ) == FramePacingState::FullSpeed );
    SW_EXPECT_TRUE( FramePacerTestAccess::resolve( makeInputs( false, false, true, false ), FramePacingRequest::FullSpeed, FramePacer::kEditorIdleStabilityFrames ) == FramePacingState::FullSpeed );
}

// 조용한 프레임이 이어져야 잔다 — 마지막 변화가 화면에 닿을 몫을 남긴다. 시나리오는 `WindowState` 로 자동화 중에도 이 상태를 본다.
SW_TEST_CASE( FramePacerTest, EditorIdleNeedsStableQuietFrames )
{
    const FramePacer::PacingInputs focused = makeInputs( false, false, false, true );
    SW_EXPECT_TRUE( FramePacerTestAccess::resolve( focused, FramePacingRequest::Auto, FramePacer::kEditorIdleStabilityFrames - 1 ) == FramePacingState::Foreground );
    SW_EXPECT_TRUE( FramePacerTestAccess::resolve( focused, FramePacingRequest::Auto, FramePacer::kEditorIdleStabilityFrames ) == FramePacingState::EditorIdle );
    SW_EXPECT_TRUE( FramePacerTestAccess::resolve( makeInputs( false, false, true, true ), FramePacingRequest::Auto, FramePacer::kEditorIdleStabilityFrames ) == FramePacingState::Minimized );
    SW_EXPECT_TRUE( FramePacerTestAccess::resolve( makeInputs( true, false, false, false ), FramePacingRequest::WindowState, FramePacer::kEditorIdleStabilityFrames ) == FramePacingState::EditorIdle );
}

/** @brief [FramePacerTest] 시나리오 실행은 포커스와 상관없이 전속이다 — 여러 프로세스의 빠르기는 프레임 장벽이 맞춘다 */
SW_TEST_CASE( FramePacerTest, AutomationRunsWithoutLimit )
{
    PacingRecordWindow window;
    FramePacer         pacer;
    pacer.markFrameStart();
    pacer.beginFrame( makeInputs( true, false, false, false ) );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<FramePacingState>( pacer, "_state" ) == FramePacingState::Automation );
    pacer.endFrame( window );
    SW_EXPECT_TRUE( window._frameStart == window._deadline );
}

SW_TEST_CASE( FramePacerTest, FrameDeadlineFollowsFrameRateLimit )
{
    constexpr MonotonicNanoseconds kStart{ 5 * constant::time::kNanosecondsPerSecond };
    SW_EXPECT_TRUE( kStart + Duration::fromSeconds( 1 ) / 30 == FramePacerTestAccess::computeFrameDeadline( kStart, 30 ) );
    SW_EXPECT_TRUE( kStart == FramePacerTestAccess::computeFrameDeadline( kStart, 0 ) );
    SW_EXPECT_TRUE( kStart == FramePacerTestAccess::computeFrameDeadline( kStart, -1 ) );
}

/**
 * @brief [FramePacerTest] 배경 상한 대기는 페이서가 스스로 자지 않고 창(`GenericWindow::waitForNextFrame`)에 맡긴다 — 웹은 메인 스레드를 재우면 브라우저가 멈춘다(감사 P-5).
 *        전속 상태도 창에 "기다릴 것 없음"(마감 = 시작)을 알려, 배경에서 미뤄 둔 다음 프레임 콜백을 되돌릴 수 있게 한다. 최소화는 창 메시지를 기다린다.
 */
SW_TEST_CASE( FramePacerTest, FrameWaitGoesThroughTheWindow )
{
    PacingRecordWindow window;
    FramePacer         pacer;

    pacer.markFrameStart();
    pacer.beginFrame( makeInputs( false, false, false, false ) );
    SW_REQUIRE_TRUE( test::ReflectedFieldRead::read<FramePacingState>( pacer, "_state" ) == FramePacingState::Background );
    pacer.endFrame( window );
    SW_EXPECT_EQUAL( 1u, window._frameWaitCount );
    SW_EXPECT_TRUE( window._deadline >= window._frameStart ); // 상한(gv_backgroundFrameRate)이 0 이면 같다

    pacer.markFrameStart();
    pacer.beginFrame( makeInputs( false, false, false, true ) );
    pacer.endFrame( window );
    SW_EXPECT_EQUAL( 2u, window._frameWaitCount );
    SW_EXPECT_TRUE( window._frameStart == window._deadline );

    pacer.beginFrame( makeInputs( false, false, true, false ) );
    pacer.endFrame( window );
    SW_EXPECT_EQUAL( 2u, window._frameWaitCount );
    SW_EXPECT_EQUAL( 1u, window._messageWaitCount );
}

/** @brief [FramePacerTest] 사용자 프레임 상한(`gv_frameRateLimit`)은 전경 · 리슨 호스트에 걸리고, 자동화에는 걸리지 않고, 배경은 제 상한을 쓴다 */
SW_TEST_CASE( FramePacerTest, UserFrameRateLimitHoldsForegroundAndListenHost )
{
    GlobalVariableManager&    variables   = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
    GlobalVariableInfo* const pLimit      = variables.findVariable( "gv_frameRateLimit" );
    GlobalVariableInfo* const pBackground = variables.findVariable( "gv_backgroundFrameRate" );
    SW_REQUIRE_NOT_NULL( pLimit );
    SW_REQUIRE_NOT_NULL( pBackground );
    const test::ScopedGlobalVariableValue limit{ *pLimit, "60" };
    const test::ScopedGlobalVariableValue background{ *pBackground, "20" };
    SW_REQUIRE_TRUE( limit.isApplied() && background.isApplied() );

    const struct
    {
        FramePacer::PacingInputs _inputs;
        int32                    _limit;
    } arrCase[] = {
        {makeInputs( false, false, false, true ), 60}, // 전경
        {makeInputs( false, true, false, false ), 60}, // 리슨 호스트
        {makeInputs( false, false, false, false ), 20}, // 배경
        { makeInputs( true, false, false, true ), 0 }, // 자동화
    };
    for ( const auto& testCase : arrCase )
    {
        PacingRecordWindow window;
        FramePacer         pacer;
        pacer.markFrameStart();
        pacer.beginFrame( testCase._inputs );
        pacer.endFrame( window );
        SW_EXPECT_TRUE( window._deadline == FramePacerTestAccess::computeFrameDeadline( window._frameStart, testCase._limit ) );
    }
}

SW_TEST_FILE_END()
