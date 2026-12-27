// HandCraftFragmentTest — 겹 갑옷의 부위 방어, 못 읽는 글, 손 제작(연금 · 단조 · 숫돌)의 품질, 아이템을 쓰는 저장, 내구도 되채우기(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ArmorLayerFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/HandCraftFragment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ReadableFragment.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHandCraftFragment )

using namespace sw;

namespace
{
    constexpr const utf8* kCatalogXML = R"(<ItemCatalog>
  <Item id="padding" slot="Padding"><ArmorLayer parts="torso,arm" blunt="0.5" slash="0.2"/></Item>
  <Item id="mail" slot="Mail"><ArmorLayer parts="torso" slash="0.5" pierce="0.25"/></Item>
  <Item id="tome"><Readable level="2" text="ab cd" recipe="brew"/></Item>
  <Item id="bench"><HandCraft actions="Grind,Boil" times="1,2" perfectWindow="0.125" goodWindow="0.5" goodRecipe="brew" perfectRecipe="brew_fine"/></Item>
  <Item id="token" maxStack="5"/>
  <Item id="sword" durability="40"/>
</ItemCatalog>)";

    void registerCatalog( ItemCatalog& outCatalog )
    {
        SW_REQUIRE_TRUE( outCatalog.loadFromDetachedText( kCatalogXML, "HandCraftFragmentTest" ) );
    }

    optional<HandCraftQuality> craftAtBench( const HandCraftFragment& bench, float32 firstWait, const utf8* pSecondAction )
    {
        HandCraft craft;
        SW_EXPECT_TRUE( craft.start( hashed_string( "bench" ), bench ) );
        craft.update( GameSeconds{ firstWait } );
        SW_EXPECT_FALSE( craft.act( bench, hashed_string( "Grind" ) ).has_value() );
        craft.update( GameSeconds{ 2.0f } );
        return craft.act( bench, hashed_string( pSecondAction ) );
    }
} // namespace

/** @brief [HandCraftFragmentTest] 같은 부위를 덮는 겹은 곱해지고, 덮지 않는 부위는 그대로 맞는다 */
SW_TEST_CASE( HandCraftFragmentTest, ArmorLayersMultiplyPerPart )
{
    ItemCatalog catalog;
    registerCatalog( catalog );
    Equipment equipment{ catalog, "Padding,Mail", nullptr, nullptr };
    const hashed_string torso( "torso" );
    SW_EXPECT_NEAR( 1.0f, ArmorLayerFragment::computeDamageScale( equipment, torso, StrikeType::Slash ), 0.0001f );

    Inventory inventory{ catalog, 4 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( hashed_string( "padding" ), 1 ) );
    SW_REQUIRE_EQUAL( 1, inventory.addItem( hashed_string( "mail" ), 1 ) );
    SW_REQUIRE_TRUE( equipment.equipFromInventory( inventory, 0 ) == EquipResult::Ok );
    SW_REQUIRE_TRUE( equipment.equipFromInventory( inventory, 1 ) == EquipResult::Ok );

    SW_EXPECT_NEAR( 0.4f, ArmorLayerFragment::computeDamageScale( equipment, torso, StrikeType::Slash ), 0.0001f ); // 0.8 x 0.5
    SW_EXPECT_NEAR( 0.8f, ArmorLayerFragment::computeDamageScale( equipment, hashed_string( "arm" ), StrikeType::Slash ), 0.0001f );
    SW_EXPECT_NEAR( 1.0f, ArmorLayerFragment::computeDamageScale( equipment, hashed_string( "head" ), StrikeType::Slash ), 0.0001f );
}

