#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Client/ScavengerHUDViewModel.h"

namespace sw
{
    void ScavengerHUDViewModel::setQuotaLeft( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _quotaLeft, value );
    }

    void ScavengerHUDViewModel::setDaysLeft( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _daysLeft, value );
    }

    void ScavengerHUDViewModel::setShipValue( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _shipValue, value );
    }

    void ScavengerHUDViewModel::setCredits( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _credits, value );
    }

    void ScavengerHUDViewModel::setHealthRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, ratio );
    }

    void ScavengerHUDViewModel::setDayRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _dayRatio, ratio );
    }

    void ScavengerHUDViewModel::setHour( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _hour, value );
    }

    void ScavengerHUDViewModel::setScrapPercent( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _scrapPercent, value );
    }

    void ScavengerHUDViewModel::setThreatPercent( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _threatPercent, value );
    }

    void ScavengerHUDViewModel::setTerminalItem( string_view name, int32 price )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _terminalName, name );
        (void)SW_SET_VIEW_MODEL_FIELD( _terminalPrice, price );
    }

    void ScavengerHUDViewModel::setOrbitShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _orbitVisibility, bShown );
    }

    void ScavengerHUDViewModel::setWinShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, bShown );
    }

    void ScavengerHUDViewModel::setLoseShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, bShown );
    }

    void ScavengerHUDViewModel::setOtherView( bool bDead, bool bGuide, int32 crewNumber )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _deadViewVisibility, bDead );
        (void)SW_SET_VIEW_MODEL_SHOWN( _guideVisibility, bGuide );
        (void)SW_SET_VIEW_MODEL_SHOWN( _viewNumberVisibility, bDead || bGuide );
        (void)SW_SET_VIEW_MODEL_FIELD( _viewNumber, crewNumber );
    }

    void ScavengerHUDViewModel::setLightShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _lightVisibility, bShown );
    }

    void ScavengerHUDViewModel::setWarning( optional<int32> steps )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _warningVisibility, steps.has_value() );
        if ( steps.has_value() )
            (void)SW_SET_VIEW_MODEL_FIELD( _warningSteps, *steps );
    }
} // namespace sw
