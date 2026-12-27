#include "pch.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"

#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

namespace sw
{
    FrameTimeBudget::FrameTimeBudget() noexcept
        : FrameTimeBudget{ 0 }
    {
    }

    FrameTimeBudget::FrameTimeBudget( const int64 budgetNanoseconds ) noexcept
        : _budgetNanoseconds{ budgetNanoseconds }
        , _usedNanoseconds{ 0 }
        , _runStart{}
        , _bRunning{ SW_FALSE }
    {
    }

    FrameTimeBudget FrameTimeBudget::fromDuration( const Duration budget ) noexcept
    {
        // 결정적 실행은 모든 일을 이번 프레임에 한다. 어디서 끊기느냐가 벽시계(기계 · 부하 · 셰이더 캐시)에 달리면 같은 입력이 다른 프레임을 낸다.
        return FrameTimeBudget{ DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() ? 0 : budget.toNanoseconds() };
    }

    FrameTimeBudget FrameTimeBudget::fromMicroseconds( const int64 microseconds ) noexcept
    {
        return fromDuration( Duration::fromMicroseconds( microseconds ) );
    }

    FrameCountLimit FrameCountLimit::fromCount( const uint32 maxCount ) noexcept
    {
        // 상한 안에 무엇이 드느냐가 워커 도착 순서에 달리므로 결정적 실행은 이번 프레임에 모두 한다.
        return DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() ? FrameCountLimit{} : FrameCountLimit{ maxCount };
    }

    bool FrameTimeBudget::isExhausted() const noexcept
    {
        if ( isUnlimited() )
            return false;
        const int64 running = _bRunning == SW_TRUE ? ( MonotonicClock::now() - _runStart ).toNanoseconds() : 0;
        return _usedNanoseconds + running >= _budgetNanoseconds;
    }

    void FrameTimeBudget::start() noexcept
    {
        if ( isUnlimited() || _bRunning == SW_TRUE )
            return;
        _runStart = MonotonicClock::now();
        _bRunning = SW_TRUE;
    }

    void FrameTimeBudget::stop() noexcept
    {
        if ( _bRunning == SW_FALSE )
            return;
        const int64 elapsed = ( MonotonicClock::now() - _runStart ).toNanoseconds();
        _usedNanoseconds += elapsed > 0 ? elapsed : 1;
        _bRunning = SW_FALSE;
    }

    WindowedTimeBudget::WindowedTimeBudget( const ClockReference clock ) noexcept
        : _clock{ clock }
        , _budget{}
        , _windowStart{}
        , _bOpened{ SW_FALSE }
    {
    }

    FrameTimeBudget& WindowedTimeBudget::refill( const Duration window, const Duration budget ) noexcept
    {
        const MonotonicNanoseconds now        = _clock.now();
        const FrameTimeBudget      fresh      = FrameTimeBudget::fromDuration( budget );
        const bool                 bNewWindow = _bOpened == SW_FALSE || now - _windowStart >= window;
        if ( bNewWindow || fresh.isUnlimited() != _budget.isUnlimited() )
        {
            _windowStart = now;
            _budget      = fresh;
            _bOpened     = SW_TRUE;
        }
        return _budget;
    }
} // namespace sw
