#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Client/MetroidvaniaHUDViewModel.h"

namespace sw
{
    void MetroidvaniaHUDViewModel::setVitals( float32 healthRatio, float32 staminaRatio, int32 flaskCount )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, healthRatio );
        (void)SW_SET_VIEW_MODEL_RATIO( _staminaRatio, staminaRatio );
        (void)SW_SET_VIEW_MODEL_FIELD( _flaskCount, flaskCount );
    }

    void MetroidvaniaHUDViewModel::setProgress( int32 currency, float32 completionPercent )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _currency, currency );
        (void)SW_SET_VIEW_MODEL_FIELD( _completion, static_cast<int32>( completionPercent ) );
    }

    void MetroidvaniaHUDViewModel::setHints( bool bDead )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _deadVisibility, bDead );
    }

    void MetroidvaniaHUDViewModel::setResult( MatchResult result )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, result == MatchResult::Win );
    }
} // namespace sw
