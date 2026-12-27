#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryRules.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotBar.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInventoryRules )

// InventoryRulesTest — 게임이 켜고 끄는 가방 규칙(칸 수 바꿈 · 칸 제한 없음 · 과적 허용 · 내구도 끔)과 퀵슬롯 칸.

namespace
{
    constexpr const utf8* kCatalogXML = R"(<ItemCatalog>
  <Item id="sword" category="Weapon" slot="MainHand" maxStack="1" weight="3" durability="100"/>
  <Item id="stone" category="Material" maxStack="10" weight="2"/>
</ItemCatalog>)";

    void registerCatalog( sw::ItemCatalog& outCatalog )
    {
        SW_REQUIRE_TRUE( outCatalog.loadFromDetachedText( kCatalogXML, "InventoryRulesTest" ) );
    }

    const sw::hashed_string kSword{ "sword" };
    const sw::hashed_string kStone{ "stone" };
} // namespace

/**
 * @brief [InventoryRulesTest] 칸이 줄면 밖의 것은 빈 칸 · 넘침 목록으로 가고, 다시 늘면 넘침에서 돌아온다
 */
SW_TEST_CASE( InventoryRulesTest, ResizeKeepsEveryItem )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 3 };
    SW_EXPECT_EQUAL( 3, inventory.addItem( kSword, 3 ) );

    SW_EXPECT_TRUE( inventory.resize( 1 ) );
    SW_EXPECT_EQUAL( 1, inventory.getSlotCount() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), inventory.getOverflow().size() );

    SW_EXPECT_TRUE( inventory.resize( 4 ) );
    SW_EXPECT_EQUAL( 3, inventory.getItemCount( kSword ) );
    SW_EXPECT_TRUE( inventory.getOverflow().empty() );
    SW_EXPECT_FALSE( inventory.resize( -1 ) );
}

/**
 * @brief [InventoryRulesTest] 칸 제한을 끄면 칸이 내용만큼 늘고 무게만 막는다
 */
SW_TEST_CASE( InventoryRulesTest, UnlimitedSlotsAreBoundByWeightOnly )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory      inventory{ catalog, 1, 9.0f };
    sw::InventoryRules rules;
    rules._bSlotLimit = false;
    inventory.applyRules( rules );

    SW_EXPECT_EQUAL( 3, inventory.addItem( kSword, 5 ) ); // 3 × 3 = 9
    SW_EXPECT_EQUAL( 3, inventory.getSlotCount() );
    SW_EXPECT_FALSE( inventory.hasRoomFor( kStone, 1 ) );
}

/**
 * @brief [InventoryRulesTest] 과적 허용 배수만큼 한도를 넘겨 담고, 내구도를 끄면 닳지 않는다
 */
SW_TEST_CASE( InventoryRulesTest, OverloadAndDurabilityFollowRules )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory      inventory{ catalog, 10, 4.0f };
    sw::InventoryRules rules;
    rules._overloadRatio = 1.5f;
    rules._bDurability   = false;
    inventory.applyRules( rules );

    SW_EXPECT_EQUAL( 3, inventory.addItem( kStone, 5 ) ); // 4 × 1.5 = 6
    SW_EXPECT_TRUE( inventory.resize( 11 ) );
    inventory.clear();
    SW_EXPECT_EQUAL( 1, inventory.addItem( kSword, 1 ) );
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 0, 1000.0f ) );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kSword ) );

    rules._bWeightLimit = false;
    inventory.applyRules( rules );
    SW_EXPECT_EQUAL( 8, inventory.addItem( kStone, 8 ) );
}

/**
 * @brief [InventoryRulesTest] 과적 단계는 넘은 문턱 중 가장 높은 것이다
 */
SW_TEST_CASE( InventoryRulesTest, EncumbranceTierIsTheHighestPassed )
{
    sw::InventoryRules rules;
    rules._listTier.push_back( sw::EncumbranceTier{ 0.5f, sw::hashed_string( "Slow" ) } );
    rules._listTier.push_back( sw::EncumbranceTier{ 1.0f, sw::hashed_string( "Stop" ) } );

    SW_EXPECT_EQUAL( 0, rules.findTier( 0.5f ) );
    SW_EXPECT_EQUAL( 1, rules.findTier( 0.6f ) );
    SW_EXPECT_EQUAL( 2, rules.findTier( 1.1f ) );
}

/**
 * @brief [InventoryRulesTest] 퀵슬롯은 쪽 번호를 거쳐 칸을 찾고, 쪽은 돌며, 맞바꾸면 내용이 옮겨 간다
 */
SW_TEST_CASE( InventoryRulesTest, QuickSlotBarPagesAndSwaps )
{
    sw::QuickSlotBar bar;
    SW_EXPECT_TRUE( bar.isEmpty() );
    SW_EXPECT_TRUE( bar.assign( 0, sw::QuickSlotEntry{ sw::QuickSlotKind::Item, kStone } ) );
    SW_EXPECT_FALSE( bar.assign( sw::QuickSlotBar::kSlotCount, sw::QuickSlotEntry{ sw::QuickSlotKind::Item, kStone } ) );
    SW_EXPECT_TRUE( bar.swapSlots( 0, 9 ) );
    SW_EXPECT_TRUE( bar.getEntry( 0 ).isEmpty() );

    bar.cyclePage( 1 );
    SW_EXPECT_TRUE( bar.getEntry( bar.toSlotIndex( 1 ) )._entryID == kStone );
    bar.cyclePage( -2 );
    SW_EXPECT_EQUAL( sw::QuickSlotBar::kPageCount - 1, bar._activePage );
}

SW_TEST_FILE_END()
