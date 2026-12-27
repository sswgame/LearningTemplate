#include "pch.h"

#include "Engine/System/Launch/SteppedFrameEvents.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"

namespace sw
{
    SteppedFrameEvents::SteppedFrameEvents()
        : _bConsumed{ SW_FALSE }
    {
    }

    void SteppedFrameEvents::consume( InputSubsystem* pInput, GameTimeScaleSubsystem& timeScale )
    {
        if ( _bConsumed != SW_FALSE )
            return;
        _bConsumed = SW_TRUE;
        timeScale.setUnscaledDeltaTime( RealSeconds{} );
        if ( pInput != nullptr )
            pInput->hideFrameEdges();
    }

    void SteppedFrameEvents::restore( InputSubsystem* pInput, GameTimeScaleSubsystem& timeScale, RealSeconds unscaledDelta )
    {
        if ( _bConsumed == SW_FALSE )
            return;
        _bConsumed = SW_FALSE;
        timeScale.setUnscaledDeltaTime( unscaledDelta );
        if ( pInput != nullptr )
            pInput->restoreFrameEdges();
    }
} // namespace sw
