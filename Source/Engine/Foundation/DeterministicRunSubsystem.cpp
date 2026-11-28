#include "pch.h"

#include "Engine/Foundation/DeterministicRunSubsystem.h"

#include "Core/Time/IClock.h"

#include "Engine/Foundation/EngineSubsystemRegistration.h"

namespace sw
{
    DeterministicRunPolicy::DeterministicRunPolicy()
        : _bFinishAssetJobsEachFrame{ SW_FALSE }
        , _bWaitForAnimationClips{ SW_FALSE }
        , _bFreezeEnvironmentTime{ SW_FALSE }
        , _bSkipLoadingScreenMinimum{ SW_FALSE }
        , _realTimeFrameRate{ 0 }
        , _fixedFrameDelta{ 0.0f }
        , _pClock{ &SystemMonotonicClock::get() }
    {
    }

    DeterministicRunSubsystem::DeterministicRunSubsystem()
        : _policy{}
    {
    }
} // namespace sw

namespace sw
{
    // 결정적 실행 정책 — 자동화 · 개발 스위치가 채우고 런타임(렌더 · 에셋 · 애니메이션 · App 프레임 시간)이 읽는다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( DeterministicRunSubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( DeterministicRunSubsystem ) );
} // namespace sw
