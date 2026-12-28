#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/DeathDrop.h"

namespace sw
{
    void DeathDrop::drop( const hashed_string& area, const float2& position, int32 amount )
    {
        _area     = area;
        _position = position;
        _amount   = amount;
        _bActive  = SW_TRUE;
    }

    optional<int32> DeathDrop::tryRecover( const hashed_string& area, const float2& position, float32 radius )
    {
        const bool bHere    = _bActive == SW_TRUE && _area == area;
        const bool bInReach = float2::getDistanceSquared( _position, position ) <= radius * radius;
        if ( bHere == false || bInReach == false )
            return nullopt;
        const int32 amount = _amount;
        *this              = DeathDrop{};
        return amount;
    }
} // namespace sw
