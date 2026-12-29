/**
 * @file ProfileCounterWatches.cpp
 * @brief 프로파일 카운터의 자동화 감시 값 `Profile.Count`(key = 카운터 이름, 마지막으로 접힌 프레임의 합)입니다.
 * @details 측정 시나리오가 `SW_PROFILE_COUNT` 카운터(`RT.Draw.indirectCalls` · `RT.RHI.dispatches` 같은)를 `<Store>` 로 로그에 남기거나 `<Expect>` 로 상한을 거는 자리다.
 *          카운터는 프로파일러 계측이 켜졌을 때만 쌓인다(`gpu.timings on` 이 켠다) — 꺼져 있으면 0 이다. 언리얼 `stat` 카운터를 Gauntlet 이 읽는 자리와 같다.
 *          시나리오 실행(결정적 정책)에서 창 하나는 렌더 프레임 하나다(`Engine::Frame::endProfiler`). 계측을 켠 프레임의 창만 그때 그리던 패킷의 뒷부분이 섞인다.
 *          GPU 구간(`GPU.<패스>`)은 끝난 프레임의 타임스탬프가 읽힌 창에만 값이 있다 — 몇 프레임 늦고, 읽히지 않는 프레임도 있다(`IRHIDevice::readTimestamps`).
 *          그래서 프레임 수를 세어 `<Expect>` 로 읽지 않고 `<WaitUntil>` 로 읽힌 창을 기다린다(`atLeast` 도 `equals="0"` 도).
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        struct ProfileCounterWatchesInternal
        {
            /** @brief 지난 창에 GPU 타임스탬프 프레임이 읽혔으면 true 입니다 — GPU 장치 구간(패스 · 컴퓨트 · 프레임 합계) 가운데 표본을 받은 것이 있다. 감시 값을 읽을 때만 돈다. */
            [[nodiscard]] static bool wasGPUFrameReadBack( const FrameProfilerSubsystem& profiler )
            {
                const uint32 scopeCount = profiler.getScopeCount();
                for ( uint32 slot = 0; slot < scopeCount; ++slot )
                {
                    if ( profiler.getScopeDevice( slot ) == ProfileDevice::GPU && profiler.getLastFrameCount( slot ) > 0 )
                        return true;
                }
                return false;
            }

            /**
             * @brief 이름이 @p query 의 key 이고 종류가 @p bCounter 인 칸의 지난 프레임 값을 @p readFunction 로 읽습니다. 그 이름이 등록되지 않았으면 false 입니다.
             * @details 시간 구간(`SW_PROFILE_SCOPE`)과 카운터는 이름 공간을 나누지 않으므로 종류도 맞춰 찾는다. 카운터 표지(`isCounterScope`)는 계측이 켜진 채 처음 셀 때
             *          서므로, 이름은 있는데 종류가 다르면 아직 세지 않은 칸으로 보고 0 이다. 등록되지 않은 이름을 0 으로 읽으면 오타 낸 이름에 건 상한이 늘 통과한다.
             */
            template <typename FnRead>
            [[nodiscard]] static bool tryGetSlot( const AutomationWatchQuery& query, bool bCounter, FnRead&& readFunction, AutomationWatchValue& outValue )
            {
                const FrameProfilerSubsystem* const pProfiler = engine::EngineScopeUtil::findSubsystem<FrameProfilerSubsystem>();
                if ( pProfiler == nullptr )
                    return false;
                bool         bNameKnown = false;
                const uint32 scopeCount = pProfiler->getScopeCount();
                for ( uint32 slot = 0; slot < scopeCount; ++slot )
                {
                    const utf8* pName = pProfiler->findScopeName( slot );
                    if ( pName == nullptr || string_view( pName ) != string_view( query._key ) )
                        continue;
                    bNameKnown = true;
                    if ( pProfiler->isCounterScope( slot ) != bCounter )
                        continue;
                    // GPU 프레임이 읽히지 않은 창의 0 은 "패스가 돌지 않았다" 가 아니다. 0 으로 내면 `equals="0"` 이 그 창에서 통과하고 `atLeast` 는 돈 패스를 두고 진다.
                    if ( pProfiler->getScopeDevice( slot ) == ProfileDevice::GPU && wasGPUFrameReadBack( *pProfiler ) == false )
                    {
                        outValue.setText( "no GPU frame was read back in the last profile window - wait for one with <WaitUntil>" );
                        return false;
                    }
                    outValue.setNumber( readFunction( *pProfiler, slot ) );
                    return true;
                }
                if ( bNameKnown == false )
                {
                    outValue.setText( "no profile scope or counter has registered this key - check the name, or wait until its code has run" );
                    return false;
                }
                outValue.setNumber( 0.0 );
                return true;
            }
            /** @brief 카운터의 지난 프레임 합입니다. */
            [[nodiscard]] static bool tryGetCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryGetSlot( query, true, []( const FrameProfilerSubsystem& profiler, uint32 slot )
                { return static_cast<float64>( profiler.getLastFrameCount( slot ) ); }, outValue );
            }
            /** @brief 시간 구간의 지난 프레임 합(마이크로초)입니다. 잠금 대기(`RT.Bindless.lockWait`)처럼 드물게 열리는 구간을 시나리오가 남긴다. */
            [[nodiscard]] static bool tryGetScopeMicroseconds( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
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
                               &ProfileCounterWatchesInternal::tryGetScopeMicroseconds, false, true, Render );
    SW_AUTOMATION_QUERY_WATCH( profileScopeCalls, "Profile.ScopeCalls", "Last folded frame's number of times the profile time scope named key opened (0 while the profiler is off - gpu.timings on)",
                               &ProfileCounterWatchesInternal::tryGetScopeCalls, false, true, Render );
} // namespace sw