/** @brief [HandCraftFragmentTest] 배움이 모자라면 낱말마다 뒤집혀 보이고, 다 배우면 원문이다 */
SW_TEST_CASE( HandCraftFragmentTest, UnreadTextIsReversedUntilLearned )
{
    ItemCatalog catalog;
    registerCatalog( catalog );
    const ReadableFragment* pBook = catalog.findFragment<ReadableFragment>( hashed_string( "tome" ) );
    SW_REQUIRE_NOT_NULL( pBook );
    SW_EXPECT_EQUAL( string( "ba dc" ), pBook->makeVisibleText( 1 ) );
    SW_EXPECT_EQUAL( string( "ab cd" ), pBook->makeVisibleText( 2 ) );
}

/** @brief [HandCraftFragmentTest] 때까지 맞으면 최상, 때만 어긋나면 보통, 손놀림이 틀리면 망친다 */
SW_TEST_CASE( HandCraftFragmentTest, QualityFollowsOrderAndTiming )
{
    ItemCatalog catalog;
    registerCatalog( catalog );
    const HandCraftFragment* pBench = catalog.findFragment<HandCraftFragment>( hashed_string( "bench" ) );
    SW_REQUIRE_NOT_NULL( pBench );

    SW_EXPECT_TRUE( craftAtBench( *pBench, 1.0f, "Boil" ) == HandCraftQuality::Perfect );
    SW_EXPECT_TRUE( craftAtBench( *pBench, 1.25f, "Boil" ) == HandCraftQuality::Good );
    SW_EXPECT_TRUE( craftAtBench( *pBench, 1.0f, "Grind" ) == HandCraftQuality::Failed );
    SW_EXPECT_TRUE( craftAtBench( *pBench, 3.0f, "Boil" ) == HandCraftQuality::Failed );
    SW_EXPECT_EQUAL( hashed_string( "brew_fine" ), pBench->findRecipe( HandCraftQuality::Perfect ) );
    SW_EXPECT_TRUE( pBench->findRecipe( HandCraftQuality::Failed ).empty() );
}

/** @brief [HandCraftFragmentTest] 저장에 쓰는 아이템은 저장 앞에 빠지고, 저장이 실패하면 돌아온다. 없으면 저장하지 않는다 */
SW_TEST_CASE( HandCraftFragmentTest, SaveTokenIsSpentOnlyWhenTheSaveWorks )
{
    ItemCatalog catalog;
    registerCatalog( catalog );
    Inventory           inventory{ catalog, 2 };
    const hashed_string token( "token" );

    int32                  callCount = 0;
    int32                  countSeen = -1;
    bool                   bWrite    = false;
    const Delegate<bool()> write     = SW_DELEGATE_LAMBDA( Delegate<bool()>, [&]()
    {
        ++callCount;
        countSeen = inventory.getItemCount( token );
        return bWrite;
    } );

    SW_EXPECT_FALSE( inventory.consumeForAction( token, write ) );
    SW_EXPECT_EQUAL( 0, callCount );

    SW_REQUIRE_EQUAL( 2, inventory.addItem( token, 2 ) );
    SW_EXPECT_FALSE( inventory.consumeForAction( token, write ) );
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( token ) );

    bWrite = true;
    SW_EXPECT_TRUE( inventory.consumeForAction( token, write ) );
    SW_EXPECT_EQUAL( 1, countSeen );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( token ) );
}

/** @brief [HandCraftFragmentTest] 숫돌은 닳은 만큼만, 최대 내구도까지 채운다 */
SW_TEST_CASE( HandCraftFragmentTest, RestoreStopsAtMaxDurability )
{
    ItemCatalog catalog;
    registerCatalog( catalog );
    Inventory inventory{ catalog, 1 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( hashed_string( "sword" ), 1 ) );
    SW_EXPECT_FALSE( inventory.restoreSlotDurability( 0, 10.0f ) );
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 0, 15.0f ) );
    SW_EXPECT_TRUE( inventory.restoreSlotDurability( 0, 100.0f ) );
    SW_EXPECT_NEAR( 40.0f, inventory.getSlot( 0 )._durability, 0.0001f );
}

SW_TEST_FILE_END()
