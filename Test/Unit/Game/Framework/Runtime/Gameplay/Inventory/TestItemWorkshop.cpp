// ItemWorkshopTest — 장비 개체 상태: 강화 단계 · 어빌리티 칸의 왕복, 끼우기 · 강화 · 분해 · 조합의 승계, 세트 효과 · 함께 못 끼는 조합(nogpu).
#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/EquipmentSetCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemWorkshop.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestItemWorkshop )

using namespace sw;

namespace
{
    constexpr const utf8* kItemXML = R"(<ItemCatalog>
  <Item id="blade" slot="MainHand" sockets="Gem,Gem" enhance="Sure"><Stats attack="6"/><Salvage item="shard" count="2"/></Item>
  <Item id="plain_blade" slot="MainHand" sockets="Gem" enhance="Sure"/>
  <Item id="glass_blade" slot="MainHand" sockets="Gem" enhance="Glass"/>
  <Item id="sliding" slot="MainHand" enhance="Sliding"/>
  <Item id="coin" slot="MainHand" enhance="Half"/>
  <Item id="helm" slot="Head"/>
  <Item id="boots" slot="Feet"/>
  <Item id="bow" slot="MainHand"/>
  <Item id="shield" slot="OffHand"/>
  <Item id="sigil" bound="true"/>
  <Item id="gem" socketKind="Gem"/>
  <Item id="ward" socketKind="Gem"/>
  <Item id="rune" socketKind="Rune"/>
  <Item id="stacking" slot="MainHand" enhance="Stack"/>
  <Item id="shard" maxStack="20"/>
  <Item id="relic" slot="MainHand" options="2" rerollGold="5"><Option id="attack" min="1" max="9"/><Option id="speed" min="1" max="9"/><Option id="luck" min="1" max="9"/></Item>
  <EnhanceTable id="Sure"><Level success="1"><Stats attack="3"/><Material item="shard" count="1"/><Salvage item="shard" count="1"/></Level></EnhanceTable>
  <EnhanceTable id="Glass"><Level success="0" fail="Destroy"/></EnhanceTable>
  <EnhanceTable id="Sliding"><Level success="1"/><Level success="0" fail="Downgrade"/></EnhanceTable>
  <EnhanceTable id="Stack"><Level success="0" pity="0.5"/><Level success="0" pity="1"/></EnhanceTable>
  <EnhanceTable id="Half"><Level success="0.5"/><Level success="0.5"/><Level success="0.5"/><Level success="0.5"/></EnhanceTable>
</ItemCatalog>)";

    struct ItemWorkshopTestUtil
    {
        static InventorySlot makePiece( const utf8* pItem )
        {
            InventorySlot piece;
            piece._itemID = hashed_string( pItem );
            piece._count  = 1;
            return piece;
        }

        /** @brief 가방에서 @p pItem 이 든 첫 칸입니다. 없으면 `InventoryCommand::kNoSlot` 입니다. */
        static int32 findSlot( const Inventory& bag, const utf8* pItem ) { return bag.findFirstSlot( hashed_string( pItem ) ).value_or( InventoryCommand::kNoSlot ); }

        /** @brief 씨앗 @p seed 로 반반 강화를 네 번 굴린 결과입니다. */
        static vector<EnhanceResult> rollHalfChances( const ItemCatalog& items, uint32 seed )
        {
            Inventory bag{ items, 1 };
            Equipment equipment{ items, "MainHand", nullptr, nullptr };
            SW_EXPECT_TRUE( bag.addStack( makePiece( "coin" ) ) );
            DeterministicRandom32 random{ seed };
            vector<EnhanceResult> listResult;
            for ( int32 attempt = 0; attempt < 4; ++attempt )
            {
                EnhanceResult result = EnhanceResult::None;
                SW_EXPECT_TRUE( ItemWorkshop::enhance( bag, equipment, hashed_string{}, 0, random, result ) == InventoryCommandResult::Ok );
                listResult.push_back( result );
            }
            return listResult;
        }
    };
} // namespace

