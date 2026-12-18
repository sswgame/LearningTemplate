#include "pch.h"

#include "Core/Diagnostics/PhaseTimings.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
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

    uint32 PhaseTimings::findIndex( const utf8* pPhaseName ) const
    {
        uint32 index = 0;
        while ( index < _phaseCount && StringUtil::equals( _arrPhaseName[index], pPhaseName ) == false )
        {
            ++index;
        }
        return index;
    }

    void PhaseTimings::add( const utf8* pPhaseName, Duration elapsed )
    {
        const uint32 foundIndex = findIndex( pPhaseName );
        if ( foundIndex < _phaseCount )
        {
            _arrPhaseDuration[foundIndex] += elapsed;
            return;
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
        const uint32 foundIndex = findIndex( pPhaseName );
        return foundIndex < _phaseCount ? _arrPhaseDuration[foundIndex] : Duration::zero();
    }

    string PhaseTimings::describe() const
    {
        const MonotonicNanoseconds end = MonotonicClock::now();
        StringBuilder              text;
        for ( uint32 index = 0; index < _phaseCount; ++index )
        {
            text.appendFormat( "%# %# ms, ", _arrPhaseName[index], _arrPhaseDuration[index].toMilliseconds() );
        }
        text.appendFormat( "rest %# ms (total %# ms)", ( end - _lastMark ).toMilliseconds(), ( end - _start ).toMilliseconds() );
        return string{ text.view() };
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
