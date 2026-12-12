#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleLoadout.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw
{
    BattleRoyaleLoadout::BattleRoyaleLoadout()
        : _pCatalog{ nullptr }
        , _pItemCatalog{ nullptr }
        , _helmet{}
        , _vest{}
        , _backpackID{}
    {
    }

    void BattleRoyaleLoadout::initialize( const BattleRoyaleCatalog& catalog, const ItemCatalog& itemCatalog )
    {
        _pCatalog     = &catalog;
        _pItemCatalog = &itemCatalog;
        _helmet       = BattleRoyaleArmorSlot{};
        _vest         = BattleRoyaleArmorSlot{};
        _backpackID   = hashed_string{};
    }

    bool BattleRoyaleLoadout::tryEquipArmor( const hashed_string& itemID, float32 durability )
    {
        const BattleRoyaleArmorFragment* pDef = _pItemCatalog != nullptr ? _pItemCatalog->findFragment<BattleRoyaleArmorFragment>( itemID ) : nullptr;
        // 내구도 0 은 부서진 방어구다. 입히면 다음 한 방을 공짜로 막고, 저장한 상태는 `readState` 가 거절해 세이브가 깨진다.
        const bool bBroken = durability == 0.0f || MathUtil::isNan( durability );
        if ( pDef == nullptr || bBroken )
            return false;
        BattleRoyaleArmorSlot& slot = pDef->_kind == BattleRoyaleArmorKind::Helmet ? _helmet : _vest;
        slot._pDef                  = pDef;
        slot._itemID                = itemID;
        slot._durability            = durability < 0.0f ? pDef->_durability : MathUtil::min( durability, pDef->_durability );
        return true;
    }

    bool BattleRoyaleLoadout::tryEquipBackpack( const hashed_string& itemID, Inventory& inoutInventory )
    {
        const bool bNamed         = itemID.empty() == false;
        const bool bKnownBackpack = bNamed && _pItemCatalog != nullptr && _pItemCatalog->findFragment<BattleRoyaleBackpackFragment>( itemID ) != nullptr;
        if ( bNamed && bKnownBackpack == false )
            return false;
        const float32 limit = computeCarryLimit( itemID );
        if ( inoutInventory.computeWeight() > limit )
            return false;
        if ( inoutInventory.setMaxWeight( limit ) == false )
            return false;
        _backpackID = itemID;
        return true;
    }

    BattleRoyaleArmorResult BattleRoyaleLoadout::absorbDamage( float32 damage, BattleRoyaleHitZone hitZone )
    {
        BattleRoyaleArmorResult result;
        result._damage                            = MathUtil::max( 0.0f, damage );
        BattleRoyaleArmorSlot* pSlot              = hitZone == BattleRoyaleHitZone::Head ? &_helmet : ( hitZone == BattleRoyaleHitZone::Body ? &_vest : nullptr );
        const bool             bNoArmorAbsorption = pSlot == nullptr || pSlot->isEmpty() || result._damage <= 0.0f;
        if ( bNoArmorAbsorption )
            return result;
        result._absorbed = result._damage * pSlot->_pDef->_reduction;
        result._damage -= result._absorbed;
        if ( DepletingValue::take( pSlot->_durability, damage )._bDepleted == SW_TRUE )
        {
            *pSlot          = BattleRoyaleArmorSlot{};
            result._bBroken = SW_TRUE;
        }
        return result;
    }

    bool BattleRoyaleLoadout::tryReload( WeaponState& inoutWeapon, Inventory& inoutInventory ) const
    {
        const WeaponDef& def = inoutWeapon.getDef();
        if ( inoutWeapon.isReloading() || inoutWeapon.getMagazineAmmo() >= def._magazineSize )
            return false;
        if ( def._ammoID.empty() == false )
        {
            const int32 needed  = def._magazineSize - inoutWeapon.getMagazineAmmo() - inoutWeapon.getReserveAmmo();
            const int32 room    = def._maxReserveAmmo - inoutWeapon.getReserveAmmo();
            const int32 takeNow = MathUtil::min( MathUtil::min( needed, room ), inoutInventory.getItemCount( def._ammoID.key() ) );
            if ( takeNow > 0 )
            {
                if ( inoutInventory.consumeItem( def._ammoID.key(), takeNow ) == false )
                    return false;
                inoutWeapon.addReserveAmmo( takeNow );
            }
        }
        return inoutWeapon.startReload();
    }

    float32 BattleRoyaleLoadout::computeCarryLimit() const
    {
        return computeCarryLimit( _backpackID );
    }

    float32 BattleRoyaleLoadout::computeCarryLimit( const hashed_string& backpackID ) const
    {
        if ( _pCatalog == nullptr || _pItemCatalog == nullptr )
            return 0.0f;
        const BattleRoyaleBackpackFragment* pBackpack = backpackID.empty() ? nullptr : _pItemCatalog->findFragment<BattleRoyaleBackpackFragment>( backpackID );
        return _pCatalog->getPlayerSettings()._baseCarryWeight + ( pBackpack != nullptr ? pBackpack->_capacity : 0.0f );
    }

    void BattleRoyaleLoadout::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr && _pItemCatalog != nullptr ) == false )
            return;
        // 헬멧, 조끼 순서로 놓는다. 방어구는 그 슬롯의 것이어야 한다
        BattleRoyaleArmorSlot* arrSlot[2] = { &_helmet, &_vest };
        for ( int32 slotIndex = 0; slotIndex < 2; ++slotIndex )
        {
            BattleRoyaleArmorSlot& slot    = *arrSlot[slotIndex];
            hashed_string          armorID = slot._pDef != nullptr ? slot._itemID : hashed_string{};
            io.value( armorID );
            io.value( slot._durability );
            if ( io.isWriting() )
                continue;
            if ( io.isOk() == false )
                return;
            if ( armorID.empty() )
            {
                slot = BattleRoyaleArmorSlot{};
                continue;
            }
            slot._pDef               = _pItemCatalog->findFragment<BattleRoyaleArmorFragment>( armorID );
            slot._itemID             = armorID;
            const bool bHelmetSlot   = slotIndex == 0;
            const bool bSlotMatches  = slot._pDef != nullptr && ( slot._pDef->_kind == BattleRoyaleArmorKind::Helmet ) == bHelmetSlot;
            const bool bDurableValid = 0.0f < slot._durability && slot._durability <= ( slot._pDef != nullptr ? slot._pDef->_durability : 0.0f );
            if ( io.check( bSlotMatches && bDurableValid ) == false )
                return;
        }
        io.value( _backpackID );
        if ( io.isReading() )
            io.check( _backpackID.empty() || _pItemCatalog->findFragment<BattleRoyaleBackpackFragment>( _backpackID ) != nullptr );
    }

} // namespace sw
