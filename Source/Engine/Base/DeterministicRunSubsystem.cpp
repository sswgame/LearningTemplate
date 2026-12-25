#include "pch.h"

#include "Engine/Base/DeterministicRunSubsystem.h"

#include "Core/Hash/Hash.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

namespace sw
{
    DeterministicRunPolicy::DeterministicRunPolicy()
        : _bFinishAssetJobsEachFrame{ SW_FALSE }
        , _bWaitForAnimationClips{ SW_FALSE }
        , _bFreezeEnvironmentTime{ SW_FALSE }
        , _bSkipLoadingScreenMinimum{ SW_FALSE }
        , _fixedFrameDelta{}
        , _pFrameBarrier{ nullptr }
        , _pClock{ &SystemMonotonicClock::get() }
    {
    }

    uint64 DeterministicRunPolicy::makeHash() const
    {
        const uint64 flags    = uint64{ _bFinishAssetJobsEachFrame } | ( uint64{ _bWaitForAnimationClips } << 1 ) | ( uint64{ _bFreezeEnvironmentTime } << 2 ) |
                                ( uint64{ _bSkipLoadingScreenMinimum } << 3 );
        const uint64 pointers = Hash::compute<HashAlgorithm::Local>( reinterpret_cast<uintptr_t>( _pClock ), reinterpret_cast<uintptr_t>( _pFrameBarrier ) );
        return Hash::compute<HashAlgorithm::Local>( flags, Hash::compute<HashAlgorithm::Local>( _fixedFrameDelta.toNanoseconds() ), pointers );
    }

    const DeterministicRunPolicy& DeterministicRunUtil::getRunPolicy() noexcept
    {
        static const DeterministicRunPolicy s_defaultPolicy;
        return engine::isEveryEngineSubsystemBound() ? engine::getSubsystem<DeterministicRunSubsystem>().getPolicy() : s_defaultPolicy;
    }

    DeterministicRunSubsystem::DeterministicRunSubsystem()
        : _policy{}
        , _fixedStepClock{ MonotonicMilliseconds{ 0 } }
        , _pendingDelta{}
        , _bFrameReported{ SW_FALSE }
    {
    }

    bool DeterministicRunSubsystem::advanceFrameClock()
    {
        const IClock&  systemClock = SystemMonotonicClock::get();
        const Duration delta       = _policy.getFixedFrameDelta();
        if ( delta <= Duration::zero() )
        {
            if ( _policy._pClock == &_fixedStepClock )
                _policy.setClock( systemClock );
            return true;
        }
        if ( IFrameBarrier* const pBarrier = _policy._pFrameBarrier )
        {
            // 창 · 콘솔을 처리하러 돌아갈 만큼만 잠든다. 남을 기다리는 시한은 조정자가 잰다.
            constexpr Duration kReleaseWait = Duration::fromMilliseconds( 20 );
            if ( _bFrameReported == SW_FALSE )
            {
                pBarrier->reportFrame( _pendingDelta );
                _bFrameReported = SW_TRUE;
            }
            if ( pBarrier->tryWaitForRelease( kReleaseWait ) == false )
                return false;
            _bFrameReported = SW_FALSE;
            _pendingDelta   = delta;
        }
        if ( _policy._pClock == &systemClock )
        {
            // 바꾸는 순간의 시각에서 잇는다. 운영 시계로 잡아 둔 시한이 한꺼번에 지나거나 멀어지지 않게.
            _fixedStepClock.setMilliseconds( systemClock.nowMilliseconds() );
            _policy.setClock( _fixedStepClock );
        }
        if ( _policy._pClock == &_fixedStepClock )
            _fixedStepClock.advance( delta );
        return true;
    }

    // 결정적 실행 정책 — 자동화 · 개발 스위치가 채우고 런타임(렌더 · 에셋 · 애니메이션 · App 프레임 시간)이 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( DeterministicRunSubsystem );
    SW_ENGINE_SUBSYSTEM( DeterministicRunSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
