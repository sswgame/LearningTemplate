#include "pch.h"

#include "Engine/Foundation/FrameTimeBudget.h"

#include "Core/Time/MonotonicClock.h"

#include "Engine/Foundation/DeterministicRunSubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    FrameJobCompletion FrameJobCompletion::current() noexcept
    {
        return engine::areEngineSubsystemsBound() ? fromPolicy( engine::getSubsystem<DeterministicRunSubsystem>().getPolicy() ) : FrameJobCompletion{};
    }

    FrameJobCompletion FrameJobCompletion::fromPolicy( const DeterministicRunPolicy& policy ) noexcept
    {
        FrameJobCompletion completion;
        completion._bFinishThisFrame = policy._bFinishAssetJobsEachFrame;
        return completion;
    }

    FrameTimeBudget::FrameTimeBudget() noexcept
        : FrameTimeBudget{ 0 }
    {
    }

    FrameTimeBudget::FrameTimeBudget( const int64 budgetNanoseconds ) noexcept
        : _budgetNanoseconds{ budgetNanoseconds }
        , _usedNanoseconds{ 0 }
        , _runStartNanoseconds{ 0 }
        , _bRunning{ SW_FALSE }
    {
    }

    FrameTimeBudget FrameTimeBudget::fromNanoseconds( const int64 budgetNanoseconds ) noexcept
    {
        // 결정적 실행은 모든 일을 이번 프레임에 한다. 어디서 끊기느냐가 벽시계(기계 · 부하 · 셰이더 캐시)에 달리면 같은 입력이 다른 프레임을 낸다.
        return FrameTimeBudget{ FrameJobCompletion::current().shouldFinishThisFrame() ? 0 : budgetNanoseconds };
    }

    FrameCountLimit FrameCountLimit::fromCount( const uint32 maxCount ) noexcept
    {
        // 상한 안에 무엇이 드느냐가 워커 도착 순서에 달리므로 결정적 실행은 이번 프레임에 모두 한다.
        return FrameJobCompletion::current().shouldFinishThisFrame() ? FrameCountLimit{} : FrameCountLimit{ maxCount };
    }

    FrameTimeBudget FrameTimeBudget::fromMicroseconds( const int64 budgetMicroseconds ) noexcept
    {
        return fromNanoseconds( budgetMicroseconds * constant::time::kNanosecondsPerMicrosecond );
    }

    bool FrameTimeBudget::isExhausted() const noexcept
    {
        if ( isUnlimited() )
            return false;
        const int64 running = _bRunning == SW_TRUE ? MonotonicClock::nowNanoseconds() - _runStartNanoseconds : 0;
        return _usedNanoseconds + running >= _budgetNanoseconds;
    }

    void FrameTimeBudget::start() noexcept
    {
        if ( isUnlimited() || _bRunning == SW_TRUE )
            return;
        _runStartNanoseconds = MonotonicClock::nowNanoseconds();
        _bRunning            = SW_TRUE;
    }

    void FrameTimeBudget::stop() noexcept
    {
        if ( _bRunning == SW_FALSE )
            return;
        const int64 elapsed = MonotonicClock::nowNanoseconds() - _runStartNanoseconds;
        _usedNanoseconds += elapsed > 0 ? elapsed : 1;
        _bRunning = SW_FALSE;
    }
} // namespace sw
