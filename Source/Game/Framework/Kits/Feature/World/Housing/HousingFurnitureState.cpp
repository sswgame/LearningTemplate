#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Housing/HousingFurnitureState.h"

#include "Core/Algorithm/ContainerUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

namespace sw
{
    namespace
    {
        struct HousingFurnitureStateInternal
        {
            /** @brief 배치의 부품입니다. 없는 배치면 nullptr 입니다. */
            static const HousingPartDef* findPartOf( const HousingLayout& layout, uint32 placementID )
            {
                const HousingPlacement* pPlacement = layout.findPlacement( placementID );
                return pPlacement != nullptr ? layout.getCatalog()->findPart( pPlacement->_partID ) : nullptr;
            }
        };
    } // namespace

    HousingFurnitureState::HousingFurnitureState()
        : _listChest{}
        , _seatPlacementID{ 0 }
        , _openPlacementID{ 0 }
        , _restedUntilDay{ 0 }
    {
    }

    void HousingFurnitureState::clear()
    {
        _listChest.clear();
        _seatPlacementID = 0;
        _openPlacementID = 0;
        _restedUntilDay  = 0;
    }

    HousingUseResult HousingFurnitureState::use( HousingLayout& layout, uint32 placementID, int32 today )
    {
        const HousingPartDef* pPart = HousingFurnitureStateInternal::findPartOf( layout, placementID );
        if ( pPart == nullptr )
            return HousingUseResult::UnknownPlacement;
        switch ( pPart->_function )
        {
            case HousingFurnitureFunction::Light:
            {
                layout.setSwitched( placementID, layout.findPlacement( placementID )->_bSwitchedOn == false );
                return HousingUseResult::Ok;
            }
            case HousingFurnitureFunction::Seat:
            {
                _seatPlacementID = _seatPlacementID == placementID ? 0 : placementID;
                syncLocks( layout );
                return HousingUseResult::Ok;
            }
            case HousingFurnitureFunction::Bed:
            {
                vector<HousingRoom> listRoom;
                layout.computeRooms( listRoom );
                for ( const HousingRoom& room : listRoom )
                {
                    if ( ContainerUtil::contains( room._listPlacementID, placementID ) == false )
                        continue;
                    const HousingPartCatalogRootDef& root = layout.getCatalog()->getRoot();
                    _restedUntilDay                       = today + root._restBaseDays + room._decor / root._restDecorPerDay;
                    return HousingUseResult::Ok;
                }
                return HousingUseResult::NotInRoom;
            }
            case HousingFurnitureFunction::Storage:
            case HousingFurnitureFunction::Workbench:
            {
                _openPlacementID = placementID;
                return HousingUseResult::Ok;
            }
            case HousingFurnitureFunction::None:
            case HousingFurnitureFunction::Count:
            {
                return HousingUseResult::NotFurniture;
            }
        }
        return HousingUseResult::NotFurniture;
    }

    HousingUseResult HousingFurnitureState::deposit( HousingLayout& layout, const ItemCatalog& items, uint32 placementID, Inventory& bag, const hashed_string& itemID, int32 count )
    {
        const HousingPartDef* pPart = HousingFurnitureStateInternal::findPartOf( layout, placementID );
        if ( pPart == nullptr )
            return HousingUseResult::UnknownPlacement;
        if ( pPart->_function != HousingFurnitureFunction::Storage )
            return HousingUseResult::NotFurniture;
        const optional<int32> bagSlot = bag.findFirstSlot( itemID );
        if ( bagSlot.has_value() == false )
            return HousingUseResult::Refused;
        Chest* pChest = findChest( placementID );
        if ( pChest == nullptr )
        {
            _listChest.push_back( makeChest( items, layout, *pPart, placementID ) );
            pChest = &_listChest.back();
        }
        if ( pChest->_vault.deposit( bag, *bagSlot, count ) != StorageResult::Ok )
            return HousingUseResult::Refused;
        syncLocks( layout );
        return HousingUseResult::Ok;
    }