/** @brief [ItemWorkshopTest] 강화 단계 · 끼운 것은 개체 상태다 — 상태 바이트를 왕복하고, 비교와 옮기기에 든다 */
SW_TEST_CASE( ItemWorkshopTest, EnhanceLevelAndSocketsAreInstanceState )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    InventorySlot piece = ItemWorkshopTestUtil::makePiece( "blade" );
    piece._enhanceLevel = 1;
    piece.setSocketed( 1, hashed_string( "gem" ) );
    SW_EXPECT_TRUE( piece.hasInstanceState() );

    Inventory original{ items, 2 };
    SW_REQUIRE_TRUE( original.addStack( piece ) );
    Archive written;
    original.writeState( written );
    Inventory restored{ items, 2 };
    Archive   reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getSlot( 0 ).isSameContent( piece ) );

    InventorySlot plain = piece;
    plain._enhanceLevel = 0;
    SW_EXPECT_FALSE( plain.isSameContent( piece ) );
    InventorySlot emptied = piece;
    emptied.setSocketed( 1, hashed_string{} );
    SW_EXPECT_FALSE( emptied.isSameContent( piece ) );
    InventorySlot copied = ItemWorkshopTestUtil::makePiece( "blade" );
    copied.copyInstanceState( piece );
    SW_EXPECT_TRUE( copied.isSameContent( piece ) );
}

/** @brief [ItemWorkshopTest] 부옵션은 개체 상태다 — 잠근 줄은 남고 능력치에 얹히며 상태 · 명령 바이트를 왕복한다 */
SW_TEST_CASE( ItemWorkshopTest, RerolledOptionLinesStayOnThePiece )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    Inventory bag{ items, 2 };
    Equipment equipment{ items, "MainHand", nullptr, nullptr };
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "relic" ) ) );
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "blade" ) ) );
    const int32 relic = ItemWorkshopTestUtil::findSlot( bag, "relic" );
    const int32 blade = ItemWorkshopTestUtil::findSlot( bag, "blade" );

    SW_EXPECT_TRUE( ItemWorkshop::evaluateReroll( bag, equipment, hashed_string{}, blade, 0 ) == InventoryCommandResult::NotUsable );
    SW_EXPECT_TRUE( ItemWorkshop::evaluateReroll( bag, equipment, hashed_string{}, relic, 1 ) == InventoryCommandResult::InvalidCount ); // 붙은 줄이 없다
    DeterministicRandom32 random{ 7u };
    SW_REQUIRE_TRUE( ItemWorkshop::reroll( bag, equipment, hashed_string{}, relic, 0, random ) == InventoryCommandResult::Ok );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( bag.getSlot( relic )._listOption.size() ) );
    const RolledOption first = bag.getSlot( relic )._listOption[0];
    SW_EXPECT_FALSE( first._id == bag.getSlot( relic )._listOption[1]._id );
    SW_REQUIRE_TRUE( ItemWorkshop::reroll( bag, equipment, hashed_string{}, relic, 1, random ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( bag.getSlot( relic )._listOption[0] == first );
    SW_EXPECT_TRUE( ItemWorkshop::evaluateReroll( bag, equipment, hashed_string{}, relic, 2 ) == InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( ItemWorkshop::evaluateReroll( bag, equipment, hashed_string{}, relic, -1 ) == InventoryCommandResult::InvalidCount );

    const InventorySlot piece = bag.getSlot( relic );
    SW_EXPECT_TRUE( piece.hasInstanceState() );
    Archive written;
    bag.writeState( written );
    Inventory restored{ items, 2 };
    Archive   reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getSlot( relic ).isSameContent( piece ) );

    SW_REQUIRE_TRUE( equipment.equipFromInventory( bag, relic, hashed_string( "MainHand" ) ) == EquipResult::Ok );
    SW_EXPECT_NEAR( static_cast<float32>( first._value ), equipment.sumStat( first._id ), 1.0e-6f );
}

/** @brief [ItemWorkshopTest] 화면이 고르는 끼우기 칸은 첫 빈 칸이고 빼기 칸은 마지막으로 채운 칸이다 */
SW_TEST_CASE( ItemWorkshopTest, ScreenPicksFirstFreeAndLastFilledSocket )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    Inventory bag{ items, 4 };
    Equipment equipment{ items, "MainHand", nullptr, nullptr };
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "blade" ) ) );
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "gem" ) ) );
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "rune" ) ) );
    const int32 blade = ItemWorkshopTestUtil::findSlot( bag, "blade" );
    const int32 mismatched = ItemWorkshopTestUtil::findSlot( bag, "rune" );
    const int32 gem        = ItemWorkshopTestUtil::findSlot( bag, "gem" );

    SW_EXPECT_FALSE( ItemWorkshop::findLastFilledSocket( bag, equipment, hashed_string{}, blade ).has_value() );
    SW_EXPECT_FALSE( ItemWorkshop::findFreeSocket( bag, equipment, hashed_string{}, blade, mismatched ).has_value() ); // 종류가 다르다
    const optional<int32> free = ItemWorkshop::findFreeSocket( bag, equipment, hashed_string{}, blade, gem );
    SW_REQUIRE_TRUE( free.has_value() );
    SW_EXPECT_EQUAL( 0, *free );
    SW_REQUIRE_TRUE( ItemWorkshop::socket( bag, equipment, hashed_string{}, blade, gem, *free ) == InventoryCommandResult::Ok );
    const optional<int32> filled = ItemWorkshop::findLastFilledSocket( bag, equipment, hashed_string{}, blade );
    SW_REQUIRE_TRUE( filled.has_value() );
    SW_EXPECT_EQUAL( 0, *filled );
}

