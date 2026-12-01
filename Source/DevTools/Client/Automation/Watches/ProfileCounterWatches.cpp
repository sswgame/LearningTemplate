/**
 * @file ProfileCounterWatches.cpp
 * @brief 프로파일 카운터의 자동화 감시 값 `Profile.Count`(key = 카운터 이름, 마지막으로 접힌 프레임의 합)입니다.
 * @details 측정 시나리오가 `SW_PROFILE_COUNT` 카운터(`RT.Draw.indirectCalls` · `RT.RHI.dispatches` 같은)를 `<Store>` 로 로그에 남기거나 `<Expect>` 로 상한을 거는 자리다.
 *          카운터는 프로파일러 계측이 켜졌을 때만 쌓인다(`gpu.timings on` 이 켠다) — 꺼져 있으면 0 이다. 언리얼 `stat` 카운터를 Gauntlet 이 읽는 자리와 같다.
 */
#include "pch.h"

#include "Core/Foundation/Constants.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        struct ProfileCounterWatchesInternal
        {
            /**
             * @brief 이름이 @p query 의 key 이고 종류가 @p bCounter 인 칸의 지난 프레임 값을 @p fnRead 로 읽습니다. 아직 한 번도 지나지 않은 칸(등록 전)은 0 입니다.
             * @details 시간 구간(`SW_PROFILE_SCOPE`)과 카운터는 이름 공간을 나누지 않으므로 종류도 맞춰 찾는다.
             */
            template <typename FnRead>
            [[nodiscard]] static bool tryGetSlot( const AutomationWatchQuery& query, bool bCounter, FnRead&& fnRead, AutomationWatchValue& outValue )
            {
                const FrameProfilerSubsystem* const pProfiler = engine::findSubsystem<FrameProfilerSubsystem>();
                if ( pProfiler == nullptr )
                    return false;
                const uint32 scopeCount = pProfiler->getScopeCount();
                for ( uint32 slot = 0; slot < scopeCount; ++slot )
                {
                    const utf8* pName = pProfiler->findScopeName( slot );
                    if ( pName == nullptr || pProfiler->isCounterScope( slot ) != bCounter || string_view( pName ) != string_view( query._key ) )
                        continue;
                    outValue.setNumber( fnRead( *pProfiler, slot ) );
                    return true;
                }
                outValue.setNumber( 0.0 ); // 칸은 처음 지나는 때 등록된다. 그 자리를 아직 지나지 않았다
                return true;
            }
            /** @brief 카운터의 지난 프레임 합입니다. */
            [[nodiscard]] static bool tryGetCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetSlot( query, true, []( const FrameProfilerSubsystem& profiler, uint32 slot )
                { return static_cast<float64>( profiler.getLastFrameCount( slot ) ); }, outValue );
            }
            /** @brief 시간 구간의 지난 프레임 합(마이크로초)입니다. 잠금 대기(`RT.Bindless.lockWait`)처럼 드물게 열리는 구간을 시나리오가 남긴다. */
            [[nodiscard]] static bool tryGetScopeMicros( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetSlot( query, false, []( const FrameProfilerSubsystem& profiler, uint32 slot )
                { return static_cast<float64>( profiler.getLastFrameNanos( slot ) ) / constant::time::kNanosecondsPerMicrosecond; }, outValue );
            }
            /** @brief 시간 구간이 지난 프레임에 열린 횟수입니다. */
            [[nodiscard]] static bool tryGetScopeCalls( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetSlot( query, false, []( const FrameProfilerSubsystem& profiler, uint32 slot )
                { return static_cast<float64>( profiler.getLastFrameCount( slot ) ); }, outValue );
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( profileCount, "Profile.Count", "Last folded frame's sum of the profile counter named key (0 while the profiler is off - gpu.timings on)", &ProfileCounterWatchesInternal::tryGetCount, false, true, Render );
    SW_AUTOMATION_QUERY_WATCH( profileScopeMicros, "Profile.ScopeMicros", "Last folded frame's total microseconds of the profile time scope named key (0 while the profiler is off - gpu.timings on)",
                               &ProfileCounterWatchesInternal::tryGetScopeMicros, false, true, Render );
    SW_AUTOMATION_QUERY_WATCH( profileScopeCalls, "Profile.ScopeCalls", "Last folded frame's number of times the profile time scope named key opened (0 while the profiler is off - gpu.timings on)",
                               &ProfileCounterWatchesInternal::tryGetScopeCalls, false, true, Render );
} // namespace sw