    HousingUseResult HousingFurnitureState::withdraw( HousingLayout& layout, uint32 placementID, Inventory& bag, const hashed_string& itemID, int32 count )
    {
        Chest* pChest = findChest( placementID );
        if ( pChest == nullptr )
            return HousingUseResult::Refused;
        const optional<int32> slot = pChest->_vault.getTab( 0 ).findFirstSlot( itemID );
        if ( slot.has_value() == false || pChest->_vault.withdraw( bag, 0, *slot, count ) != StorageResult::Ok )
            return HousingUseResult::Refused;
        syncLocks( layout );
        return HousingUseResult::Ok;
    }

    int32 HousingFurnitureState::getStoredItemCount() const
    {
        int32 total = 0;
        for ( const Chest& chest : _listChest )
        {
            const Inventory& tab = chest._vault.getTab( 0 );
            for ( int32 slot = 0; slot < tab.getSlotCount(); ++slot )
            {
                total += tab.getSlot( slot ).isEmpty() ? 0 : tab.getSlot( slot )._count;
            }
        }
        return total;
    }

    void HousingFurnitureState::serializeFurniture( StateIO& io, HousingLayout& layout, const ItemCatalog* pItems )
    {
        io.value( _restedUntilDay );
        // 빈 보관함은 싣지 않는다 — 치운 배치의 빈 보관함이 남아도 읽기가 없는 배치를 만나지 않는다(내용 있는 것은 잠겨 있다).
        uint32 chestCount = 0;
        for ( const Chest& chest : _listChest )
        {
            chestCount += isEmpty( chest ) ? 0 : 1;
        }
        io.count( sizeof( uint32 ), chestCount );
        if ( io.isWriting() )
        {
            for ( Chest& chest : _listChest )
            {
                if ( isEmpty( chest ) )
                    continue;
                io.value( chest._placementID );
                io.value( chest._vault );
            }
            return;
        }
        _listChest.clear();
        _seatPlacementID = 0;
        _openPlacementID = 0;
        for ( uint32 index = 0; index < chestCount && io.isOk(); ++index )
        {
            uint32 placementID = 0;
            io.value( placementID );
            const HousingPartDef* pPart    = HousingFurnitureStateInternal::findPartOf( layout, placementID );
            const bool            bStorage = pPart != nullptr && pPart->_function == HousingFurnitureFunction::Storage;
            const bool            bKnown   = bStorage && pItems != nullptr && findChest( placementID ) == nullptr;
            if ( io.check( bKnown ) == false )
                return;
            _listChest.push_back( makeChest( *pItems, layout, *pPart, placementID ) );
            io.value( _listChest.back()._vault );
        }
        syncLocks( layout );
    }

    HousingFurnitureState::Chest* HousingFurnitureState::findChest( uint32 placementID )
    {
        for ( Chest& chest : _listChest )
        {
            if ( chest._placementID == placementID )
                return &chest;
        }
        return nullptr;
    }

    bool HousingFurnitureState::isEmpty( const Chest& chest )
    {
        const Inventory& tab = chest._vault.getTab( 0 );
        return tab.countEmptySlots() == tab.getSlotCount();
    }

    HousingFurnitureState::Chest HousingFurnitureState::makeChest( const ItemCatalog& items, const HousingLayout& layout, const HousingPartDef& part, uint32 placementID )
    {
        const StorageVaultDesc desc{ layout.getCatalog()->getRoot()._currency, 0, part._storageSlots, 1 };
        return Chest{
            StorageVault{ items, desc },
            placementID
        };
    }

    void HousingFurnitureState::syncLocks( HousingLayout& layout ) const
    {
        vector<uint32> listLocked;
        if ( _seatPlacementID != 0 )
            listLocked.push_back( _seatPlacementID );
        for ( const Chest& chest : _listChest )
        {
            if ( isEmpty( chest ) == false )
                listLocked.push_back( chest._placementID );
        }
        layout.setLockedPlacements( std::move( listLocked ) );
    }
} // namespace sw