/** @brief [ItemWorkshopTest] 실패할 때마다 성공 확률이 pity 만큼 늘고, 성공하면 누적이 비며, 누적은 개체 상태로 왕복한다 */
SW_TEST_CASE( ItemWorkshopTest, FailedEnhancementsRaiseTheChance )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    Inventory bag{ items, 1 };
    Equipment equipment{ items, "MainHand", nullptr, nullptr };
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "stacking" ) ) );
    DeterministicRandom32 random{ 7 };
    EnhanceResult         result = EnhanceResult::None;

    SW_EXPECT_TRUE( ItemWorkshop::findEnhanceChancePercent( bag, equipment, hashed_string{}, 0 ) == optional<float32>{ 0.0f } );
    SW_REQUIRE_TRUE( ItemWorkshop::enhance( bag, equipment, hashed_string{}, 0, random, result ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( result == EnhanceResult::Kept );
    SW_EXPECT_TRUE( bag.getSlot( 0 ).hasInstanceState() );
    SW_EXPECT_TRUE( ItemWorkshop::findEnhanceChancePercent( bag, equipment, hashed_string{}, 0 ) == optional<float32>{ 50.0f } );

    Archive written;
    bag.writeState( written );
    Inventory restored{ items, 1 };
    Archive   reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( 1, restored.getSlot( 0 )._enhanceFailCount );

    // 두 번 실패하면 100% 라 세 번째까지에는 반드시 성공하고 누적이 0 으로 돌아온다.
    for ( int32 attempt = 0; attempt < 3 && bag.getSlot( 0 )._enhanceLevel == 0; ++attempt )
    {
        SW_REQUIRE_TRUE( ItemWorkshop::enhance( bag, equipment, hashed_string{}, 0, random, result ) == InventoryCommandResult::Ok );
    }
    SW_EXPECT_EQUAL( 1, bag.getSlot( 0 )._enhanceLevel );
    SW_EXPECT_EQUAL( 0, bag.getSlot( 0 )._enhanceFailCount );
}

/** @brief [ItemWorkshopTest] 강화는 단계 표대로 오르고, 실패하면 하락 · 파괴(끼운 것은 돌아온다)하며, 재료가 모자라거나 마지막 단계면 거절한다 */
SW_TEST_CASE( ItemWorkshopTest, EnhanceFollowsTheLevelTable )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    Inventory     bag{ items, 8 };
    Equipment     equipment{ items, "MainHand", nullptr, nullptr };
    InventorySlot glass = ItemWorkshopTestUtil::makePiece( "glass_blade" );
    glass.setSocketed( 0, hashed_string( "gem" ) );
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "blade" ) ) );
    SW_REQUIRE_TRUE( bag.addStack( glass ) );
    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "sliding" ) ) );
    SW_REQUIRE_EQUAL( 1, bag.addItem( hashed_string( "shard" ), 1 ) );

    DeterministicRandom32 random{ 1234u };
    EnhanceResult         result = EnhanceResult::None;
    const int32           blade  = ItemWorkshopTestUtil::findSlot( bag, "blade" );
    SW_EXPECT_TRUE( ItemWorkshop::enhance( bag, equipment, hashed_string{}, blade, random, result ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( result == EnhanceResult::Success );
    SW_EXPECT_EQUAL( 1, bag.getSlot( blade )._enhanceLevel );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( hashed_string( "shard" ) ) );
    SW_EXPECT_TRUE( ItemWorkshop::evaluateEnhance( bag, equipment, hashed_string{}, blade ) == InventoryCommandResult::NotUsable ); // 마지막 단계

    SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( "plain_blade" ) ) );
    const int32 plain = ItemWorkshopTestUtil::findSlot( bag, "plain_blade" );
    SW_EXPECT_TRUE( ItemWorkshop::evaluateEnhance( bag, equipment, hashed_string{}, plain ) == InventoryCommandResult::InvalidCount ); // 재료 없음

    const int32 sliding = ItemWorkshopTestUtil::findSlot( bag, "sliding" );
    SW_EXPECT_TRUE( ItemWorkshop::enhance( bag, equipment, hashed_string{}, sliding, random, result ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( ItemWorkshop::enhance( bag, equipment, hashed_string{}, sliding, random, result ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( result == EnhanceResult::Downgraded );
    SW_EXPECT_EQUAL( 0, bag.getSlot( sliding )._enhanceLevel );

    SW_EXPECT_TRUE( ItemWorkshop::enhance( bag, equipment, hashed_string{}, ItemWorkshopTestUtil::findSlot( bag, "glass_blade" ), random, result ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( result == EnhanceResult::Destroyed );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( hashed_string( "glass_blade" ) ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "gem" ) ) );
}

/** @brief [ItemWorkshopTest] 강화 확률은 씨앗 난수다 — 같은 씨앗은 같은 결과를 낸다 */
SW_TEST_CASE( ItemWorkshopTest, SameSeedRollsSameResults )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    const vector<EnhanceResult> listFirst  = ItemWorkshopTestUtil::rollHalfChances( items, 77u );
    const vector<EnhanceResult> listSecond = ItemWorkshopTestUtil::rollHalfChances( items, 77u );
    SW_REQUIRE_EQUAL( size_t( 4 ), listFirst.size() );
    SW_EXPECT_TRUE( listFirst == listSecond );
}

/** @brief [ItemWorkshopTest] 어빌리티 칸은 같은 종류만 받고, 찬 칸에 끼우면 있던 것이 가방으로 돌아오며, 빼면 돌려받는다 */
SW_TEST_CASE( ItemWorkshopTest, SocketsTakeOnlyTheirKindAndGiveBack )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    Inventory bag{ items, 8 };
    Equipment equipment{ items, "MainHand", nullptr, nullptr };
    for ( const utf8* pItem : { "blade", "gem", "ward", "rune" } )
    {
        SW_REQUIRE_TRUE( bag.addStack( ItemWorkshopTestUtil::makePiece( pItem ) ) );
    }
    const hashed_string none{};
    const int32         blade = 0;
    SW_EXPECT_TRUE( ItemWorkshop::socket( bag, equipment, none, blade, 3, 0 ) == InventoryCommandResult::Refused );     // 룬은 보석 칸에 안 맞는다
    SW_EXPECT_TRUE( ItemWorkshop::socket( bag, equipment, none, blade, 1, 5 ) == InventoryCommandResult::InvalidSlot ); // 없는 칸
    SW_EXPECT_TRUE( ItemWorkshop::socket( bag, equipment, none, blade, blade, 0 ) == InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( ItemWorkshop::socket( bag, equipment, none, blade, 1, 0 ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( bag.getSlot( blade ).getSocketed( 0 ) == hashed_string( "gem" ) );
    SW_EXPECT_TRUE( ItemWorkshop::socket( bag, equipment, none, blade, 2, 0 ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( bag.getSlot( blade ).getSocketed( 0 ) == hashed_string( "ward" ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "gem" ) ) );
    SW_EXPECT_TRUE( ItemWorkshop::unsocket( bag, equipment, none, blade, 0 ) == InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "ward" ) ) );
    SW_EXPECT_TRUE( ItemWorkshop::unsocket( bag, equipment, none, blade, 0 ) == InventoryCommandResult::EmptySlot );
}

/** @brief [ItemWorkshopTest] 분해는 아이템 · 강화 단계의 재료와 끼운 것을 돌려주고, 자리가 없으면 아무것도 바꾸지 않는다. 귀속은 버리지 못한다 */
SW_TEST_CASE( ItemWorkshopTest, DisassembleReturnsSalvageAndSocketed )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    InventorySlot piece = ItemWorkshopTestUtil::makePiece( "blade" );
    piece._enhanceLevel = 1;
    piece.setSocketed( 0, hashed_string( "gem" ) );

    Inventory tight{ items, 1 };
    SW_REQUIRE_TRUE( tight.addStack( piece ) );
    SW_EXPECT_TRUE( ItemWorkshop::disassemble( tight, 0 ) == InventoryCommandResult::NoRoom );
    SW_EXPECT_TRUE( tight.getSlot( 0 ).isSameContent( piece ) );

    Inventory bag{ items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( piece ) );
    SW_EXPECT_TRUE( ItemWorkshop::disassemble( bag, 0 ) == InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( hashed_string( "blade" ) ) );
    SW_EXPECT_EQUAL( 3, bag.getItemCount( hashed_string( "shard" ) ) ); // 아이템 2 + +1 단계 1
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "gem" ) ) );

    Equipment             equipment{ items, "MainHand", nullptr, nullptr };
    Inventory             bound{ items, 1 };
    vector<InventorySlot> listDropped;
    InventoryCommand      drop{};
    drop._kind     = InventoryCommandKind::Drop;
    drop._fromSlot = 0;
    drop._count    = 1;
    SW_REQUIRE_TRUE( bound.addStack( ItemWorkshopTestUtil::makePiece( "sigil" ) ) );
    SW_EXPECT_TRUE( drop.apply( bound, equipment, listDropped ) == InventoryCommandResult::Refused );
    SW_EXPECT_TRUE( ItemWorkshop::evaluateDisassemble( bound, 0 ) == InventoryCommandResult::NotUsable );
    SW_EXPECT_TRUE( listDropped.empty() );
}

