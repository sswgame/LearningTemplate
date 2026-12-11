/**
 * @file GPUTimingWatches.cpp
 * @brief GPU 시간의 자동화 감시 값 `GPU.FrameMs`(프레임의 첫 명령부터 마지막 패스 끝까지)입니다.
 * @details 시나리오 · 통합 측정만 읽는 값이라 타임라인 TU 가 아니라 이 파일에 둔다(`FrameFogWatches.cpp` 와 같은 모양). 값은 `GPUPassTimeline` 이 프로파일러에 넣은 것이다 —
 *          프로파일러 계측이 꺼져 있으면 타임스탬프를 쓰지 않아 0 이다(`gpu.timings on` 이 켠다).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Frame/Timeline/GPUTimingRow.h"

namespace sw
{
    namespace
    {
        struct GPUTimingWatchesInternal
        {
            [[nodiscard]] static bool tryGetFrameMilliseconds( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const FrameProfilerSubsystem* const pProfiler = engine::findSubsystem<FrameProfilerSubsystem>();
                return pProfiler != nullptr && GPUTimingRow::tryFindFrameMilliseconds( *pProfiler, outValue );
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( gpuFrameMs, "GPU.FrameMs", "GPU time of the last measured frame in milliseconds (0 while the profiler is off - gpu.timings on)", &GPUTimingWatchesInternal::tryGetFrameMilliseconds, Render );
} // namespace sw
