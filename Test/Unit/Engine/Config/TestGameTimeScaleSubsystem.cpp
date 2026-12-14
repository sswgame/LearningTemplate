// GameTimeScaleTest — 정지 요청의 소유 · 겹침 · 넘친 풀기와, 시간을 함께 쓰는 동안 플레이어 정지가 듣지 않는 것(nogpu).
#include "pch.h"

#include "Core/String/StringUtil.h"
#include "Engine/Base/GameTimeScaleSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGameTimeScaleSubsystem )

using namespace sw;

/** @brief [GameTimeScaleTest] 요청은 쌓이고, 구독이 사라지면 풀린다 — 겹친 요청은 하나가 풀려도 멈춰 있다 */
SW_TEST_CASE( GameTimeScaleTest, PauseRequestsStackAndEndWithTheirOwner )
{
    GameTimeScaleSubsystem timeScale;
    Subscription           menu = timeScale.addPauseRequest( GamePauseReason::Player );
    {
        const Subscription photoMode = timeScale.addPauseRequest( GamePauseReason::Player );
        SW_EXPECT_EQUAL( 2u, timeScale.getPauseRequestCount() );
    }
    SW_EXPECT_TRUE( timeScale.isPaused() );
    menu.reset();
    SW_EXPECT_FALSE( timeScale.isPaused() );
    SW_EXPECT_EQUAL( 0u, timeScale.getPauseRequestCount() );
}

/** @brief [GameTimeScaleTest] 네트워크 세션이 시간을 함께 쓰는 동안 플레이어 정지는 듣지 않고 호스트 붙잡기는 듣는다. 세션이 끝나면 남은 요청이 다시 듣는다 */
SW_TEST_CASE( GameTimeScaleTest, SharedWorldTimeIgnoresPlayerPause )
{
    GameTimeScaleSubsystem timeScale;
    const Subscription     menu    = timeScale.addPauseRequest( GamePauseReason::Player );
    Subscription           session = timeScale.shareWorldTime();
    SW_EXPECT_FALSE( timeScale.isPaused() );
    {
        const Subscription hold = timeScale.addPauseRequest( GamePauseReason::Host );
        SW_EXPECT_TRUE( timeScale.isPaused() );
    }
    SW_EXPECT_FALSE( timeScale.isPaused() );
    session.reset();
    SW_EXPECT_TRUE( timeScale.isPaused() );
}

/** @brief [GameTimeScaleTest] 자식 역할: 0 인 요청 수를 한 번 더 푼다. 0xFFFFFFFF 로 돌지 않고 멈춰야 한다. */
SW_TEST_CHILD_ROLE( GameTimeScaleTest, ReleaseBelowZeroChild )
{
    atomic<uint32> count{ 0 };
    GameTimeScaleSubsystem::releaseCount( count, "probe request" );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [GameTimeScaleTest] 건 것보다 많이 풀면 정지가 영영 걸린 채로 남지 않고 프로세스가 멈춘다 */
SW_TEST_CASE( GameTimeScaleTest, ReleasingMoreThanAddedStops, ._tags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::runChildRole( "GameTimeScaleTest.ReleaseBelowZeroChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "probe request is released more often than it was added" ), child.getOutputTail() );
}

SW_TEST_FILE_END()
