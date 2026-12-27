// InventoryEquipSlotWidgetTest — 장비 칸 단추는 들고 있는 칸 값으로 칸을 찾고, 화면이 그 값으로 끼기 · 벗기 명령을 낸다. 위젯 이름 · 패널 순서는 칸을 바꾸지 않는다(nogpu).
#include "pch.h"

#include "Engine/UI/Widget/ButtonWidget.h"
#include "Engine/UI/Widget/TextWidget.h"

#include "Game/Framework/Client/Inventory/InventorySlotWidget.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInventoryEquipSlotWidget )

using namespace sw;

/** @brief [InventoryEquipSlotWidgetTest] 패널에 다른 자식이 끼고 단추 순서가 칸 순서와 달라도, 화면 `refresh` 가 쓰는 짝짓기는 단추마다 제 칸을 준다 */
SW_TEST_CASE( InventoryEquipSlotWidgetTest, PanelOrderDoesNotPickSlot )
{
    vector<EquipmentSlot> slots( 2 );
    slots[0]._name          = hashed_string( "Head" );
    slots[0]._item._itemID  = hashed_string( "Helmet" );
    slots[0]._item._count   = 1;
    slots[1]._name          = hashed_string( "Ring1" );
    slots[1]._item._itemID  = hashed_string( "Ring" );
    slots[1]._item._count   = 1;
    ButtonWidget panel;
    (void)panel.addChild( make_unique<TextWidget>() ); // 문서가 둔 머리글
    (void)panel.addChild( make_unique<InventoryEquipSlotWidget>( hashed_string( "Ring1" ) ) );
    (void)panel.addChild( make_unique<InventoryEquipSlotWidget>( hashed_string( "Head" ) ) );
    (void)panel.addChild( make_unique<InventoryEquipSlotWidget>( hashed_string( "Feet" ) ) ); // 장비에 없는 칸
    const vector<InventoryEquipSlotWidget::SlotMatch> matches = InventoryEquipSlotWidget::matchPanelChildren( panel, slots );
    SW_REQUIRE_EQUAL( size_t{ 2 }, matches.size() );
    SW_EXPECT_TRUE( matches[0]._pButton == panel.getChild( 1 ) );
    SW_EXPECT_TRUE( matches[0]._pSlot == &slots[1] );
    SW_EXPECT_TRUE( matches[1]._pButton == panel.getChild( 2 ) );
    SW_EXPECT_TRUE( matches[1]._pSlot == &slots[0] );
}

/** @brief [InventoryEquipSlotWidgetTest] 위젯 이름을 바꿔도(접두가 없거나 다른 칸 이름이어도) 화면이 끼고 벗는 명령에 넘기는 칸은 그대로다 */
SW_TEST_CASE( InventoryEquipSlotWidgetTest, RenameKeepsEquipSlot )
{
    InventoryEquipSlotWidget widget( hashed_string( "Head" ) );
    widget.setName( hashed_string( "Body" ) );
    SW_EXPECT_TRUE( widget.getEquipSlot() == hashed_string( "Head" ) );
    widget.setName( hashed_string{} );
    SW_EXPECT_TRUE( widget.getEquipSlot() == hashed_string( "Head" ) );
}

SW_TEST_FILE_END()
