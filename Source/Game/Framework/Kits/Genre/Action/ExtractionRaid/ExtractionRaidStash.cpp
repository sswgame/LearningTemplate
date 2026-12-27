#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidStash.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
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

    ExtractionRaidStash::ExtractionRaidStash( const ItemCatalog& items, const ExtractionRaidRules& rules )
        : _vault{ items, makeVaultDesc( rules ) }
        , _bag{ items, rules._bagSlots }
        , _equipment{ items, rules._armorSlot.view(), nullptr, nullptr } // 세트 · 캐릭터 조건이 없는 판이다
        , _bLocked{ SW_FALSE }
    {
    }

    ExtractionRaidTransfer ExtractionRaidStash::take( int32 stashSlot, int32 count )
    {
        if ( isLocked() )
            return ExtractionRaidTransfer::Locked;
        const StorageResult result = _vault.withdraw( _bag, 0, stashSlot, count );
        if ( result == StorageResult::Ok )
            return ExtractionRaidTransfer::Done;
        return result == StorageResult::NoRoom ? ExtractionRaidTransfer::NoRoom : ExtractionRaidTransfer::Missing;
    }

    ExtractionRaidTransfer ExtractionRaidStash::store( int32 bagSlot, int32 count )
    {
        if ( isLocked() )
            return ExtractionRaidTransfer::Locked;
        const StorageResult result = _vault.deposit( _bag, bagSlot, count );
        if ( result == StorageResult::Ok )
            return ExtractionRaidTransfer::Done;
        return result == StorageResult::NoRoom ? ExtractionRaidTransfer::NoRoom : ExtractionRaidTransfer::Missing;
    }

    int32 ExtractionRaidStash::supply( const hashed_string& itemID, int32 count )
    {
        if ( isLocked() )
            return 0;
        const int32 maxStack = _bag.getCatalog().getMaxStack( itemID );
        int32       missing  = count - _vault.getItemCount( itemID );
        int32       supplied = 0;
        while ( missing > 0 )
        {
            vector<InventorySlot> listPiece( 1 ); // 겹침 수를 넘지 않는 조각 하나씩 넣는다
            listPiece[0]._itemID = itemID;
            listPiece[0]._count  = MathUtil::min( missing, maxStack );
            if ( _vault.receive( listPiece ) != StorageResult::Ok )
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
            settlement.record( _bag.getCatalog(), itemID, count, bExtracted && _vault.deposit( _bag, slot, count ) == StorageResult::Ok );
        }
        // 낀 장비도 출격에 건 것이다. 가방 다음에 개체 상태째 보관함으로 가고, 자리가 없거나 돌아오지 못했으면 잃는다.
        vector<InventorySlot> listPiece( 1 );
        for ( const EquipmentSlot& worn : _equipment.getSlots() )
        {
            if ( worn._item.isEmpty() )
                continue;
            listPiece[0] = worn._item;
            settlement.record( _bag.getCatalog(), worn._item._itemID, worn._item._count, bExtracted && _vault.receive( listPiece ) == StorageResult::Ok );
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

    bool ExtractionRaidStash::load( const GameModeComponent& gameMode )
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr || pStats->readProgress( gameMode, _vault ) )
            return true;
        SW_LOG_ERROR_ID( "ExtractionRaid.StashRefused", "[ExtractionRaid] 보관함 파일 '%#' 을 읽지 못했습니다 - 빈 보관함으로 열고 파일은 그대로 둡니다", string( gameMode.getProgressFile() ).c_str() );
        return false;
    }

    void ExtractionRaidStash::save( const GameModeComponent& gameMode ) const
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr || pStats->writeProgress( gameMode, _vault ) == false )
            SW_LOG_WARNING_ID( "ExtractionRaid.StashNotSaved", "[ExtractionRaid] 보관함 파일 '%#' 을 쓰지 못했습니다 - 이 판이 끝나면 보관함이 사라집니다", string( gameMode.getProgressFile() ).c_str() );
    }

    void ExtractionRaidStash::serializeState( StateIO& io )
    {
        io.value( _vault );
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
