#include "pch.h"

#include "Game/Framework/Client/HUD/BattleHUDViewModel.h"

namespace sw
{
    void BattleHUDViewModel::setValues( const BattleHUDValues& values )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _target, values._target );
        (void)SW_SET_VIEW_MODEL_FIELD( _squad, values._squad );
        (void)SW_SET_VIEW_MODEL_FIELD( _found, values._found );
        (void)SW_SET_VIEW_MODEL_FIELD( _downed, values._downed );
        (void)SW_SET_VIEW_MODEL_FIELD( _supportWait, values._supportWait );
        (void)SW_SET_VIEW_MODEL_RATIO( _guardRatio, values._guardRatio );
    }
} // namespace sw
