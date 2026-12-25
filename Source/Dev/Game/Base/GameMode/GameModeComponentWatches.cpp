/**
 * @file GameModeComponentWatches.cpp
 * @brief `GameModeComponent` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/System/Config/IGameAutoplayQuery.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"

namespace sw
{
    namespace
    {
        struct GameModeComponentWatchesInternal
        {
            /** @brief 최고 걸음 시간으로 읽는 백분위입니다. */
            static constexpr uint32 kPeakPercent = 100;

            /**
             * @brief 감시 값 `GameMode.StepMs` · `GameMode.StepPeakMs` 입니다 — 프로파일러 구간 `kStepScopeName` 의 마지막 프레임 시간(씬의 디렉터 걸음 합) · 측정 창의 최고(밀리초).
             * @details 최고는 분포의 p100 이라 칸 아래 끝이다(약 12% 안, `FrameProfilerSubsystem::getPercentileNanos`). 열린 디렉터가 없거나 계측이 꺼져 있으면 값이 없다(`Scene.ComponentTickMs` 와 같은 길).
             */
            template <bool bPeak>
            [[nodiscard]] static bool tryGetStepMilliseconds( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                FrameProfilerSubsystem* const pProfiler = game::findSubsystem<FrameProfilerSubsystem>();
                if ( pProfiler == nullptr || pProfiler->isEnabled() == false )
                    return false;
                bool bStarted = false;
                for ( const GameModeComponent* pGameMode : pManager->getComponentRegistry().getAll<GameModeComponent>() )
                {
                    if ( pGameMode->isStarted() )
                    {
                        bStarted = true;
                        break;
                    }
                }
                if ( bStarted == false )
                    return false;
                const uint32 slot  = pProfiler->registerScope( GameModeComponent::kStepScopeName );
                const uint64 nanos = bPeak ? pProfiler->getPercentileNanos( slot, kPeakPercent ) : pProfiler->getLastFrameNanos( slot );
                outValue           = static_cast<float64>( nanos ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_MEASURED_WATCH( gameModeStepMs, "GameMode.StepMs", "Rule step (updateGame) time of the last profiled frame in milliseconds, summed over the active scene's game modes (no value while the profiler is off)",
                                  &GameModeComponentWatchesInternal::tryGetStepMilliseconds<false>, Simulation );
    SW_AUTOMATION_MEASURED_WATCH( gameModeStepPeakMs, "GameMode.StepPeakMs", "Longest profiled frame of rule steps (updateGame) in milliseconds since the profiler window opened (bucket lower bound; profiler on)",
                                  &GameModeComponentWatchesInternal::tryGetStepMilliseconds<true>, Simulation );
} // namespace sw
