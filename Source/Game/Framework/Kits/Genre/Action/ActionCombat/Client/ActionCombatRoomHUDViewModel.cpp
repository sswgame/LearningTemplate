#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/Client/ActionCombatRoomHUDViewModel.h"

namespace sw
{
    void ActionCombatRoomHUDViewModel::setGateLockedShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _gateLockedVisibility, bShown );
    }

    void ActionCombatRoomHUDViewModel::setClearedShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _clearedVisibility, bShown );
    }

    void ActionCombatRoomHUDViewModel::setDefeatedShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _defeatedVisibility, bShown );
    }
} // namespace sw
