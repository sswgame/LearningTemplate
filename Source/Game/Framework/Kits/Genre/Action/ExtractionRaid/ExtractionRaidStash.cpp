#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidStash.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 탭 하나짜리 보관함의 설정입니다. 탭을 사서 늘리지 않으므로 통화 · 값이 없다. */
        StorageVaultDesc makeVaultDesc( const ExtractionRaidRules& rules )
        {
            StorageVaultDesc desc;
            desc._slotsPerTab = rules._stashSlots;
            desc._maxTabs     = 1;
            return desc;
        }

        ExtractionRaidAccount makeAccount( const ItemCatalog& items, const ExtractionRaidRules& rules, const QuestCatalog& quests )
        {
            return ExtractionRaidAccount{
                StorageVault{ items, makeVaultDesc( rules ) },
                Wallet{},
                QuestLog{ quests }
            };
        }
    } // namespace

    void ExtractionRaidSettlement::record( const ItemCatalog& items, const hashed_string& itemID, int32 count, bool bKept )
    {
        if ( bKept == false )
        {
            _lostCount += count;
            return;
        }
        const ItemDef* const pDef = items.find( itemID );
        _keptCount += count;
        _keptValue += pDef != nullptr ? pDef->_value * count : 0;
    }

    void ExtractionRaidAccount::serializeState( StateIO& io )
    {
        io.value( _vault );
        io.value( _wallet );
        io.value( _quests );
    }

    ExtractionRaidStash::ExtractionRaidStash( const ItemCatalog& items, const ExtractionRaidRules& rules, const QuestCatalog& quests )
        : _account{ makeAccount( items, rules, quests ) }
        , _bag{ items, rules._bagSlots }
        , _equipment{ items, rules.makeGearLayout(), nullptr, nullptr } // 세트 · 캐릭터 조건이 없는 판이다
        , _bLocked{ SW_FALSE }
    {
    }

    ExtractionRaidTransfer ExtractionRaidStash::take( int32 stashSlot, int32 count )
    {
        if ( isLocked() )
            return ExtractionRaidTransfer::Locked;
        const StorageResult result = _account._vault.withdraw( _bag, 0, stashSlot, count );
        if ( result == StorageResult::Ok )
            return ExtractionRaidTransfer::Done;
        return result == StorageResult::NoRoom ? ExtractionRaidTransfer::NoRoom : ExtractionRaidTransfer::Missing;
    }

    ExtractionRaidTransfer ExtractionRaidStash::store( int32 bagSlot, int32 count )
    {
        if ( isLocked() )
            return ExtractionRaidTransfer::Locked;
        const StorageResult result = _account._vault.deposit( _bag, bagSlot, count );
        if ( result == StorageResult::Ok )
            return ExtractionRaidTransfer::Done;
        return result == StorageResult::NoRoom ? ExtractionRaidTransfer::NoRoom : ExtractionRaidTransfer::Missing;
    }

    int32 ExtractionRaidStash::supply( const hashed_string& itemID, int32 count )
    {
        if ( isLocked() )
            return 0;
        const int32 maxStack = _bag.getCatalog().getMaxStack( itemID );
        int32       missing  = count - _account._vault.getItemCount( itemID );
        int32       supplied = 0;
        while ( missing > 0 )
        {
            vector<InventorySlot> listPiece( 1 ); // 겹침 수를 넘지 않는 조각 하나씩 넣는다
            listPiece[0]._itemID = itemID;
            listPiece[0]._count  = MathUtil::min( missing, maxStack );
            if ( _account._vault.receive( listPiece ) != StorageResult::Ok )
                break; // 보관함이 찼다 — 든 것이 보급보다 먼저다
            missing -= listPiece[0]._count;
            supplied += listPiece[0]._count;
        }
        return supplied;
    }

    int32 ExtractionRaidStash::loot( const hashed_string& itemID, int32 count )
    {
        return isLocked() ? _bag.addItem( itemID, count ) : 0;
    }

    bool ExtractionRaidStash::consume( const hashed_string& itemID, int32 count )
    {
        return _bag.consumeItem( itemID, count );
    }

    ExtractionRaidSettlement ExtractionRaidStash::settle( bool bExtracted )
    {
        ExtractionRaidSettlement settlement;
        if ( isLocked() == false )
            return settlement;
        for ( int32 slot = 0; slot < _bag.getSlotCount(); ++slot )
        {
            // 옮기면 칸이 비므로 id · 수를 먼저 읽는다.
            const hashed_string itemID = _bag.getSlot( slot )._itemID;
            const int32         count  = _bag.getSlot( slot )._count;
            if ( count <= 0 )
                continue;
            settlement.record( _bag.getCatalog(), itemID, count, bExtracted && _account._vault.deposit( _bag, slot, count ) == StorageResult::Ok );
        }
        // 낀 장비도 출격에 건 것이다. 가방 다음에 개체 상태째 보관함으로 가고, 자리가 없거나 돌아오지 못했으면 잃는다.
        vector<InventorySlot> listPiece( 1 );
        for ( const EquipmentSlot& worn : _equipment.getSlots() )
        {
            if ( worn._item.isEmpty() )
                continue;
            listPiece[0] = worn._item;
            settlement.record( _bag.getCatalog(), worn._item._itemID, worn._item._count, bExtracted && _account._vault.receive( listPiece ) == StorageResult::Ok );
        }
        _equipment.restoreWorn( vector<EquipmentSlot>{}, _bag ); // 빈 차림으로 바꾼다(가방으로 가는 것은 없다)
        _bag.clear();
        _bLocked = SW_FALSE;
        return settlement;
    }

    bool ExtractionRaidStash::equip( int32 bagSlot )
    {
        return _equipment.equipFromInventory( _bag, bagSlot ) == EquipResult::Ok;
    }

    bool ExtractionRaidStash::unequip()
    {
        for ( const EquipmentSlot& worn : _equipment.getSlots() )
        {
            if ( worn._item.isEmpty() )
                continue;
            const hashed_string slotName = worn._name; // 벗으면 칸 목록이 새로 놓인다
            return _equipment.unequipToInventory( slotName, _bag );
        }
        return false;
    }

    bool ExtractionRaidStash::sell( ShopManager& shops, const hashed_string& shopID, int32 stashSlot )
    {
        const InventorySlot* const pPiece = getVaultTab().findFilledSlot( stashSlot );
        if ( isLocked() || pPiece == nullptr )
            return false;
        return shops.sell( shopID, stashSlot, pPiece->_count, _account._wallet, _account._vault.getTab( 0 ) ) == ShopResult::Ok;
    }

    bool ExtractionRaidStash::buy( ShopManager& shops, const hashed_string& shopID, const hashed_string& itemID )
    {
        return isLocked() == false && shops.buy( shopID, itemID, 1, _account._wallet, _account._vault.getTab( 0 ) ) == ShopResult::Ok;
    }

    bool ExtractionRaidStash::craft( const RecipeCatalog& recipes, const hashed_string& recipeID )
    {
        // 창구의 제작은 대기열이 없어 제작기를 들고 있지 않는다. 제작대 · 레벨이 없는 제작법만 있다(`ExtractionRaidCatalog::validateCounter`).
        Crafter crafter{ recipes };
        return isLocked() == false && crafter.craft( recipeID, _account._vault.getTab( 0 ), hashed_string{}, 0, 1 ) == CraftResult::Ok;
    }

    bool ExtractionRaidStash::useQuest( const hashed_string& questID )
    {
        if ( isLocked() )
            return false;
        QuestLog& quests   = _account._quests;
        bool      bChanged = false;
        if ( quests.getStatus( questID ) != QuestStatus::Active )
        {
            bChanged = quests.start( questID, 0 ) == QuestStartResult::Ok;
        }
        else
        {
            const QuestStep* const     pStage    = quests.findCurrentStage( questID );
            const QuestProgress* const pProgress = quests.findProgress( questID );
            if ( pStage == nullptr || pProgress == nullptr )
                return false;
            const vector<int32> listCount = pProgress->_listCount; // 내는 사이 단계가 넘어가면 진행의 개수가 새 단계의 것이 된다
            const hashed_string deliverType{ ExtractionRaidCounter::kDeliverObjective };
            Inventory&          vaultTab = _account._vault.getTab( 0 );
            for ( size_t index = 0; index < pStage->_listObjective.size(); ++index )
            {
                const QuestObjective& objective = pStage->_listObjective[index];
                if ( objective._type != deliverType )
                    continue;
                const hashed_string& itemID = objective.getTargetName();
                const int32          amount = MathUtil::min( objective._count - listCount[index], vaultTab.getItemCount( itemID ) );
                if ( amount <= 0 || vaultTab.consumeItem( itemID, amount ) == false )
                    continue;
                (void)quests.notifyQuest( questID, deliverType, itemID, amount );
                bChanged = true;
            }
        }
        payRewards();
        return bChanged;
    }

    void ExtractionRaidStash::notifyKill( const hashed_string& botID )
    {
        (void)_account._quests.notify( hashed_string( ExtractionRaidCounter::kKillObjective ), botID );
        payRewards();
    }

    void ExtractionRaidStash::payRewards()
    {
        vector<QuestEvent> listEvent;
        _account._quests.pollEvents( listEvent );
        for ( const QuestEvent& event : listEvent )
        {
            if ( event._pReward == nullptr )
                continue;
            for ( const StatValue& value : event._pReward->_values.getValues() )
            {
                (void)_account._wallet.add( value._name, static_cast<int64>( value._value ) ); // 통화는 `validateCounter` 가 보았다
            }
        }
    }

    int32 ExtractionRaidStash::countCarriedItems() const
    {
        int32 count = countBagItems();
        for ( const EquipmentSlot& worn : _equipment.getSlots() )
        {
            count += worn._item.isEmpty() ? 0 : worn._item._count;
        }
        return count;
    }

    int32 ExtractionRaidStash::computeTotalCount( const Inventory& inventory )
    {
        int32 count = 0;
        for ( int32 slot = 0; slot < inventory.getSlotCount(); ++slot )
        {
            count += MathUtil::max( 0, inventory.getSlot( slot )._count );
        }
        return count;
    }

    bool ExtractionRaidStash::openAccount( const GameModeComponent& gameMode )
    {
        return PlayerStatsSubsystem::openProgress( gameMode, _account );
    }

    void ExtractionRaidStash::serializeState( StateIO& io )
    {
        io.value( _account );
        io.value( _bag );
        vector<EquipmentSlot> listWorn;
        _equipment.serializeWorn( io, listWorn );
        bool bLocked = _bLocked == SW_TRUE;
        io.value( bLocked );
        if ( io.isReading() == false || io.isOk() == false )
            return;
        _equipment.restoreWorn( listWorn, _bag ); // 끝까지 읽은 뒤 한 번에 낀다. 지금 칸에 낄 수 없는 것은 가방으로 간다
        _bLocked = bLocked ? SW_TRUE : SW_FALSE;
    }
} // namespace sw
