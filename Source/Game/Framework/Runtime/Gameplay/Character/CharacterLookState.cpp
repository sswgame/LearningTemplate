#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterLookState.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    CharacterLookState CharacterLookState::capture( const GameObject& body )
    {
        CharacterLookState                      look;
        const CharacterIdentityComponent* const pIdentity = body.getComponent<CharacterIdentityComponent>();
        if ( pIdentity != nullptr )
        {
            look._seed  = pIdentity->getIdentity()._seed;
            look._scale = pIdentity->getIdentity()._scale;
        }
        const CharacterEquipmentComponent* const pEquipment = body.getComponent<CharacterEquipmentComponent>();
        if ( pEquipment == nullptr || pEquipment->isStarted() == false )
            return look;
        for ( const EquipmentSlot& slot : pEquipment->requireEquipment().getSlots() )
        {
            if ( slot._item.isEmpty() )
                continue;
            CharacterWornItem& worn = look._listWorn.emplace_back();
            worn._slotHash          = slot._name.getHash();
            worn._itemHash          = slot._item._itemID.getHash();
        }
        return look;
    }

    CharacterRecord CharacterLookState::makeRecord( const AssetRef<CharacterCatalog>& catalog, const CatalogKey<CharacterDef>& characterID ) const
    {
        CharacterRecord record;
        record._identity._catalog     = catalog;
        record._identity._characterID = characterID;
        record._identity._seed        = _seed;
        record._identity._scale       = _scale;
        return record;
    }

    bool CharacterLookState::wearOn( GameObject& body ) const
    {
        CharacterEquipmentComponent* const pEquipment = body.getComponent<CharacterEquipmentComponent>();
        if ( pEquipment == nullptr )
            return true; // 같은 프리팹의 서버 몸에도 장비가 없다
        return pEquipment->mirrorServerItems( [this]( Inventory& bag, Equipment& equipment )
        {
            vector<EquipmentSlot> listWorn;
            for ( const CharacterWornItem& worn : _listWorn )
            {
                const ItemDef* const pItem = equipment.getCatalog().findIf( [&worn]( const ItemDef& item )
                { return item._id.getHash() == worn._itemHash; } );
                for ( const EquipmentSlot& slot : equipment.getSlots() )
                {
                    if ( pItem == nullptr || slot._name.getHash() != worn._slotHash )
                        continue;
                    EquipmentSlot& restored = listWorn.emplace_back( slot );
                    restored._item          = InventorySlot{};
                    restored._item._itemID  = pItem->_id;
                    restored._item._count   = 1;
                }
            }
            if ( listWorn.size() != _listWorn.size() )
                SW_LOG_ERROR_ID( "CharacterLook.UnknownItem", "서버가 보낸 장비 %# 개 가운데 %# 개만 이 빌드의 칸 · 아이템에 있다", static_cast<uint32>( _listWorn.size() ), static_cast<uint32>( listWorn.size() ) );
            equipment.restoreWorn( listWorn, bag );
        } );
    }
} // namespace sw
