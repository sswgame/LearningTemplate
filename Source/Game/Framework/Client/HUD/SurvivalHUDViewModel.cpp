#include "pch.h"

#include "Game/Framework/Client/HUD/SurvivalHUDViewModel.h"

namespace sw
{
    void SurvivalHUDViewModel::setValues( const SurvivalHUDValues& values )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _wave, values._wave );
        (void)SW_SET_VIEW_MODEL_FIELD( _kills, values._kills );
        (void)SW_SET_VIEW_MODEL_FIELD( _materialCount, values._materialCount );
        (void)SW_SET_VIEW_MODEL_FIELD( _armedTrapCount, values._armedTrapCount );
        (void)SW_SET_VIEW_MODEL_FIELD( _followerCount, values._followerCount );
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, values._healthRatio );
        (void)SW_SET_VIEW_MODEL_RATIO( _woundRatio, values._woundRatio );
        (void)SW_SET_VIEW_MODEL_RATIO( _infectionRatio, values._infectionRatio );
    }
} // namespace sw
