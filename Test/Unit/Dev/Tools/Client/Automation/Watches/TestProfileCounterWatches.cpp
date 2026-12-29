// ProfileCounterWatchesTest — 프로파일 감시 값(`Profile.Count` · `Profile.ScopeCalls`)이 등록되지 않은 이름과 GPU 프레임이 읽히지 않은 창을 0 으로 읽지 않는다(nogpu).
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestProfileCounterWatches )

using namespace sw;

/**
 * @brief [ProfileCounterWatchesTest] 등록된 구간 이름은 값을 내고, 등록되지 않은 이름(오타)은 값 없음이라 그 이름에 건 상한 단언이 진다
 * @details 변이: 이름을 못 찾을 때 0 으로 성공하면 오타 이름 읽기가 true 가 된다.
 */
SW_TEST_CASE( ProfileCounterWatchesTest, UnknownNameHasNoValue )
{
    (void)engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().registerScope( "ProfileCounterWatchesTest.Known" );
    for ( const utf8* pWatchName : { "Profile.ScopeCalls", "Profile.Count" } )
    {
        const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( pWatchName );
        SW_REQUIRE_NOT_NULL( pWatch );
        AutomationWatchValue value;
        SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( nullptr, {}, "ProfileCounterWatchesTest.Known" ), value ) );
        SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( nullptr, {}, "ProfileCounterWatchesTest.Knwon" ), value ) );
    }
}

/**
 * @brief [ProfileCounterWatchesTest] GPU 구간은 GPU 프레임이 읽힌 창에서만 값을 낸다 — 읽힌 것이 없는 창은 값 없음이라 `equals="0"` 이 통과하지 않고 `<WaitUntil>` 이 기다린다
 * @details 변이: 읽힌 GPU 프레임이 없는 창을 0 으로 읽으면 첫 읽기가 true 가 된다.
 */
SW_TEST_CASE( ProfileCounterWatchesTest, GPUScopeHasNoValueUntilFrameIsReadBack )
{
    const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( "Profile.ScopeCalls" );
    SW_REQUIRE_NOT_NULL( pWatch );
    FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
    const uint32            ranSlot  = profiler.registerScope( "ProfileCounterWatchesTest.GPURan", &ProfileStatGroup::kGPUPass );
    (void)profiler.registerScope( "ProfileCounterWatchesTest.GPUSkipped", &ProfileStatGroup::kGPUPass );
    const AutomationWatchQuery skipped = AutomationWatchQuery::make( nullptr, {}, "ProfileCounterWatchesTest.GPUSkipped" );
    AutomationWatchValue       value;
    FrameProfilerEnableRequest request; // 창은 켜져 있을 때만 접힌다
    request.set( profiler, true );

    profiler.endFrame(); // 앞선 케이스가 접지 않고 남긴 표본을 비운다(엔진의 프로파일러를 함께 쓴다)
    profiler.endFrame(); // 타임스탬프가 읽히지 않은 창
    SW_EXPECT_FALSE( AutomationWatchRegistry::read( *pWatch, skipped, value ) );

    profiler.addSample( ranSlot, 1000 ); // 읽힌 프레임 — 다른 패스만 돌았다
    profiler.endFrame();
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, skipped, value ) );
    SW_EXPECT_NEAR( 0.0, value._number, 0.0 );
    SW_EXPECT_TRUE( AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( nullptr, {}, "ProfileCounterWatchesTest.GPURan" ), value ) );
    SW_EXPECT_NEAR( 1.0, value._number, 0.0 );

    profiler.endFrame(); // 뒤 케이스에 읽힌 창을 남기지 않는다
    request.set( profiler, false );
}

SW_TEST_FILE_END()
