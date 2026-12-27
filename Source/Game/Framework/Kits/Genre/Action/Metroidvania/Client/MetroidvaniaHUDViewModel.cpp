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

    void MetroidvaniaHUDViewModel::setKit( const utf8* pCrestName, int32 toolAmmo, const utf8* pCharmName )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _crest, string( pCrestName ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _toolAmmo, toolAmmo );
        (void)SW_SET_VIEW_MODEL_FIELD( _charm, string( pCharmName ) );
    }

    void MetroidvaniaHUDViewModel::setNotes( const utf8* pCompassRoom, const string& thought )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _compassRoom, string( pCompassRoom ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _thought, thought );
    }

    void MetroidvaniaHUDViewModel::setDeathsLeft( const optional<int32>& deathsLeft )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _deathsLeft, deathsLeft.value_or( 0 ) );
        (void)SW_SET_VIEW_MODEL_SHOWN( _deathsLeftVisibility, deathsLeft.has_value() );
    }

    void MetroidvaniaHUDViewModel::setResult( MatchResult result )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, result == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, result == MatchResult::Lose );
    }
} // namespace sw
