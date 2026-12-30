// ServerDebugControlTest — 전용 서버 개발 조종의 일시정지 · 한 걸음 셈(nogpu). 개발 콘솔은 세우고 디버그 채널은 세우지 않는다.
// 틱 상한 종료(`-gv_serverExitAfterTicks`)는 프로세스에 하나인 종료 신호를 걸므로 격리(자식 프로세스)로 돈다.
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Host/ServerDebugControl.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Engine/Network/Server/ShutdownSignal.h"
#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Server/ShutdownSignalTestAccess.h"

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
            : _control{ make_unique<ServerDebugControl>( SW_DELEGATE_METHOD( ServerTickCountDelegate, &ControlFixture::getTickCount, this ) ) }
        {
            _control->startConsole();
        }

        uint64 getTickCount() { return _tickCount; }

        /** @brief 틱 하나를 끝냅니다. */
        void finishTick()
        {
            ++_tickCount;
            _control->onTickFinished();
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
    SW_EXPECT_LOG( "DevCommand.Failed" );
    ControlFixture fixture;
    SW_EXPECT_TRUE( fixture._control->executeCommand( "step 0" ) ); // 받았고 경고로 알렸다
    SW_EXPECT_FALSE( fixture._control->isPaused() );
    SW_EXPECT_TRUE( fixture._control->executeCommand( "step x" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );
    SW_EXPECT_TRUE( fixture._control->executeCommand( "step -2" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );

    SW_EXPECT_TRUE( fixture._control->executeCommand( "stepper" ) ); // 콘솔이 모르는 명령이라 답한다
    SW_EXPECT_TRUE( fixture._control->executeCommand( "paused" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );
}

/** @brief [ServerDebugControlTest] 루프 명령은 등록 줄에서 나온다 — 종료 도움말에 붙는 글이 사용법 글을 모두 담고, 콘솔을 내리면 받지 않는다 */
SW_TEST_CASE( ServerDebugControlTest, LoopCommandsComeFromTheirRegistrations )
{
    ControlFixture fixture;
    const string   suffix = fixture._control->getHelpSuffix();
    SW_EXPECT_TRUE_MSG( suffix.find( "pause | resume | step [<ticks>] | " ) != string::npos, suffix );

    fixture._control->stopConsole();
    SW_EXPECT_FALSE( fixture._control->executeCommand( "pause" ) );
    SW_EXPECT_FALSE( fixture._control->isPaused() );
}

/** @brief [ServerDebugControlTest] 틱 상한은 그 수의 틱을 끝낸 뒤에 종료를 요청한다 — 하나 모자란 틱에서는 요청하지 않는다 */
SW_TEST_CASE( ServerDebugControlTest, TickLimitRequestsShutdownAfterTheLastTick, ._timeout = Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    GlobalVariableInfo* const pTickLimit = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_serverExitAfterTicks" );
    SW_REQUIRE_NOT_NULL( pTickLimit );
    const test::ScopedGlobalVariableValue tickLimit{ *pTickLimit, "2" };
    SW_REQUIRE_TRUE( tickLimit.isApplied() );

    ControlFixture fixture;
    fixture.finishTick();
    SW_EXPECT_FALSE( ShutdownSignalTestAccess::isRequested() );
    fixture.finishTick();
    SW_EXPECT_TRUE( ShutdownSignal::getRequestedCause() == ShutdownCause::TickLimit );
}

SW_TEST_FILE_END()
