#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Client/ConquestHUDViewModel.h"

namespace sw
{
    void ConquestHUDViewModel::setTerritory( int32 territory )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _territory, territory );
    }

    void ConquestHUDViewModel::setSiteCount( int32 siteCount )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _siteCount, siteCount );
    }

    void ConquestHUDViewModel::setSquad( int32 squad )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _squad, squad );
    }

    void ConquestHUDViewModel::setPopulation( int32 population )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _population, population );
    }

    void ConquestHUDViewModel::setPopulationCap( int32 populationCap )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _populationCap, populationCap );
    }

    void ConquestHUDViewModel::setResource( int32 resource )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _resource, resource );
    }

    void ConquestHUDViewModel::setHealthRatio( float32 healthRatio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, healthRatio );
    }

    void ConquestHUDViewModel::setResult( MatchResult result )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _wonVisibility, result == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _lostVisibility, result == MatchResult::Lose );
    }
} // namespace sw
