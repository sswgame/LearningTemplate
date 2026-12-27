#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Core/Container/EnumArray.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    namespace
    {
        struct InventoryCommandInternal
        {
            /** 범위만 본다 — 빈 칸은 `EmptySlot` 으로 따로 알린다(`Inventory::findFilledSlot` 은 둘을 가르지 않는다). */
            static bool isBagSlot( const Inventory& bag, int32 slot ) { return 0 <= slot && slot < bag.getSlotCount(); }

            /** @brief 꺼낼 칸 @p slot 이 가방 안이고 비지 않았는지 봅니다. 칸을 꺼내는 명령이 모두 먼저 거친다. */
            static InventoryCommandResult evaluateFilledSlot( const Inventory& bag, int32 slot )
            {
                if ( isBagSlot( bag, slot ) == false )
                    return InventoryCommandResult::InvalidSlot;
                return bag.getSlot( slot ).isEmpty() ? InventoryCommandResult::EmptySlot : InventoryCommandResult::Ok;
            }

            static InventoryCommandResult toResult( EquipResult result )
            {
                // 줄 순서는 `EquipResult` 열거자 순서다. 열거자를 더하면 항목 수가 어긋나 컴파일이 멈춘다.
                static constexpr auto kArrResult = EnumArray<EquipResult, InventoryCommandResult>::makeKeyed( {
                    {                EquipResult::Ok,          InventoryCommandResult::Ok},
                    // Ok
                    {       EquipResult::UnknownSlot, InventoryCommandResult::InvalidSlot},
                    // UnknownSlot
                    {       EquipResult::UnknownItem,     InventoryCommandResult::Refused},
                    // UnknownItem
                    {         EquipResult::WrongSlot,     InventoryCommandResult::Refused},
                    // WrongSlot
                    {     EquipResult::InventoryFull,      InventoryCommandResult::NoRoom},
                    // InventoryFull
                    {   EquipResult::ConditionNotMet,     InventoryCommandResult::Refused},
                    // ConditionNotMet
                    {EquipResult::RefusedByDependent,     InventoryCommandResult::Refused},
                    // RefusedByDependent
                    {         EquipResult::EmptySlot,   InventoryCommandResult::EmptySlot},
                    // EmptySlot
                    {          EquipResult::Excluded,     InventoryCommandResult::Refused},
                } ); // Excluded
                return kArrResult[result];
            }
        };
    } // namespace

    InventoryCommandResult InventoryCommand::moveItem( Inventory& bag, int32 fromSlot, int32 toSlot )
    {
        using Internal                      = InventoryCommandInternal;
        const InventoryCommandResult filled = Internal::evaluateFilledSlot( bag, fromSlot );
        if ( filled != InventoryCommandResult::Ok )
            return filled;
        if ( Internal::isBagSlot( bag, toSlot ) == false || toSlot == fromSlot )
            return InventoryCommandResult::InvalidSlot;
        return bag.moveSlot( fromSlot, toSlot ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
    }

    InventoryCommandResult InventoryCommand::splitItem( Inventory& bag, int32 fromSlot, int32 count )
    {
        const InventoryCommandResult filled = InventoryCommandInternal::evaluateFilledSlot( bag, fromSlot );
        if ( filled != InventoryCommandResult::Ok )
            return filled;
        // 나누기는 일부만이다 — 전부를 떼면 옮기기이고, 가진 것보다 많으면 복제 요청이다.
        if ( count < 1 || count >= bag.getSlot( fromSlot )._count )
            return InventoryCommandResult::InvalidCount;
        if ( bag.countEmptySlots() <= 0 )
            return InventoryCommandResult::NoRoom;
        return bag.splitSlot( fromSlot, count ).has_value() ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
    }

    InventoryCommandResult InventoryCommand::dropItem( Inventory& bag, int32 fromSlot, int32 count, vector<InventorySlot>& outListDropped )
    {
        const InventoryCommandResult filled = InventoryCommandInternal::evaluateFilledSlot( bag, fromSlot );
        if ( filled != InventoryCommandResult::Ok )
            return filled;
        const InventorySlot& from = bag.getSlot( fromSlot );
        if ( bag.getCatalog().isBound( from._itemID ) || from.isServerItem() )
            return InventoryCommandResult::Refused; // 귀속 · 서버 개체는 가방을 떠나지 못한다
        if ( count < 1 || count > from._count )
            return InventoryCommandResult::InvalidCount;
        outListDropped.push_back( bag.takeFromSlot( fromSlot, count ) );
        return InventoryCommandResult::Ok;
    }

    InventoryCommandResult InventoryCommand::evaluateEquipItem( const Inventory& bag, const Equipment& equipment, int32 fromSlot, const hashed_string& equipSlot )
    {
        using Internal                      = InventoryCommandInternal;
        const InventoryCommandResult filled = Internal::evaluateFilledSlot( bag, fromSlot );
        if ( filled != InventoryCommandResult::Ok )
            return filled;
        const hashed_string itemID = bag.getSlot( fromSlot )._itemID;
        const hashed_string slot   = equipSlot.empty() ? equipment.findSlotFor( itemID ) : equipSlot;
        if ( slot.empty() || equipment.hasSlot( slot ) == false )
            return InventoryCommandResult::InvalidSlot;
        return Internal::toResult( equipment.evaluateEquip( slot, itemID ) );
    }

    InventoryCommandResult InventoryCommand::equipItem( Inventory& bag, Equipment& equipment, int32 fromSlot, const hashed_string& equipSlot )
    {
        const InventoryCommandResult checked = evaluateEquipItem( bag, equipment, fromSlot, equipSlot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        return InventoryCommandInternal::toResult( equipment.equipFromInventory( bag, fromSlot, equipSlot ) );
    }

    InventoryCommandResult InventoryCommand::unequipItem( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot )
    {
        if ( equipment.hasSlot( equipSlot ) == false )
            return InventoryCommandResult::InvalidSlot;
        const InventorySlot* const pWorn = equipment.findEquipped( equipSlot );
        if ( pWorn == nullptr || pWorn->isEmpty() )
            return InventoryCommandResult::EmptySlot;
        if ( bag.countEmptySlots() <= 0 )
            return InventoryCommandResult::NoRoom;
        return equipment.unequipToInventory( equipSlot, bag ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
    }

    InventoryCommandResult InventoryCommand::evaluateUseItem( const Inventory& bag, int32 fromSlot )
    {
        const InventoryCommandResult filled = InventoryCommandInternal::evaluateFilledSlot( bag, fromSlot );
        if ( filled != InventoryCommandResult::Ok )
            return filled;
        const InventorySlot& from = bag.getSlot( fromSlot );
        if ( from.isServerItem() )
            return InventoryCommandResult::Refused; // 쓰면 사라지는 일은 서버만 한다
        const ItemDef* const pItem = bag.getCatalog().find( from._itemID );
        return pItem != nullptr && pItem->_useEffect.empty() == false ? InventoryCommandResult::Ok : InventoryCommandResult::NotUsable;
    }

    InventoryCommandResult InventoryCommand::useItem( Inventory& bag, int32 fromSlot )
    {
        const InventoryCommandResult checked = evaluateUseItem( bag, fromSlot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        (void)bag.takeFromSlot( fromSlot, 1 ); // 쓴 하나는 사라진다 — 효과는 게임이 결과를 보고 건다
        return InventoryCommandResult::Ok;
    }

    InventoryCommandResult InventoryCommand::giveItem( Inventory& bag, const hashed_string& itemID, int32 count )
    {
        if ( bag.getCatalog().find( itemID ) == nullptr )
            return InventoryCommandResult::Refused;
        if ( count < 1 )
            return InventoryCommandResult::InvalidCount;
        if ( bag.hasRoomFor( itemID, count ) == false )
            return InventoryCommandResult::NoRoom;
        InventorySlot item;
        item._itemID = itemID;
        item._count  = count;
        return bag.addStack( item ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
    }
} // namespace sw
