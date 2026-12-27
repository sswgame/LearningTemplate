#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/Client/RestaurantHUDViewModel.h"

namespace sw
{
    void RestaurantHUDViewModel::setPhase( RestaurantPhase phase, MatchResult result )
    {
        const bool bOngoing = result == MatchResult::Ongoing;
        (void)setShown( _prepareVisibility, bOngoing && phase == RestaurantPhase::Prepare );
        (void)setShown( _openVisibility, bOngoing && phase == RestaurantPhase::Open );
        (void)setShown( _closedVisibility, bOngoing && phase == RestaurantPhase::Closed );
    }
} // namespace sw
