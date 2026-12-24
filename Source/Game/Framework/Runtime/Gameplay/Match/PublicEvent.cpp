#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/PublicEvent.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void PublicEvent::start( const PublicEventRules& rules )
    {
        _listContribution.clear();
        _progress      = 0;
        _bonusProgress = 0;
        _bBonus        = false;
        _phase         = PublicEventPhase::Running;
        _timeLeft.start( rules._duration );
    }

    void PublicEvent::update( GameSeconds frameTime )
    {
        if ( _phase != PublicEventPhase::Running )
            return;
        (void)_timeLeft.update( frameTime );
        if ( _timeLeft.isActive() == false )
            _phase = PublicEventPhase::Failed;
    }

    void PublicEvent::contribute( const PublicEventRules& rules, int32 participant, int32 amount )
    {
        if ( _phase != PublicEventPhase::Running || amount <= 0 )
            return;
        _progress = MathUtil::min( rules._goal, _progress + amount );
        bool bFound{ false };
        for ( PublicEventContribution& contribution : _listContribution )
        {
            if ( contribution._participant != participant )
                continue;
            contribution._amount += amount;
            bFound = true;
            break;
        }
        if ( bFound == false )
            _listContribution.push_back( PublicEventContribution{ participant, amount } );
        if ( _progress >= rules._goal )
            _phase = PublicEventPhase::Succeeded;
    }

    void PublicEvent::advanceBonus( const PublicEventRules& rules, int32 amount )
    {
        const bool bAccepts = _phase == PublicEventPhase::Running && rules._bonusGoal > 0;
        if ( bAccepts == false || amount <= 0 )
            return;
        _bonusProgress = MathUtil::min( rules._bonusGoal, _bonusProgress + amount );
        _bBonus        = _bonusProgress >= rules._bonusGoal;
    }

    int32 PublicEvent::getContribution( int32 participant ) const
    {
        for ( const PublicEventContribution& contribution : _listContribution )
        {
            if ( contribution._participant == participant )
                return contribution._amount;
        }
        return 0;
    }

    int32 PublicEvent::computeRewardTier( const PublicEventRules& rules, int32 participant ) const
    {
        if ( _phase != PublicEventPhase::Succeeded )
            return 0;
        const int32 amount = getContribution( participant );
        int32       tier   = 0;
        for ( const int32 needed : rules._listTierContribution )
        {
            if ( amount >= needed )
                ++tier;
        }
        const bool bRaise = _bBonus && tier > 0;
        return bRaise ? tier + 1 : tier;
    }
} // namespace sw
