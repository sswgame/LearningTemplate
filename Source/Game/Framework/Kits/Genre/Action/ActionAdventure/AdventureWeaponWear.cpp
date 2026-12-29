#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureWeaponWear.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    AdventureWeaponWear::AdventureWeaponWear()
        : _settings{}
    {
    }

    AdventureWeaponWear::StrikeResult AdventureWeaponWear::strike( Inventory& inventory, int32 slot, float32 baseDamage, bool bThrown ) const
    {
        StrikeResult result;
        if ( slot < 0 || slot >= inventory.getSlotCount() )
            return result;
        const InventorySlot stack = inventory.getSlot( slot );
        if ( stack.isEmpty() )
            return result;
        result._itemID               = stack._itemID;
        result._damage               = baseDamage;
        result._durabilityLeft       = stack._durability;
        const ItemDef* pItem         = inventory.getCatalog().find( stack._itemID );
        const float32  maxDurability = pItem != nullptr ? pItem->_maxDurability : 0.0f;
        if ( maxDurability <= 0.0f )
            return result; // 닳지 않는 무기
        if ( stack._durability <= 0.0f )
        {
            result._damage = baseDamage * _settings._brokenDamageRatio; // 부서졌으나 서버가 가진 것이라 남아 있다
            return result;
        }
        const float32 wear = bThrown ? _settings._wearPerThrow : _settings._wearPerHit;
        (void)inventory.reduceSlotDurability( slot, wear );
        if ( inventory.getSlot( slot )._durability <= 0.0f ) // 로컬 무기는 칸이 비고 서버 개체는 0 으로 남는다
        {
            result._bBroke         = SW_TRUE;
            result._durabilityLeft = 0.0f;
            result._damage         = baseDamage * _settings._breakMultiplier;
            return result;
        }
        result._durabilityLeft     = inventory.getSlot( slot )._durability;
        const float32 warningLevel = maxDurability * _settings._warningRatio;
        result._bWarning           = stack._durability > warningLevel && result._durabilityLeft <= warningLevel ? SW_TRUE : SW_FALSE;
        return result;
    }
} // namespace sw
