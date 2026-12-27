#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Client/MonsterCollectorHUDViewModel.h"

namespace sw
{
    void MonsterCollectorHUDViewModel::setPhase( MonsterCollectorPhase phase, MatchResult result, bool bAwaitingSwitch )
    {
        const bool bOngoing = result == MatchResult::Ongoing;
        const bool bBattle  = bOngoing && phase == MonsterCollectorPhase::Battle;
        (void)setShown( _exploreVisibility, bOngoing && phase == MonsterCollectorPhase::Explore );
        (void)setShown( _battleVisibility, bBattle );
        (void)setShown( _commandVisibility, bBattle && bAwaitingSwitch == false );
        (void)setShown( _switchVisibility, bBattle && bAwaitingSwitch );
    }
} // namespace sw
