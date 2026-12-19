/**
 * @file GameInstanceWatches.cpp
 * @brief `GameInstance` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 세이브 찍기 시간은 프레임 프로파일러 구간을 읽는 개발 전용 측정 값이라 런타임 형식에 두지 않는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Profiling/FrameProfilerSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"

namespace sw
{
    namespace
    {
        struct GameInstanceWatchesInternal
        {
            /** @brief `Save.CapturePeakMs` 가 읽는 백분위입니다 — p100(창 안 최대). */
            static constexpr uint32 kPeakPercent = 100;

            /**
             * @brief 감시 값 `Save.CaptureMs` · `Save.CapturePeakMs` 입니다 — 세이브 찍기 구간의 마지막 프레임 시간 · 측정 창 p100(밀리초).
             * @details 프로파일러가 없거나 꺼져 있으면 값이 없다(`Scene.ComponentTickMs` 와 같은 길). 마지막 프레임 값은 찍은 프레임이 지나면 0 이다.
             */
            template <bool bPeak>
            [[nodiscard]] static bool tryGetCaptureMilliseconds( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                FrameProfilerSubsystem* const pProfiler = game::findSubsystem<FrameProfilerSubsystem>();
                if ( pProfiler == nullptr || pProfiler->isEnabled() == false )
                    return false;
                const uint32 slot  = pProfiler->registerScope( GameInstance::kSaveCaptureScopeName );
                const uint64 nanos = bPeak ? pProfiler->getPercentileNanos( slot, kPeakPercent ) : pProfiler->getLastFrameNanos( slot );
                outValue           = static_cast<float64>( nanos ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_MEASURED_WATCH( saveCaptureMs, "Save.CaptureMs", "Game-thread milliseconds of the save-game capture in the last profiled frame (profiler scope GT.Save.capture; no value while the profiler is off)",
                                  &GameInstanceWatchesInternal::tryGetCaptureMilliseconds<false>, Simulation );
    SW_AUTOMATION_MEASURED_WATCH( saveCapturePeakMs, "Save.CapturePeakMs", "Longest save-game capture in game-thread milliseconds over the profiler window (p100 of GT.Save.capture; no value while the profiler is off)",
                                  &GameInstanceWatchesInternal::tryGetCaptureMilliseconds<true>, Simulation );
} // namespace sw
