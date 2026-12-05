// InventoryEquipSlotWidgetTest — 장비 칸 단추는 들고 있는 칸 값으로 끼기 · 벗기 명령을 만들고 칸을 찾는다. 위젯 이름 · 패널 순서는 칸을 바꾸지 않는다(nogpu).
#include "pch.h"

#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Game/Framework/Client/Inventory/InventorySlotWidget.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Foundation/Reflection/HasStaticType.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [InventoryEquipSlotWidgetTest] 패널에 다른 자식이 끼고 단추 순서가 칸 순서와 달라도, 화면 `refresh` 처럼 단추만 골라 찾은 칸은 단추의 칸이다 */
SW_TEST_CASE( InventoryEquipSlotWidgetTest, PanelOrderDoesNotPickSlot )
{
    vector<EquipmentSlot> listSlot( 2 );
    listSlot[0]._name          = hashed_string( "Head" );
    listSlot[0]._item._itemID  = hashed_string( "Helmet" );
    listSlot[0]._item._count   = 1;
    listSlot[1]._name          = hashed_string( "Ring1" );
    listSlot[1]._item._itemID  = hashed_string( "Ring" );
    listSlot[1]._item._count   = 1;
    ButtonWidget panel;
    (void)panel.addChild( make_unique<TextWidget>() ); // 문서가 둔 머리글
    (void)panel.addChild( make_unique<InventoryEquipSlotWidget>( hashed_string( "Ring1" ) ) );
    (void)panel.addChild( make_unique<InventoryEquipSlotWidget>( hashed_string( "Head" ) ) );
    (void)panel.addChild( make_unique<InventoryEquipSlotWidget>( hashed_string( "Feet" ) ) ); // 장비에 없는 칸
    vector<hashed_string> listShown;
    for ( uint32 index = 0; index < panel.getChildCount(); ++index )
    {
        const InventoryEquipSlotWidget* const pButton = castTo<InventoryEquipSlotWidget>( panel.getChild( index ) );
        const EquipmentSlot* const            pSlot   = pButton != nullptr ? pButton->findSlot( listSlot ) : nullptr;
        if ( pSlot == nullptr )
            continue;
        SW_EXPECT_TRUE( pSlot->_name == pButton->getEquipSlot() );
        listShown.push_back( pSlot->_item._itemID );
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, listShown.size() );
    SW_EXPECT_TRUE( listShown[0] == hashed_string( "Ring" ) );
    SW_EXPECT_TRUE( listShown[1] == hashed_string( "Helmet" ) );
}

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
