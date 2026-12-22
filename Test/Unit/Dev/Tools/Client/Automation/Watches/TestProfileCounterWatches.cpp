// ProfileCounterWatchesTest — 프로파일 감시 값(`Profile.Count` · `Profile.ScopeCalls`)이 등록되지 않은 이름을 0 으로 읽지 않는다(nogpu).
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestProfileCounterWatches )

using namespace sw;

/**
 * @brief [ProfileCounterWatchesTest] 등록된 구간 이름은 값을 내고, 등록되지 않은 이름(오타)은 값 없음이라 그 이름에 건 상한 단언이 진다
 * @details 변이: 이름을 못 찾을 때 0 으로 성공하면 오타 이름 읽기가 true 가 된다.
 */
SW_TEST_CASE( ProfileCounterWatchesTest, UnknownNameHasNoValue )
{
    (void)engine::getSubsystem<FrameProfilerSubsystem>().registerScope( "ProfileCounterWatchesTest.Known" );
    for ( const utf8* pWatchName : { "Profile.ScopeCalls", "Profile.Count" } )
    {
        const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( pWatchName );
        SW_REQUIRE_NOT_NULL( pWatch );
        AutomationWatchValue value;
        SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( nullptr, {}, "ProfileCounterWatchesTest.Known" ), value ) );
        SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( nullptr, {}, "ProfileCounterWatchesTest.Knwon" ), value ) );
    }
}

SW_TEST_FILE_END()
