#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClientState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct EconomyClientStateInternal
        {
            /** @brief 화폐면 지갑 통화 이름, 아니면 비어 있습니다. */
            [[nodiscard]] static optional<hashed_string> findCurrencyName( const LedgerAssetID& assetID )
            {
                if ( assetID.getKind() != LedgerAssetKind::Currency )
                    return nullopt;
                return hashed_string( assetID.getName() );
            }

            /** @brief 쌓이는 아이템이면 아이템 id, 아니면 비어 있습니다. */
            [[nodiscard]] static optional<hashed_string> findItemName( const LedgerAssetID& assetID )
            {
                if ( assetID.getKind() != LedgerAssetKind::Item )
                    return nullopt;
                return hashed_string( assetID.getName() );
            }

            /** @brief 원장 잔액 가운데 @p findName 이 이름을 내는 것의 이름들입니다. 이름을 한 번만 만들어(hashed_string 은 만들 때마다 이름 표를 찾는다) 보유 항목마다 견준다. */
            static vector<hashed_string> collectNames( const vector<LedgerBalance>& listBalance, optional<hashed_string> ( *findName )( const LedgerAssetID& ) )
            {
                vector<hashed_string> listName;
                listName.reserve( listBalance.size() );
                for ( const LedgerBalance& balance : listBalance )
                {
                    const optional<hashed_string> listedName = findName( balance._assetID );
                    if ( listedName.has_value() )
                        listName.push_back( *listedName );
                }
                return listName;
            }

            /** @brief 서버 개체가 아닌 슬롯의 @p itemID 개수입니다. */
            static int32 countStack( const Inventory& inventory, const hashed_string& itemID )
            {
                int32 count = 0;
                for ( int32 slot = 0; slot < inventory.getSlotCount(); ++slot )
                {
                    const InventorySlot& held = inventory.getSlot( slot );
                    if ( held._itemID == itemID && held._instanceID == 0 )
                        count += held._count;
                }
                return count;
            }

            /** @brief 서버 개체가 아닌 슬롯에서 @p count 개를 뒤에서부터 뺍니다. */
            static void removeStack( Inventory& inoutInventory, const hashed_string& itemID, int32 count )
            {
                for ( int32 slot = inoutInventory.getSlotCount() - 1; slot >= 0 && count > 0; --slot )
                {
                    const InventorySlot& held = inoutInventory.getSlot( slot );
                    if ( held._itemID == itemID && held._instanceID == 0 )
                        count -= inoutInventory.takeFromSlot( slot, count )._count;
                }
            }

            /** @brief 서버가 정하는 칸만 덮습니다. 외형 피해 · 뗀 부품 · 꾸미기는 클라이언트의 것이라 둡니다. */
            static void applyState( const LedgerItemState& state, InventorySlot& inoutSlot )
            {
                inoutSlot._enhanceLevel     = state._enhanceLevel;
                inoutSlot._enhanceFailCount = state._enhanceFailCount;
                inoutSlot._durability       = state._durability;
                inoutSlot._listSocketed.clear();
                for ( const string& socketed : state._listSocketed )
                {
                    inoutSlot._listSocketed.push_back( hashed_string( socketed ) );
                }
                inoutSlot._listOption.clear();
                for ( const LedgerItemOption& option : state._listOption )
                {
                    inoutSlot._listOption.push_back( RolledOption{ hashed_string( option._id ), option._value } );
                }
                inoutSlot._evolution._listPastForm.clear();
                for ( const string& pastForm : state._listPastForm )
                {
                    inoutSlot._evolution._listPastForm.push_back( hashed_string( pastForm ) );
                }
                inoutSlot._evolution._declinedLevel = state._declinedLevel;
            }

            /** @brief 가방 · 넘침 목록에서 개체 @p instanceID 를 찾습니다. 가방 칸이면 그 번호를 @p outSlot 에 씁니다. */
            static const InventorySlot* findHeld( const Inventory& bag, uint64 instanceID, optional<int32>& outSlot )
            {
                outSlot.reset();
                for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
                {
                    if ( bag.getSlot( slot )._instanceID == instanceID )
                    {
                        outSlot = slot;
                        return &bag.getSlot( slot );
                    }
                }
                return VectorUtil::findBy<&InventorySlot::_instanceID>( bag.getOverflow(), instanceID );
            }

            static void setWalletBalance( Wallet& inoutWallet, const hashed_string& currency, int64 target )
            {
                const int64 current = inoutWallet.getBalance( currency );
                if ( target > current )
                    inoutWallet.add( currency, target - current );
                else if ( target < current )
                    inoutWallet.charge( currency, current - target ); // 빚(음수)까지 그대로 맞춘다. 원장이 원본이기 때문이다
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void EconomyClientState::applyToWallet( const vector<LedgerBalance>& listBalance, bool bSnapshot, Wallet& inoutWallet )
    {
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<hashed_string> currency = EconomyClientStateInternal::findCurrencyName( balance._assetID );
            if ( currency.has_value() )
                EconomyClientStateInternal::setWalletBalance( inoutWallet, *currency, balance._amount );
        }
        if ( bSnapshot == false )
            return;
        const vector<WalletBalance> listWallet = inoutWallet.getBalances(); // 아래에서 바꾸므로 복사한다
        const vector<hashed_string> listListed = EconomyClientStateInternal::collectNames( listBalance, &EconomyClientStateInternal::findCurrencyName );
        for ( const WalletBalance& walletBalance : listWallet )
        {
            const bool bListed = VectorUtil::contains( listListed, walletBalance._currency );
            if ( bListed == false && walletBalance._amount != 0 )
                EconomyClientStateInternal::setWalletBalance( inoutWallet, walletBalance._currency, 0 );
        }
    }

    int32 EconomyClientState::applyToInventory( const vector<LedgerBalance>& listBalance, bool bSnapshot, Inventory& inoutInventory )
    {
        // 스냅샷이면 원장에 없는 아이템을 먼저 뺀다. 빈 슬롯이 생긴 뒤에 넣어야 슬롯이 모자라지 않는다.
        if ( bSnapshot )
        {
            vector<hashed_string> listHeld;
            for ( int32 slot = 0; slot < inoutInventory.getSlotCount(); ++slot )
            {
                const InventorySlot& held = inoutInventory.getSlot( slot );
                if ( held.isEmpty() == false && held._instanceID == 0 )
                    VectorUtil::addUnique( listHeld, held._itemID );
            }
            const vector<hashed_string> listListed = EconomyClientStateInternal::collectNames( listBalance, &EconomyClientStateInternal::findItemName );
            for ( const hashed_string& itemID : listHeld )
            {
                if ( VectorUtil::contains( listListed, itemID ) )
                    continue;
                EconomyClientStateInternal::removeStack( inoutInventory, itemID, EconomyClientStateInternal::countStack( inoutInventory, itemID ) );
            }
        }
        int32 overflowCount = 0;
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<hashed_string> foundItemID = EconomyClientStateInternal::findItemName( balance._assetID );
            if ( foundItemID.has_value() == false )
                continue;
            const hashed_string& itemID  = *foundItemID;
            const int64          target  = balance._amount > 0 ? balance._amount : 0; // 아이템의 빚은 0으로 반영한다
            const int64          current = EconomyClientStateInternal::countStack( inoutInventory, itemID );
            if ( target > current )
            {
                const int32 wanted = static_cast<int32>( target - current );
                overflowCount += wanted - inoutInventory.addItem( itemID, wanted );
            }
            else if ( target < current )
            {
                EconomyClientStateInternal::removeStack( inoutInventory, itemID, static_cast<int32>( current - target ) );
            }
        }
        return overflowCount;
    }

    int32 EconomyClientState::applyItemsToInventory( const vector<LedgerBalance>& listBalance, const vector<LedgerItem>& listItem, bool bSnapshot, Inventory& inoutBag, Equipment* pEquipment )
    {
        vector<uint64> listOwned;
        vector<uint64> listLost;
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<uint64> instanceID = balance._assetID.getInstanceID();
            if ( instanceID.has_value() )
                ( balance._amount > 0 ? listOwned : listLost ).push_back( *instanceID );
        }
        auto isLost = [bSnapshot, &listOwned, &listLost]( uint64 instanceID )
        {
            if ( instanceID == 0 )
                return false;
            return bSnapshot ? VectorUtil::contains( listOwned, instanceID ) == false : VectorUtil::contains( listLost, instanceID );
        };
        // 잃은 것을 먼저 뺀다. 빈 슬롯이 생긴 뒤에 넣어야 슬롯이 모자라지 않는다.
        if ( pEquipment != nullptr )
        {
            const vector<EquipmentSlot> listWorn = pEquipment->getSlots(); // 아래에서 바꾸므로 복사한다
            for ( const EquipmentSlot& worn : listWorn )
            {
                if ( worn._item.isEmpty() == false && isLost( worn._item._instanceID ) )
                    (void)pEquipment->destroyEquipped( worn._name, inoutBag ); // 앞에서 함께 벗겨진 칸이면 이미 비어 있다
            }
        }
        for ( int32 slot = 0; slot < inoutBag.getSlotCount(); ++slot )
        {
            if ( inoutBag.getSlot( slot ).isEmpty() == false && isLost( inoutBag.getSlot( slot )._instanceID ) )
                (void)inoutBag.takeFromSlot( slot, 1 );
        }

        int32 skippedCount = 0;
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<uint64> instanceID = balance._assetID.getInstanceID();
            if ( instanceID.has_value() == false || balance._amount <= 0 )
                continue;
            const LedgerItem* const    pItem = VectorUtil::findBy<&LedgerItem::_assetID>( listItem, balance._assetID );
            const EquipmentSlot* const pWorn = pEquipment != nullptr ? VectorUtil::findIf( pEquipment->getSlots(), [&instanceID]( const EquipmentSlot& worn )
            { return worn._item._instanceID == *instanceID; } )
                                                                     : nullptr;
            optional<int32>            bagSlot;
            const InventorySlot* const pHeld = pWorn != nullptr ? &pWorn->_item : EconomyClientStateInternal::findHeld( inoutBag, *instanceID, bagSlot );
            if ( pItem == nullptr )
            {
                skippedCount += pHeld == nullptr ? 1 : 0;
                continue;
            }
            InventorySlot updated{};
            if ( pHeld != nullptr )
            {
                updated = *pHeld;
            }
            else
            {
                const LedgerAssetID definition = balance._assetID.getDefinitionID();
                updated._itemID                = hashed_string( definition.getName() );
                updated._count                 = 1;
                updated._instanceID            = *instanceID;
            }
            EconomyClientStateInternal::applyState( pItem->_state, updated );
            if ( pWorn != nullptr )
            {
                const hashed_string slotName = pWorn->_name;
                (void)pEquipment->setEquippedInstance( slotName, updated );
            }
            else if ( bagSlot.has_value() )
            {
                (void)inoutBag.setSlotInstance( *bagSlot, updated );
            }
            else if ( pHeld == nullptr && inoutBag.addStack( updated ) == false )
            {
                ++skippedCount;
            }
        }
        return skippedCount;
    }
} // namespace sw
