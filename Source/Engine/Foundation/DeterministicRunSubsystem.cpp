#include "pch.h"

#include "Engine/Foundation/DeterministicRunSubsystem.h"

#include "Core/Hash/Hash.h"

#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"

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

    uint64 DeterministicRunPolicy::makeHash() const
    {
        const uint64 flags = uint64{ _bFinishAssetJobsEachFrame } | ( uint64{ _bWaitForAnimationClips } << 1 ) | ( uint64{ _bFreezeEnvironmentTime } << 2 ) |
                             ( uint64{ _bSkipLoadingScreenMinimum } << 3 ) | ( static_cast<uint64>( static_cast<uint32>( _realTimeFrameRate ) ) << 8 );
        return Hash::compute<HashAlgorithm::Local>( flags, Hash::compute<HashAlgorithm::Local>( _fixedFrameDelta ) );
    }

    LoadingScreenMinimumTime LoadingScreenMinimumTime::current() noexcept
    {
        return engine::areEngineSubsystemsBound() ? fromPolicy( engine::getSubsystem<DeterministicRunSubsystem>().getPolicy() ) : LoadingScreenMinimumTime{};
    }

    LoadingScreenMinimumTime LoadingScreenMinimumTime::fromPolicy( const DeterministicRunPolicy& policy ) noexcept
    {
        LoadingScreenMinimumTime minimum;
        minimum._bSkip = policy._bSkipLoadingScreenMinimum;
        return minimum;
    }

    FrameTimeMode FrameTimeMode::current() noexcept
    {
        return engine::areEngineSubsystemsBound() ? fromPolicy( engine::getSubsystem<DeterministicRunSubsystem>().getPolicy() ) : FrameTimeMode{};
    }

    FrameTimeMode FrameTimeMode::fromPolicy( const DeterministicRunPolicy& policy ) noexcept
    {
        FrameTimeMode mode;
        mode._fixedFrameDelta   = policy._fixedFrameDelta;
        mode._realTimeFrameRate = policy._realTimeFrameRate;
        return mode;
    }

    DeterministicRunSubsystem::DeterministicRunSubsystem()
        : _policy{}
        , _fixedStepClock{ MonotonicMilliseconds{ 0 } }
    {
    }

    void DeterministicRunSubsystem::advanceFrameClock()
    {
        const IClock& systemClock = SystemMonotonicClock::get();
        if ( _policy._fixedFrameDelta <= 0.0f )
        {
            if ( _policy._pClock == &_fixedStepClock )
                _policy.setClock( systemClock );
            return;
        }
        if ( _policy._pClock == &systemClock )
        {
            // 바꾸는 순간의 시각에서 잇는다. 운영 시계로 잡아 둔 시한이 한꺼번에 지나거나 멀어지지 않게.
            _fixedStepClock.setMilliseconds( systemClock.nowMilliseconds() );
            _policy.setClock( _fixedStepClock );
        }
        if ( _policy._pClock == &_fixedStepClock )
            _fixedStepClock.advance( Duration::fromNanoseconds( Duration::fromSeconds( static_cast<float64>( _policy._fixedFrameDelta ) ).toNanoseconds() ) );
    }
} // namespace sw

namespace sw
{
    // 결정적 실행 정책 — 자동화 · 개발 스위치가 채우고 런타임(렌더 · 에셋 · 애니메이션 · App 프레임 시간)이 읽는다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( DeterministicRunSubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( DeterministicRunSubsystem ) );
} // namespace sw
