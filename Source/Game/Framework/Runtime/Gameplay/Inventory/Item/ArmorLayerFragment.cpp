#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ArmorLayerFragment.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    SW_GAME_ITEM_FRAGMENT( ArmorLayer, ArmorLayerFragment );

    float32 ArmorLayerFragment::getReduction( StrikeKind kind ) const
    {
        switch ( kind )
        {
            case StrikeKind::Blunt:
                return _blunt;
            case StrikeKind::Slash:
                return _slash;
            case StrikeKind::Pierce:
                return _pierce;
        }
        return 0.0f;
    }

    float32 ArmorLayerFragment::computeDamageScale( const Equipment& equipment, const hashed_string& part, StrikeKind kind )
    {
        float32 scale = 1.0f;
        for ( const EquipmentSlot& slot : equipment.getSlots() )
        {
            if ( slot._item.isEmpty() || slot._bSuppressed == SW_TRUE )
                continue;
            const ArmorLayerFragment* pLayer = equipment.getCatalog().findFragment<ArmorLayerFragment>( slot._item._itemID );
            if ( pLayer != nullptr && VectorUtil::contains( pLayer->_listPart, part ) )
                scale *= 1.0f - pLayer->getReduction( kind );
        }
        return scale;
    }
} // namespace sw
