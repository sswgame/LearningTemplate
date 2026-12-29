#include "pch.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Core/Hash/Hash.h"
#include "Core/Time/WallClock.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    DeterministicRunPolicy::DeterministicRunPolicy()
        : _bFinishAssetJobsEachFrame{ SW_FALSE }
        , _bWaitForAnimationClips{ SW_FALSE }
        , _bFreezeEnvironmentTime{ SW_FALSE }
        , _bSkipLoadingScreenMinimum{ SW_FALSE }
        , _fixedFrameDelta{}
        , _pFrameBarrier{ nullptr }
        , _clock{ ClockReference::realTime() }
        , _clockStart{}
        , _unixStart{}
    {
    }

    UnixMilliseconds DeterministicRunPolicy::nowUnixMilliseconds() const noexcept
    {
        return _unixStart.has_value() ? *_unixStart + ( getClock().now() - _clockStart ) : WallClock::nowUnixMilliseconds();
    }

    uint64 DeterministicRunPolicy::makeHash() const
    {
        const uint64 flags    = uint64{ _bFinishAssetJobsEachFrame } | ( uint64{ _bWaitForAnimationClips } << 1 ) | ( uint64{ _bFreezeEnvironmentTime } << 2 ) |
                                ( uint64{ _bSkipLoadingScreenMinimum } << 3 );
        const uint64 pointers = Hash::compute<HashAlgorithm::Local>( reinterpret_cast<uintptr_t>( _clock.findBorrowedClock() ), reinterpret_cast<uintptr_t>( getFrameBarrier() ) );
        const uint64 times    = Hash::compute<HashAlgorithm::Local>( _fixedFrameDelta.toNanoseconds(), _clockStart.count(), _unixStart.value_or( UnixMilliseconds{} ).count() );
        return Hash::compute<HashAlgorithm::Local>( flags, times, pointers );
    }

    const DeterministicRunPolicy& DeterministicRunUtil::getRunPolicy() noexcept
    {
        static const DeterministicRunPolicy s_defaultPolicy;
        return engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().getPolicy() : s_defaultPolicy;
    }

    UnixMilliseconds DeterministicRunUtil::nowUnixMilliseconds() noexcept
    {
        return getRunPolicy().nowUnixMilliseconds();
    }

    const IClock& DeterministicRunUtil::getRunClock() noexcept
    {
        class RunClock final : public IClock
        {
        public:
            MonotonicNanoseconds now() const noexcept override { return getRunPolicy().getClock().now(); }
        };
        static const RunClock s_runClock{};
        return s_runClock;
    }

    DeterministicRunSubsystem::DeterministicRunSubsystem()
        : _policy{}
        , _fixedStepClock{ MonotonicMilliseconds{ 0 } }
        , _pendingDelta{}
        , _bFrameReported{ SW_FALSE }
    {
    }

    void DeterministicRunSubsystem::startFixedStepClock( UnixMilliseconds unixStart )
    {
        // 바꾸는 순간의 시각에서 잇는다. 실제 시계로 잡아 둔 시한이 한꺼번에 지나거나 멀어지지 않게.
        _fixedStepClock.setMilliseconds( _policy.getClock().nowMilliseconds() );
        _policy.setClock( _fixedStepClock );
        _policy._clockStart = _fixedStepClock.now();
        _policy._unixStart  = unixStart;
    }

    bool DeterministicRunSubsystem::advanceFrameClock()
    {
        const Duration delta = _policy.getFixedFrameDelta();
        if ( delta <= Duration::zero() )
        {
            if ( _policy._clock.findBorrowedClock() == &_fixedStepClock )
                _policy.setClock( ClockReference::realTime() );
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
        if ( _policy._clock.findBorrowedClock() == nullptr )
            startFixedStepClock( WallClock::nowUnixMilliseconds() );
        if ( _policy._clock.findBorrowedClock() == &_fixedStepClock )
            _fixedStepClock.advance( delta );
        return true;
    }

    // 결정적 실행 정책 — 자동화 · 개발 스위치가 채우고 런타임(렌더 · 에셋 · 애니메이션 · App 프레임 시간)이 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( DeterministicRunSubsystem );
    SW_ENGINE_SUBSYSTEM( DeterministicRunSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
