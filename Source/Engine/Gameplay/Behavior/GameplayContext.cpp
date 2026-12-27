#include "pch.h"

#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Core/Log/Logger.h"

namespace sw
{
    void GameplayContext::setRaw( uint32 slotID, void* pValue )
    {
        for ( uint32 index = 0; index < _slotCount; ++index )
        {
            if ( _slots[index]._id == slotID )
            {
                _slots[index]._pValue = pValue;
                return;
            }
        }
        if ( SW_ENSURE( _slotCount < kMaxSlot, "GameplayContext: slot %# does not fit - raise kMaxSlot (%#)", slotID, kMaxSlot ) == false )
            return;
        _slots[_slotCount]._id     = slotID;
        _slots[_slotCount]._pValue = pValue;
        ++_slotCount;
    }
} // namespace sw
