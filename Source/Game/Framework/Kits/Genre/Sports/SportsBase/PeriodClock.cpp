#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/PeriodClock.h"

namespace sw
{
    void PeriodClock::initialize( const PeriodRules& rules )
    {
        _rules     = rules;
        _period    = 0;
        _bRunning  = SW_FALSE;
        _bOvertime = SW_FALSE;
        _remaining.start( rules._periodLength );
    }

    bool PeriodClock::update( StepSeconds step )
    {
        if ( isRunning() == false || _remaining.isActive() == false )
            return false;
        if ( _remaining.update( step ) == false )
            return false;
        pause();
        return true;
    }

    bool PeriodClock::tryStartNextPeriod()
    {
        if ( isOvertime() || _period + 1 >= _rules._periodCount )
            return false;
        ++_period;
        pause();
        _remaining.start( _rules._periodLength );
        return true;
    }

    void PeriodClock::startOvertime()
    {
        ++_period;
        _bOvertime = SW_TRUE;
        pause();
        if ( _rules._overtimeLength > Duration::zero() )
            _remaining.start( _rules._overtimeLength );
        else
            _remaining.clear();
    }
} // namespace sw
