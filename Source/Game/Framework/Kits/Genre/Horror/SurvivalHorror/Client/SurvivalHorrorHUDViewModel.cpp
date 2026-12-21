#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/Client/SurvivalHorrorHUDViewModel.h"

namespace sw
{
    void SurvivalHorrorHUDViewModel::setItems( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _items, value );
    }

    void SurvivalHorrorHUDViewModel::setHealthRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, ratio );
    }

    void SurvivalHorrorHUDViewModel::setSanityRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _sanityRatio, ratio );
    }

    void SurvivalHorrorHUDViewModel::setBatteryRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _batteryRatio, ratio );
    }

    void SurvivalHorrorHUDViewModel::setDarkShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _darkVisibility, bShown );
    }

    void SurvivalHorrorHUDViewModel::setHallucinationShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _hallucinationVisibility, bShown );
    }

    void SurvivalHorrorHUDViewModel::setFightShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _fightVisibility, bShown );
    }

    void SurvivalHorrorHUDViewModel::setWinShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, bShown );
    }

    void SurvivalHorrorHUDViewModel::setLoseShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, bShown );
    }
} // namespace sw