/** @brief [ItemWorkshopTest] 세트 효과는 조각 수를 채워야 생기고, 함께 못 끼는 조합은 끼기와 불러오기가 거절한다(불러온 것은 가방으로) */
SW_TEST_CASE( ItemWorkshopTest, SetBonusNeedsPiecesAndExclusivePairsAreRefused )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    ValidationContext context;
    XMLDocument       document;
    SW_REQUIRE_TRUE( document.parseData( R"(<EquipmentSetCatalog>
  <Set id="Warden"><Piece slot="Head" items="helm"/><Piece slot="Feet" items="boots"/><Bonus count="2" effects="GE_Oath"/></Set>
  <Exclusive items="bow,shield"/>
</EquipmentSetCatalog>)",
                                         "ItemWorkshopTest" ) );
    EquipmentSetCatalog sets;
    SW_REQUIRE_TRUE( sets.load( document.getRoot(), context, XMLSourceText{ "ItemWorkshopTest", document.getSourceText() } ) );

    Equipment             equipment{ items, "Head,Feet,MainHand,OffHand", &sets, nullptr };
    vector<InventorySlot> listRemoved;
    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "MainHand" ), ItemWorkshopTestUtil::makePiece( "bow" ), listRemoved ) == EquipResult::Ok );
    SW_EXPECT_TRUE( equipment.equip( hashed_string( "OffHand" ), ItemWorkshopTestUtil::makePiece( "shield" ), listRemoved ) == EquipResult::Excluded );

    vector<EquipmentWornEffect> listEffect;
    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "Head" ), ItemWorkshopTestUtil::makePiece( "helm" ), listRemoved ) == EquipResult::Ok );
    equipment.collectWornEffects( listEffect );
    SW_EXPECT_TRUE( listEffect.empty() ); // 한 조각
    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "Feet" ), ItemWorkshopTestUtil::makePiece( "boots" ), listRemoved ) == EquipResult::Ok );
    listEffect.clear();
    equipment.collectWornEffects( listEffect );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEffect.size() );
    SW_EXPECT_TRUE( listEffect[0]._effectID == hashed_string( "GE_Oath" ) );

    const auto makeWorn = []( const utf8* pSlot, const utf8* pItem )
    {
        EquipmentSlot worn;
        worn._name = hashed_string( pSlot );
        worn._item = ItemWorkshopTestUtil::makePiece( pItem );
        return worn;
    };
    Inventory bag{ items, 2 };
    SW_EXPECT_LOG( "Equipment.SavedItemNotWorn" );
    equipment.restoreWorn( { makeWorn( "MainHand", "bow" ), makeWorn( "OffHand", "shield" ) }, bag );
    SW_EXPECT_NOT_NULL( equipment.findEquipped( hashed_string( "MainHand" ) ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "shield" ) ) );
}

