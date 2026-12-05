#include "pch.h"

#include "Core/Diagnostics/PhaseTimings.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    void PhaseTimings::begin()
    {
        _phaseCount = 0;
        _start      = MonotonicClock::now();
        _lastMark   = _start;
    }

    void PhaseTimings::mark( const utf8* pPhaseName )
    {
        const MonotonicNanoseconds now = MonotonicClock::now();
        add( pPhaseName, now - _lastMark );
        _lastMark = now;
    }

    void PhaseTimings::add( const utf8* pPhaseName, Duration elapsed )
    {
        for ( uint32 index = 0; index < _phaseCount; ++index )
        {
            if ( StringUtil::equals( _arrPhaseName[index], pPhaseName ) )
            {
                _arrPhaseDuration[index] += elapsed;
                return;
            }
        }
        SW_ASSERT( _phaseCount < kMaxPhaseCount && "단계 수가 상한을 넘었다 - kMaxPhaseCount 를 올린다" );
        if ( _phaseCount >= kMaxPhaseCount )
            return;
        _arrPhaseName[_phaseCount]     = pPhaseName;
        _arrPhaseDuration[_phaseCount] = elapsed;
        ++_phaseCount;
    }

    Duration PhaseTimings::findDuration( const utf8* pPhaseName ) const
    {
        for ( uint32 index = 0; index < _phaseCount; ++index )
        {
            if ( StringUtil::equals( _arrPhaseName[index], pPhaseName ) )
                return _arrPhaseDuration[index];
        }
        return Duration::zero();
    }

    string PhaseTimings::describe() const
    {
        const MonotonicNanoseconds end = MonotonicClock::now();
        string                     text;
        utf8                       arrPart[constant::buffer::kMax64]{};
        for ( uint32 index = 0; index < _phaseCount; ++index )
        {
            formatTruncated( arrPart, constant::buffer::kMax64, "%#%# %# ms", index == 0 ? "" : ", ", _arrPhaseName[index], _arrPhaseDuration[index].toMilliseconds() );
            text += arrPart;
        }
        formatTruncated( arrPart, constant::buffer::kMax64, "%#rest %# ms (total %# ms)", _phaseCount == 0 ? "" : ", ", ( end - _lastMark ).toMilliseconds(),
                         ( end - _start ).toMilliseconds() );
        text += arrPart;
        return text;
    }

    ScopedPhaseTiming::ScopedPhaseTiming( PhaseTimings& table, const utf8* pPhaseName )
        : _table{ table }
        , _pPhaseName{ pPhaseName }
        , _start{ MonotonicClock::now() }
    {
    }

    ScopedPhaseTiming::~ScopedPhaseTiming()
    {
        _table.add( _pPhaseName, MonotonicClock::now() - _start );
    }
} // namespace sw
