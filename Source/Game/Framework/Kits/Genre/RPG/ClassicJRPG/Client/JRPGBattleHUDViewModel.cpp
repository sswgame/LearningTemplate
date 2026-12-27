#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Client/JRPGBattleHUDViewModel.h"

namespace sw
{
    void JRPGBattleHUDViewModel::setPhase( JRPGGamePhase phase, MatchResult result )
    {
        const bool bOngoing = result == MatchResult::Ongoing;
        (void)setShown( _exploreVisibility, bOngoing && phase == JRPGGamePhase::Explore );
        (void)setShown( _battleVisibility, bOngoing && phase == JRPGGamePhase::Battle );
        (void)setShown( _timingVisibility, bOngoing && phase == JRPGGamePhase::Timing );
        (void)setShown( _worldMapVisibility, bOngoing && phase == JRPGGamePhase::WorldMap );
    }

    void JRPGBattleHUDViewModel::setTiming( float32 ratio, bool bBlock )
    {
        (void)set( _timingRatio, ratio );
        (void)setShown( _swingVisibility, bBlock == false );
        (void)setShown( _blockVisibility, bBlock );
    }
} // namespace sw