/**
 * @brief [ItemWorkshopTest] 태그 수 효과는 낀 장비 가운데 그 태그(하위 태그 포함)를 단 것의 수로 걸리고, 채운 단계가 모두 걸리며, 벗으면 빠진다
 * @details 변이: `EquipmentSetCatalog::collectBonusEffects` 가 `<TagSet>` 을 돌지 않으면 투구를 낀 뒤의 단언부터 효과가 비어 진다.
 */
SW_TEST_CASE( ItemWorkshopTest, TagTierEffectsFollowTheWornTagCount )
{
    (void)test::declareTestTag( "ItemWorkshopTest.Ember.Deep" ); // 부모 `ItemWorkshopTest.Ember` 도 선언된다
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="ember_helm" slot="Head" tags="ItemWorkshopTest.Ember"/>
  <Item id="ember_boots" slot="Feet" tags="ItemWorkshopTest.Ember.Deep"/>
  <Item id="plain_blade" slot="MainHand"/>
</ItemCatalog>)",
                                                 "ItemWorkshopTest" ) );
    ValidationContext context;
    XMLDocument       document;
    SW_REQUIRE_TRUE( document.parseData( R"(<EquipmentSetCatalog>
  <TagSet tag="ItemWorkshopTest.Ember"><Bonus count="1" effects="GE_Spark"/><Bonus count="2" effects="GE_Blaze"/></TagSet>
</EquipmentSetCatalog>)",
                                         "ItemWorkshopTest" ) );
    EquipmentSetCatalog sets;
    SW_REQUIRE_TRUE( sets.load( document.getRoot(), context, XMLSourceText{ "ItemWorkshopTest", document.getSourceText() } ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), sets.getTagSets().size() );

    Equipment                   equipment{ items, "Head,Feet,MainHand", &sets, nullptr };
    vector<InventorySlot>       listRemoved;
    vector<EquipmentWornEffect> listEffect;
    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "MainHand" ), ItemWorkshopTestUtil::makePiece( "plain_blade" ), listRemoved ) == EquipResult::Ok );
    equipment.collectWornEffects( listEffect );
    SW_EXPECT_TRUE( listEffect.empty() ); // 태그 없는 장비는 세지 않는다

    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "Head" ), ItemWorkshopTestUtil::makePiece( "ember_helm" ), listRemoved ) == EquipResult::Ok );
    equipment.collectWornEffects( listEffect );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEffect.size() );
    SW_EXPECT_TRUE( listEffect[0]._effectID == hashed_string( "GE_Spark" ) );
    SW_EXPECT_TRUE( listEffect[0]._source == hashed_string( "tag:ItemWorkshopTest.Ember/1" ) );

    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "Feet" ), ItemWorkshopTestUtil::makePiece( "ember_boots" ), listRemoved ) == EquipResult::Ok ); // 하위 태그도 센다
    equipment.collectWornEffects( listEffect );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEffect.size() ); // 채운 단계가 모두 걸린다
    SW_EXPECT_TRUE( listEffect[1]._effectID == hashed_string( "GE_Blaze" ) );

    SW_REQUIRE_TRUE( equipment.unequip( hashed_string( "Head" ), listRemoved ) == EquipResult::Ok );
    equipment.collectWornEffects( listEffect );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEffect.size() );
    SW_EXPECT_TRUE( listEffect[0]._effectID == hashed_string( "GE_Spark" ) );
}

