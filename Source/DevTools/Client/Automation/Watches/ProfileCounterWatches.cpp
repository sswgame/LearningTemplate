/**
 * @file ProfileCounterWatches.cpp
 * @brief 프로파일 카운터의 자동화 감시 값 `Profile.Count`(key = 카운터 이름, 마지막으로 접힌 프레임의 합)입니다.
 * @details 측정 시나리오가 `SW_PROFILE_COUNT` 카운터(`RT.Draw.indirectCalls` · `RT.RHI.dispatches` 같은)를 `<Store>` 로 로그에 남기거나 `<Expect>` 로 상한을 거는 자리다.
 *          카운터는 프로파일러 계측이 켜졌을 때만 쌓인다(`gpu.timings on` 이 켠다) — 꺼져 있으면 0 이다. 언리얼 `stat` 카운터를 Gauntlet 이 읽는 자리와 같다.
 */
#include "pch.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        struct ProfileCounterWatchesInternal
        {
            /** @brief 이름이 @p query 의 key 인 카운터의 지난 프레임 합입니다. 아직 한 번도 세지 않은 카운터(등록 전)는 0 입니다. */
            [[nodiscard]] static bool readCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const FrameProfilerSubsystem* const pProfiler = engine::findSubsystem<FrameProfilerSubsystem>();
                if ( pProfiler == nullptr )
                    return false;
                const uint32 scopeCount = pProfiler->getScopeCount();
                for ( uint32 slot = 0; slot < scopeCount; ++slot )
                {
                    const utf8* pName = pProfiler->findScopeName( slot );
                    if ( pName == nullptr || pProfiler->isCounterScope( slot ) == false || string_view( pName ) != string_view( query._key ) )
                        continue;
                    outValue.setNumber( static_cast<float64>( pProfiler->getLastFrameCount( slot ) ) );
                    return true;
                }
                outValue.setNumber( 0.0 ); // 카운터는 처음 세는 때 등록된다 — 그 자리를 아직 지나지 않았다
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( profileCount, "Profile.Count", "Last folded frame's sum of the profile counter named key (0 while the profiler is off - gpu.timings on)", &ProfileCounterWatchesInternal::readCount, false, true );
} // namespace sw
