#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Client/ScavengerHUDViewModel.h"

namespace sw
{
    void ScavengerHUDViewModel::setOtherView( bool bDead, bool bGuide, int32 crewNumber )
    {
        (void)setShown( _deadViewVisibility, bDead );
        (void)setShown( _guideVisibility, bGuide );
        (void)setShown( _viewNumberVisibility, bDead || bGuide );
        (void)set( _viewNumber, crewNumber );
    }

    void ScavengerHUDViewModel::setWarning( optional<int32> steps )
    {
        (void)setShown( _warningVisibility, steps.has_value() );
        if ( steps.has_value() )
            (void)set( _warningSteps, *steps );
    }
} // namespace sw
