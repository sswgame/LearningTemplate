#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Client/MonsterHuntHUDViewModel.h"

namespace sw
{
    void MonsterHuntHUDViewModel::setPhase( MonsterHuntPhase phase, MatchResult result )
    {
        const bool bOngoing = result == MatchResult::Ongoing;
        (void)setShown( _haggleVisibility, bOngoing && phase == MonsterHuntPhase::Haggle );
        (void)setShown( _investigateVisibility, bOngoing && phase == MonsterHuntPhase::Investigate );
        (void)setShown( _huntVisibility, bOngoing && phase == MonsterHuntPhase::Hunt );
    }
} // namespace sw
