// ServerDebugControlTest — 전용 서버 개발 조종의 일시정지 · 한 걸음 셈(nogpu). 개발 콘솔과 디버그 채널은 세우지 않는다(루프 명령은 콘솔 없이 처리된다).
// 틱 상한 종료(`-gv_serverExitAfterTicks`)는 프로세스에 하나인 종료 신호를 걸므로 격리(자식 프로세스)로 돈다.
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/Module/IServerDebugControl.h"

#include "Foundation/Process/ShutdownSignal.h"
#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    // 구현 형식은 `Dev/Tools/Host/ServerDebugControl.cpp` 안에 있다 — 개발 계층(`DevToolsModule.cpp`)과 같은 선언으로 만든다.
    unique_ptr<IServerDebugControl> createServerDebugControl( const ServerTickCountDelegate& tickCount );
} // namespace sw

SW_TEST_FILE_BEGIN( TestServerDebugControl )

using namespace sw;

namespace
{
    /** @brief 틱 번호를 케이스의 지역 값에서 읽는 조종 하나입니다. */
    struct ControlFixture
    {
        uint64                          _tickCount{ 0 };
        unique_ptr<IServerDebugControl> _control;

        ControlFixture()
            : _control{ createServerDebugControl( SW_DELEGATE_METHOD( ServerTickCountDelegate, &ControlFixture::getTickCount, this ) ) }
        {
        }

        uint64 getTickCount() { return _tickCount; }

        /** @brief 틱 하나를 끝냅니다. */
        void finishTick()
        {
            ++_tickCount;
            _control->onTickFinished( ScopedMemoryTag{ MemoryTag::EngineMisc } );
        }
    };
} // namespace

/** @brief [ServerDebugControlTest] `step N` 은 멈춘 채 N 틱만 돌고 다시 붙잡는다 — 도는 중의 `step` 은 멈추고 한 틱만 돈다 */
SW_TEST_CASE( ServerDebugControlTest, StepRunsExactlyTheRequestedTicks )
{
    ControlFixture fixture;
    SW_EXPECT_FALSE( fixture._control->isPaused() );
    SW_EXPECT_FALSE( fixture._control->isHoldingTick() );

    SW_EXPECT_TRUE( fixture._control->executeCommand( "pause" ) );
    SW_EXPECT_TRUE( fixture._control->isPaused() );
    SW_EXPECT_TRUE( fixture._control->isHoldingTick() );

    SW_EXPECT_TRUE( fixture._control->executeCommand( "step 3" ) );
    SW_EXPECT_TRUE( fixture._control->isPaused() );
    SW_EXPECT_FALSE( fixture._control->isHoldingTick() );
    fixture.finishTick();
    fixture.finishTick();
    SW_EXPECT_FALSE( fixture._control->isHoldingTick() ); // 한 틱이 남았다
    fixture.finishTick();
    SW_EXPECT_TRUE( fixture._control->isHoldingTick() );

    SW_EXPECT_TRUE( fixture._control->executeCommand( "resume" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );
    fixture.finishTick(); // 도는 중의 틱은 걸음 수를 건드리지 않는다
    SW_EXPECT_FALSE( fixture._control->isHoldingTick() );

    SW_EXPECT_TRUE( fixture._control->executeCommand( "step" ) ); // 수를 적지 않으면 한 틱이다
    SW_EXPECT_TRUE( fixture._control->isPaused() );
    SW_EXPECT_FALSE( fixture._control->isHoldingTick() );
    fixture.finishTick();
    SW_EXPECT_TRUE( fixture._control->isHoldingTick() );
}

/** @brief [ServerDebugControlTest] `resume` · `pause` 는 남은 걸음을 지운다 — 앞의 `step 5` 가 뒤의 일시정지 뒤에 이어 돌지 않는다 */
SW_TEST_CASE( ServerDebugControlTest, ResumeAndPauseDropPendingSteps )
{
    ControlFixture fixture;
    SW_EXPECT_TRUE( fixture._control->executeCommand( "step 5" ) );
    SW_EXPECT_TRUE( fixture._control->executeCommand( "resume" ) );
    SW_EXPECT_TRUE( fixture._control->executeCommand( "pause" ) );
    SW_EXPECT_TRUE( fixture._control->isHoldingTick() );

    SW_EXPECT_TRUE( fixture._control->executeCommand( "step 5" ) );
    SW_EXPECT_TRUE( fixture._control->executeCommand( "pause" ) );
    SW_EXPECT_TRUE( fixture._control->isHoldingTick() );
}

/** @brief [ServerDebugControlTest] 틀린 걸음 수는 받은 명령이지만 상태를 바꾸지 않고, `step` 으로 시작하는 다른 낱말은 루프 명령이 아니다 */
SW_TEST_CASE( ServerDebugControlTest, InvalidStepCountChangesNothing )
{
    SW_EXPECT_LOG( "Server.StepTakesPositiveTick" );
    ControlFixture fixture;
    SW_EXPECT_TRUE( fixture._control->executeCommand( "step 0" ) ); // 받았고 경고로 알렸다
    SW_EXPECT_FALSE( fixture._control->isPaused() );
    SW_EXPECT_TRUE( fixture._control->executeCommand( "step x" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );
    SW_EXPECT_TRUE( fixture._control->executeCommand( "step -2" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );

    // 콘솔을 세우지 않았으니 루프 명령이 아닌 줄은 처리하지 못했다고 답한다.
    SW_EXPECT_FALSE( fixture._control->executeCommand( "stepper" ) );
    SW_EXPECT_FALSE( fixture._control->executeCommand( "paused" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );
}

/** @brief [ServerDebugControlTest] 틱 상한은 그 수의 틱을 끝낸 뒤에 종료를 요청한다 — 하나 모자란 틱에서는 요청하지 않는다 */
SW_TEST_CASE( ServerDebugControlTest, TickLimitRequestsShutdownAfterTheLastTick, ._timeout = Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    GlobalVariableInfo* const pTickLimit = engine::getSubsystem<GlobalVariableManager>().findVariable( "gv_serverExitAfterTicks" );
    SW_REQUIRE_NOT_NULL( pTickLimit );
    const test::ScopedGlobalVariableValue tickLimit{ *pTickLimit, "2" };
    SW_REQUIRE_TRUE( tickLimit.isApplied() );

    ControlFixture fixture;
    fixture.finishTick();
    SW_EXPECT_FALSE( ShutdownSignal::isRequested() );
    fixture.finishTick();
    SW_EXPECT_TRUE( ShutdownSignal::getRequestedCause() == ShutdownCause::TickLimit );
}

SW_TEST_FILE_END()
