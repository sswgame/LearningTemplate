// InventoryEquipSlotWidgetTest — 장비 칸 단추는 들고 있는 칸 값으로 끼기 · 벗기 명령을 만들고, 위젯 이름은 칸을 바꾸지 않는다(nogpu).
#include "pch.h"

#include "Game/Framework/Client/Inventory/InventorySlotWidget.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [InventoryEquipSlotWidgetTest] 집은 칸이 있으면 단추의 칸에 끼는 명령, 없으면 그 칸을 벗기는 명령이다 */
SW_TEST_CASE( InventoryEquipSlotWidgetTest, CommandUsesEquipSlotValue )
{
    const InventoryEquipSlotWidget widget( hashed_string( "Ring1" ) );
    const InventoryCommand         equip = widget.makeCommand( 3 );
    SW_EXPECT_TRUE( equip._kind == InventoryCommandKind::Equip );
    SW_EXPECT_EQUAL( 3, equip._fromSlot );
    SW_EXPECT_TRUE( equip._equipSlot == hashed_string( "Ring1" ) );
    const InventoryCommand unequip = widget.makeCommand( InventoryCommand::kNoSlot );
    SW_EXPECT_TRUE( unequip._kind == InventoryCommandKind::Unequip );
    SW_EXPECT_TRUE( unequip._equipSlot == hashed_string( "Ring1" ) );
}

/** @brief [InventoryEquipSlotWidgetTest] 위젯 이름을 바꿔도(접두가 없거나 다른 칸 이름이어도) 명령의 칸은 그대로다 */
SW_TEST_CASE( InventoryEquipSlotWidgetTest, RenameKeepsEquipSlot )
{
    InventoryEquipSlotWidget widget( hashed_string( "Head" ) );
    widget.setName( hashed_string( "Body" ) );
    SW_EXPECT_TRUE( widget.getEquipSlot() == hashed_string( "Head" ) );
    SW_EXPECT_TRUE( widget.makeCommand( 0 )._equipSlot == hashed_string( "Head" ) );
    widget.setName( hashed_string{} );
    SW_EXPECT_TRUE( widget.makeCommand( InventoryCommand::kNoSlot )._equipSlot == hashed_string( "Head" ) );
}
