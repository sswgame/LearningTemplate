/**
 * @file ProfilerTraceWatches.cpp
 * @brief 긴 캡처(`TraceRecorder`)의 자동화 감시 값 `Profiler.TraceRecording` 입니다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Tools/Profiling/ProfilerLaunchSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `Profiler.TraceRecording` 입니다. 긴 캡처(`profile.trace record`)가 아직 모으는 중이면 1 입니다. */
        [[nodiscard]] bool tryGetTraceRecording( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ProfilerLaunchSubsystem* const pLaunch = engine::EngineScopeUtil::findSubsystem<ProfilerLaunchSubsystem>();
            if ( pLaunch == nullptr )
                return false;
            outValue = pLaunch->getTraceRecorder().isRecording() ? 1.0 : 0.0;
            return true;
        }
    } // namespace

    // 긴 캡처는 벽시계로 끝난다. 시나리오는 고정 프레임이 아니라 이 감시 값을 `WaitUntil` 로 기다린다(빠른 백엔드는 몇 백 프레임이 0.3 초 안에 돈다).
    SW_AUTOMATION_WATCH( profilerTraceRecording, "Profiler.TraceRecording", "1 while a profile.trace record capture is still collecting", &tryGetTraceRecording, Simulation );
} // namespace sw
