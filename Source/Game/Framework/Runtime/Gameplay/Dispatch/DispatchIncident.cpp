#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchIncident.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchCatalog.h"

namespace sw
{
    bool DispatchIncident::advance( const DispatchServiceDef& service, float32 deltaSeconds, int32 activeCount, int32 arrivedCount )
    {
        _elapsed += deltaSeconds;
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
