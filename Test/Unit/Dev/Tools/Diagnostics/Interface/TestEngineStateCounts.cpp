// EngineStateCountsTest — 테스트 케이스 · 시나리오가 흘린 것을 찾는 수가 건 만큼 늘고 푼 만큼 준다(nogpu).
#include "pch.h"

#include "Dev/Tools/Diagnostics/Interface/EngineStateCounts.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEngineStateCounts )

using namespace sw;

/** @brief [EngineStateCountsTest] 정지 요청은 까닭을 가리지 않고 세며, 시간을 함께 쓰는 동안 듣지 않는 요청도 센다 */
SW_TEST_CASE( EngineStateCountsTest, PauseRequestsAreCountedForEveryReason )
{
    GameTimeScaleSubsystem timeScale;
    const Subscription     session = timeScale.shareWorldTime();
    {
        const Subscription menu = timeScale.addPauseRequest( GamePauseReason::Player );
        const Subscription hold = timeScale.addPauseRequest( GamePauseReason::Host );
        SW_EXPECT_EQUAL( 2u, EngineStateCounts::countPauseRequests( timeScale ) );
    }
    SW_EXPECT_EQUAL( 0u, EngineStateCounts::countPauseRequests( timeScale ) );
}

SW_TEST_FILE_END()
