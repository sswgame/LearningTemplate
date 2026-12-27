#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <initializer_list>

namespace sw
{
    namespace
    {
        struct InventoryCommandInternal
        {
            /** 범위만 본다 — 빈 칸은 `EmptySlot` 으로 따로 알린다(`Inventory::findFilledSlot` 은 둘을 가르지 않는다). */
            static bool isBagSlot( const Inventory& bag, int32 slot ) { return 0 <= slot && slot < bag.getSlotCount(); }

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

    InventoryCommandResult InventoryCommand::validate( const Inventory& bag, const Equipment& equipment ) const
    {
        using Internal = InventoryCommandInternal;
        // 제작 횟수는 명령 바이트 값이다 — 대기열이 횟수만큼 재료를 꺼내므로 입구에서 묶는다.
        const bool bCountInRange = 1 <= _count && _count <= Crafter::kMaxBatch;
        if ( _kind == InventoryCommandKind::Craft && bCountInRange == false )
            return InventoryCommandResult::InvalidCount;
        const bool bOwnerChecks = _kind == InventoryCommandKind::PickUp || _kind == InventoryCommandKind::Craft || _kind == InventoryCommandKind::CancelCraft || _kind == InventoryCommandKind::Buy;
        if ( _kind == InventoryCommandKind::Sort || bOwnerChecks )
            return InventoryCommandResult::Ok; // 월드 · 대기열 · 가게 검사는 적용하는 쪽이 한다
        if ( _kind == InventoryCommandKind::Give )
        {
            if ( bag.getCatalog().find( _itemID ) == nullptr )
                return InventoryCommandResult::Refused;
            if ( _count < 1 )
                return InventoryCommandResult::InvalidCount;
            return bag.hasRoomFor( _itemID, _count ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
        }
        if ( _kind == InventoryCommandKind::SetCustomization )
        {
            const InventorySlot* pWorn = equipment.findEquipped( _equipSlot );
            return pWorn != nullptr && pWorn->isEmpty() == false ? InventoryCommandResult::Ok : InventoryCommandResult::EmptySlot;
        }
        if ( _kind == InventoryCommandKind::Unequip )
        {
            if ( equipment.hasSlot( _equipSlot ) == false )
                return InventoryCommandResult::InvalidSlot;
            const InventorySlot* pWorn = equipment.findEquipped( _equipSlot );
            if ( pWorn == nullptr || pWorn->isEmpty() )
                return InventoryCommandResult::EmptySlot;
            return bag.countEmptySlots() > 0 ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
        }
        if ( _kind == InventoryCommandKind::Unsocket )
            return ItemWorkshop::evaluateUnsocket( bag, equipment, _equipSlot, _toSlot, _count );
        if ( _kind == InventoryCommandKind::Enhance )
            return ItemWorkshop::evaluateEnhance( bag, equipment, _equipSlot, _toSlot );
        if ( _kind == InventoryCommandKind::Reroll )
            return ItemWorkshop::evaluateReroll( bag, equipment, _equipSlot, _toSlot, _count );
        if ( _kind == InventoryCommandKind::Socket )
            return ItemWorkshop::evaluateSocket( bag, equipment, _equipSlot, _toSlot, _fromSlot, _count );
        if ( _kind == InventoryCommandKind::Disassemble )
            return ItemWorkshop::evaluateDisassemble( bag, _fromSlot );
        if ( _kind == InventoryCommandKind::Evolve )
            return ItemWorkshop::evaluateEvolve( bag, equipment, _equipSlot, _toSlot, _itemID );
        if ( _kind == InventoryCommandKind::Devolve )
            return ItemWorkshop::evaluateDevolve( bag, equipment, _equipSlot, _toSlot );
        if ( Internal::isBagSlot( bag, _fromSlot ) == false )
            return InventoryCommandResult::InvalidSlot;
        const InventorySlot& from = bag.getSlot( _fromSlot );
        if ( from.isEmpty() )
            return InventoryCommandResult::EmptySlot;
        switch ( _kind )
        {
            case InventoryCommandKind::Move:
            {
                return Internal::isBagSlot( bag, _toSlot ) && _toSlot != _fromSlot ? InventoryCommandResult::Ok : InventoryCommandResult::InvalidSlot;
            }
            case InventoryCommandKind::Split:
            {
                // 나누기는 일부만이다 — 전부를 떼면 옮기기이고, 가진 것보다 많으면 복제 요청이다.
                if ( _count < 1 || _count >= from._count )
                    return InventoryCommandResult::InvalidCount;
                return bag.countEmptySlots() > 0 ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
            }
            case InventoryCommandKind::Drop:
            {
                if ( bag.getCatalog().isBound( from._itemID ) || from.isServerItem() )
                    return InventoryCommandResult::Refused; // 귀속 · 서버 개체는 가방을 떠나지 못한다
                return 1 <= _count && _count <= from._count ? InventoryCommandResult::Ok : InventoryCommandResult::InvalidCount;
            }
            case InventoryCommandKind::Equip:
            {
                const hashed_string slot = _equipSlot.empty() ? equipment.findSlotFor( from._itemID ) : _equipSlot;
                if ( slot.empty() || equipment.hasSlot( slot ) == false )
                    return InventoryCommandResult::InvalidSlot;
                return Internal::toResult( equipment.evaluateEquip( slot, from._itemID ) );
            }
            case InventoryCommandKind::Use:
            {
                if ( from.isServerItem() )
                    return InventoryCommandResult::Refused; // 쓰면 사라지는 일은 서버만 한다
                const ItemDef* pItem = bag.getCatalog().find( from._itemID );
                return pItem != nullptr && pItem->_useEffect.empty() == false ? InventoryCommandResult::Ok : InventoryCommandResult::NotUsable;
            }
            case InventoryCommandKind::Unequip:
            case InventoryCommandKind::Sort:
            case InventoryCommandKind::Give:
            case InventoryCommandKind::SetCustomization:
            case InventoryCommandKind::PickUp:
            case InventoryCommandKind::Craft:
            case InventoryCommandKind::CancelCraft:
            case InventoryCommandKind::Buy:
            case InventoryCommandKind::Socket:
            case InventoryCommandKind::Unsocket:
            case InventoryCommandKind::Enhance:
            case InventoryCommandKind::Disassemble:
            case InventoryCommandKind::Evolve:
            case InventoryCommandKind::Devolve:
            case InventoryCommandKind::Reroll:
            {
                break; // 위에서 끝났다
            }
        }
        return InventoryCommandResult::InvalidSlot;
    }

    InventoryCommandResult InventoryCommand::apply( Inventory& bag, Equipment& equipment, vector<InventorySlot>& outListDropped ) const
    {
        using Internal                       = InventoryCommandInternal;
        const InventoryCommandResult checked = validate( bag, equipment );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        switch ( _kind )
        {
            case InventoryCommandKind::Move:
            {
                return bag.moveSlot( _fromSlot, _toSlot ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
            }
            case InventoryCommandKind::Split:
            {
                return bag.splitSlot( _fromSlot, _count ).has_value() ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
            }
            case InventoryCommandKind::Drop:
            {
                outListDropped.push_back( bag.takeFromSlot( _fromSlot, _count ) );
                return InventoryCommandResult::Ok;
            }
            case InventoryCommandKind::Equip:
            {
                return Internal::toResult( equipment.equipFromInventory( bag, _fromSlot, _equipSlot ) );
            }
            case InventoryCommandKind::Unequip:
            {
                return equipment.unequipToInventory( _equipSlot, bag ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
            }
            case InventoryCommandKind::Use:
            {
                (void)bag.takeFromSlot( _fromSlot, 1 ); // 쓴 하나는 사라진다 — 효과는 게임이 결과를 보고 건다
                return InventoryCommandResult::Ok;
            }
            case InventoryCommandKind::Sort:
            {
                bag.sortSlots();
                return InventoryCommandResult::Ok;
            }
            case InventoryCommandKind::Give:
            {
                InventorySlot item;
                item._itemID = _itemID;
                item._count  = _count;
                return bag.addStack( item ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
            }
            case InventoryCommandKind::Socket:
            {
                return ItemWorkshop::socket( bag, equipment, _equipSlot, _toSlot, _fromSlot, _count );
            }
            case InventoryCommandKind::Unsocket:
            {
                return ItemWorkshop::unsocket( bag, equipment, _equipSlot, _toSlot, _count );
            }
            case InventoryCommandKind::Disassemble:
            {
                return ItemWorkshop::disassemble( bag, _fromSlot );
            }
            case InventoryCommandKind::Evolve:
            {
                return ItemWorkshop::evolve( bag, equipment, _equipSlot, _toSlot, _itemID );
            }
            case InventoryCommandKind::Devolve:
            {
                return ItemWorkshop::devolve( bag, equipment, _equipSlot, _toSlot );
            }
            case InventoryCommandKind::SetCustomization:
            case InventoryCommandKind::PickUp:
            case InventoryCommandKind::Craft:
            case InventoryCommandKind::CancelCraft:
            case InventoryCommandKind::Buy:
            case InventoryCommandKind::Enhance:
            case InventoryCommandKind::Reroll:
            {
                break; // 스키마 · 월드 · 대기열 · 가게 · 난수가 필요하다(그것을 든 쪽이 적용한다)
            }
        }
        return InventoryCommandResult::InvalidSlot;
    }

    bool InventoryCommand::write( BitWriter& writer ) const
    {
        const std::initializer_list<const hashed_string*> listName = { &_equipSlot, &_itemID, &_pickupName, &_value._parameter, &_value._option };
        for ( const hashed_string* pName : listName )
        {
            // 월드 오브젝트 이름(`_pickupName`)은 길이 상한이 없다. 읽기가 거절할 바이트를 남기면 재생 · 서버가 그 명령을 못 읽는다.
            if ( pName->view().size() > static_cast<size_t>( kMaxNameBytes ) )
            {
                SW_LOG_ERROR_ID( "InventoryCommand.NameTooLong", "Inventory command refused: name '%#' is longer than %# bytes", pName->c_str(), kMaxNameBytes );
                return false;
            }
        }
        writer.writeVarUint( static_cast<uint64>( _kind ) );
        writer.writeVarInt( _fromSlot );
        writer.writeVarInt( _toSlot );
        writer.writeVarInt( _count );
        for ( const hashed_string* pName : listName )
        {
            const string_view name = pName->view();
            writer.writeBlob( reinterpret_cast<const uint8*>( name.data() ), static_cast<int32>( name.size() ) );
        }
        writer.writeFloat4( _value._number );
        return true;
    }

    bool InventoryCommand::read( BitReader& reader )
    {
        InventoryCommand loaded{};
        const uint32     kind = reader.readVarUint<uint32>();
        loaded._fromSlot      = reader.readVarInt<int32>();
        loaded._toSlot        = reader.readVarInt<int32>();
        loaded._count         = reader.readVarInt<int32>();
        vector<uint8> nameBytes;
        for ( hashed_string* pName : { &loaded._equipSlot, &loaded._itemID, &loaded._pickupName, &loaded._value._parameter, &loaded._value._option } )
        {
            if ( reader.readBlob( nameBytes, kMaxNameBytes ) == false )
                return false;
            *pName = hashed_string( string_view( reinterpret_cast<const utf8*>( nameBytes.data() ), nameBytes.size() ) );
        }
        loaded._value._number = reader.readFiniteFloat4();
        // 종류의 범위는 열거 정보에서 읽는다 — 마지막 열거자 이름을 여기 적으면 종류를 더할 때마다 이 줄도 고쳐야 하고, 빠뜨리면 새 종류를 조용히 거절한다.
        const EnumInfo* const pKinds     = EnumNameCache::findEnumInfo<InventoryCommandKind>();
        const bool            bKnownKind = pKinds != nullptr && pKinds->isDeclaredValue( kind );
        if ( reader.hasFailed() || bKnownKind == false )
            return false;
        loaded._kind = static_cast<InventoryCommandKind>( kind );
        *this        = loaded;
        return true;
    }
} // namespace sw
