#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchIncident.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchCatalog.h"

namespace sw
{
    void DispatchIncident::setDemand( int32 severity, int32 crew )
    {
        if ( _severity == severity && _crew == crew )
            return;
        _severity     = severity;
        _crew         = crew;
        _bRosterDirty = true;
    }

    void DispatchIncident::reportLoss( const DispatchServiceDef& service )
    {
        if ( _bHeld == false )
            return;
        _bRosterDirty = true;
        if ( _refill.isActive() == false )
            _refill.start( service._refillDelay );
    }

    bool DispatchIncident::takeRosterChange()
    {
        if ( _bRosterDirty == false || _refill.isActive() )
            return false;
        _bRosterDirty = false;
        return true;
    }

    bool DispatchIncident::advance( const DispatchServiceDef& service, float32 deltaSeconds, int32 activeCount, int32 arrivedCount )
    {
        _elapsed += deltaSeconds;
        _refill.update( GameSeconds{ deltaSeconds } );
        const bool bAbandoned = _bHeld == false && activeCount == 0; // 모두 쓰러졌거나 길이 없다
        switch ( _phase )
        {
            case DispatchPhase::Called:
            {
                return _elapsed >= service._callDelay.toSecondsFloat32() && enter( DispatchPhase::EnRoute );
            }
            case DispatchPhase::EnRoute:
            {
                if ( arrivedCount > 0 )
                    return enter( DispatchPhase::OnScene );
                return bAbandoned && withdraw();
            }
            case DispatchPhase::OnScene:
            {
                const bool bDone = _bHeld == false && _elapsed >= service._stay.toSecondsFloat32();
                return ( bDone || bAbandoned ) && withdraw();
            }
            case DispatchPhase::Returning:
            {
                return false;
            }
        }
        return false;
    }

    bool DispatchIncident::withdraw()
    {
        _bHeld = false;
        return _phase != DispatchPhase::Returning && enter( DispatchPhase::Returning );
    }

    bool DispatchIncident::enter( DispatchPhase phase )
    {
        _phase   = phase;
        _elapsed = 0.0f;
        return true;
    }
} // namespace sw
