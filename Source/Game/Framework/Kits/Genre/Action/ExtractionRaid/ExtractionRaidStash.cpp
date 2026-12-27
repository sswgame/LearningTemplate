#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidStash.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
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

    ExtractionRaidStash::ExtractionRaidStash( const ItemCatalog& items, const ExtractionRaidRules& rules )
        : _vault{ items, makeVaultDesc( rules ) }
        , _bag{ items, rules._bagSlots }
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
            const bool bKept = bExtracted && _vault.deposit( _bag, slot, count ) == StorageResult::Ok;
            if ( bKept == false )
            {
                settlement._lostCount += count;
                continue;
            }
            const ItemDef* const pDef = _bag.getCatalog().find( itemID );
            settlement._keptCount += count;
            settlement._keptValue += pDef != nullptr ? pDef->_value * count : 0;
        }
        _bag.clear();
        _bLocked = SW_FALSE;
        return settlement;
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
        bool bLocked = _bLocked == SW_TRUE;
        io.value( bLocked );
        if ( io.isReading() && io.isOk() )
            _bLocked = bLocked ? SW_TRUE : SW_FALSE;
    }
} // namespace sw