/** @brief [ItemWorkshopTest] 조합 결과는 재료의 강화 단계와 끼운 것을 잇고, 결과에 칸이 모자라면 남은 것은 가방에 돌려준다 */
SW_TEST_CASE( ItemWorkshopTest, CraftingInheritsEnhanceAndSockets )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "ItemWorkshopTest" ) );
    RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog>
  <Recipe id="remake" known="true" inheritEnhance="true" inheritSockets="true"><In item="blade"/><Out item="plain_blade"/></Recipe>
</RecipeCatalog>)",
                                                   "ItemWorkshopTest" ) );
    InventorySlot piece = ItemWorkshopTestUtil::makePiece( "blade" );
    piece._enhanceLevel = 1;
    piece.setSocketed( 0, hashed_string( "gem" ) );
    piece.setSocketed( 1, hashed_string( "ward" ) );
    Inventory bag{ items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( piece ) );

    Crafter crafter{ recipes };
    SW_REQUIRE_TRUE( crafter.craft( hashed_string( "remake" ), bag, hashed_string{}, 1 ) == CraftResult::Ok );
    const int32 made = ItemWorkshopTestUtil::findSlot( bag, "plain_blade" );
    SW_REQUIRE_TRUE( made != InventoryCommand::kNoSlot );
    SW_EXPECT_EQUAL( 1, bag.getSlot( made )._enhanceLevel );
    SW_EXPECT_TRUE( bag.getSlot( made ).getSocketed( 0 ) == hashed_string( "gem" ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "ward" ) ) );
}

