#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/Client/GhostHuntHUDViewModel.h"

namespace sw
{
    void GhostHuntHUDViewModel::setDarkRooms( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _darkRooms, value );
    }

    void GhostHuntHUDViewModel::setCoins( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _coins, value );
    }

    void GhostHuntHUDViewModel::setKeys( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _keys, value );
    }

    void GhostHuntHUDViewModel::setHealthRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, ratio );
    }

    void GhostHuntHUDViewModel::setSurgeRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _surgeRatio, ratio );
    }

    void GhostHuntHUDViewModel::setWinShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, bShown );
    }

    void GhostHuntHUDViewModel::setLoseShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, bShown );
    }
} // namespace sw
