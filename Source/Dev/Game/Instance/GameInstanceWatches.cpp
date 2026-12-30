/**
 * @file GameInstanceWatches.cpp
 * @brief `GameInstance` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 세이브 찍기 시간은 프레임 프로파일러 구간을 읽는 개발 전용 측정 값이라 런타임 형식에 두지 않는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Game/Framework/Runtime/Instance/GameInstance.h"

namespace sw
{
    namespace
    {
        struct GameInstanceWatchesInternal
        {
            /**
             * @brief 감시 값 `Save.CaptureMs` · `Save.CapturePeakMs` 입니다 — 세이브 찍기 구간의 마지막 프레임 시간 · 측정 창 p100(밀리초).
             * @details 읽기 규칙은 `AutomationWatchUtil::tryGetScopeMilliseconds` 다.
             */
            template <bool bPeak>
            [[nodiscard]] static bool tryGetCaptureMilliseconds( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return AutomationWatchUtil::tryGetScopeMilliseconds( GameInstance::kSaveCaptureScopeName, bPeak, outValue );
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( saveCaptureMs, "Save.CaptureMs",
                         "Game-thread milliseconds of the save-game capture in the last profiled frame (profiler scope GT.Save.capture; no value while the profiler is off)",
                         &GameInstanceWatchesInternal::tryGetCaptureMilliseconds<false>, Simulation, AutomationWatchTrait::Measured );
    SW_AUTOMATION_WATCH( saveCapturePeakMs, "Save.CapturePeakMs",
                         "Longest save-game capture in game-thread milliseconds over the profiler window (p100 of GT.Save.capture; no value while the profiler is off)",
                         &GameInstanceWatchesInternal::tryGetCaptureMilliseconds<true>, Simulation, AutomationWatchTrait::Measured );
} // namespace sw