/** @brief [ItemWorkshopTest] 장비 진화는 강화 단계 · 재료를 보고, 끼운 것을 잇고, 낀 장비도 그 자리에서 바뀌며, 되돌려도 재료는 돌아오지 않는다 */
SW_TEST_CASE( ItemWorkshopTest, EvolutionSwapsTheItemAndRevertsIt )
{
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="cap" slot="Head" enhance="Sure" sockets="Gem">
    <Evolve to="cap_elite" level="1" material="shard" materialCount="2" revertible="true"/>
    <Evolve to="hood" item="shard"/>
  </Item>
  <Item id="cap_elite" slot="Head" enhance="Sure" sockets="Gem"/>
  <Item id="hood" slot="Head" enhance="Sure"/>
  <Item id="gem" socketKind="Gem"/>
  <Item id="shard" maxStack="20"/>
  <EnhanceTable id="Sure"><Level success="1"/></EnhanceTable>
</ItemCatalog>)",
                                                 "ItemWorkshopTest" ) );
    Inventory     bag{ items, 6 };
    Equipment     equipment{ items, "Head", nullptr, nullptr };
    InventorySlot cap = ItemWorkshopTestUtil::makePiece( "cap" );
    cap.setSocketed( 0, hashed_string( "gem" ) );
    SW_REQUIRE_TRUE( bag.addStack( cap ) );
    SW_REQUIRE_EQUAL( 3, bag.addItem( hashed_string( "shard" ), 3 ) );
    const hashed_string none{};
    const hashed_string elite( "cap_elite" );
    const int32         slot = ItemWorkshopTestUtil::findSlot( bag, "cap" );

    vector<hashed_string> listTarget;
    ItemWorkshop::collectEvolveTargets( bag, equipment, none, slot, listTarget );
    SW_EXPECT_TRUE( listTarget.empty() ); // 강화 전이고, hood 는 끼운 보석을 받을 칸이 없다
    SW_EXPECT_TRUE( ItemWorkshop::evolve( bag, equipment, none, slot, elite ) == InventoryCommandResult::NotUsable );
    SW_EXPECT_TRUE( ItemWorkshop::evaluateEvolve( bag, equipment, none, slot, hashed_string( "hood" ) ) == InventoryCommandResult::Refused );

    DeterministicRandom32 random{ 1u };
    EnhanceResult         result = EnhanceResult::None;
    SW_REQUIRE_TRUE( ItemWorkshop::enhance( bag, equipment, none, slot, random, result ) == InventoryCommandResult::Ok );
    SW_REQUIRE_TRUE( ItemWorkshop::evolve( bag, equipment, none, slot, elite ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( bag.getSlot( slot )._itemID == elite );
    SW_EXPECT_EQUAL( 1, bag.getSlot( slot )._enhanceLevel );
    SW_EXPECT_TRUE( bag.getSlot( slot ).getSocketed( 0 ) == hashed_string( "gem" ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "shard" ) ) );

    vector<InventorySlot> listRemoved;
    SW_REQUIRE_TRUE( equipment.equip( hashed_string( "Head" ), bag.takeFromSlot( slot, 1 ), listRemoved ) == EquipResult::Ok );
    SW_REQUIRE_TRUE( ItemWorkshop::devolve( bag, equipment, hashed_string( "Head" ), InventoryCommand::kNoSlot ) == InventoryCommandResult::Ok );
    const InventorySlot* const pWorn = equipment.findEquipped( hashed_string( "Head" ) );
    SW_REQUIRE_NOT_NULL( pWorn );
    SW_EXPECT_TRUE( pWorn->_itemID == hashed_string( "cap" ) );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( hashed_string( "cap_elite" ) ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( hashed_string( "shard" ) ) ); // 재료는 돌아오지 않는다
    SW_EXPECT_TRUE( ItemWorkshop::devolve( bag, equipment, hashed_string( "Head" ), InventoryCommand::kNoSlot ) == InventoryCommandResult::NotUsable );
}

SW_TEST_FILE_END()
