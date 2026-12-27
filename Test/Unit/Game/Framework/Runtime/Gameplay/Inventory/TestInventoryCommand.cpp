#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/EquipmentSetCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestInventoryCommand )

// InventoryCommandTest — 가방 · 장비 조작 명령의 검사와 적용: 옮기기(겹치기 · 바꾸기), 나누기, 버리기, 장착 · 해제, 사용, 서버가 거절할 요청(범위 밖 · 복제 수량 · 음수), 인벤토리 화면이 드는 장비 컴포넌트 약한 참조(nogpu).

namespace
{
    /** @brief 포션(겹침 10) · 칼(무기 칸) · 돌(겹침 10, 쓰임 없음)과 가방 네 칸 · 장비(Head · MainHand)입니다. */
    struct BagFixture
    {
        sw::ItemCatalog               _items;
        sw::Inventory                 _bag{ _items, 4 };
        sw::Equipment                 _equipment{ _items, "Head,MainHand", nullptr, nullptr };
        sw::vector<sw::InventorySlot> _listDropped;

        BagFixture()
        {
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="potion" category="Consumable" maxStack="10" weight="0.1" useEffect="Heal"/>
  <Item id="sword" category="Weapon" slot="MainHand" maxStack="1" weight="3"><Stats attack="12"/></Item>
  <Item id="stone" category="Material" maxStack="10" weight="1"/>
</ItemCatalog>)",
                                                          "InventoryCommandTest" ) );
        }

        sw::InventoryCommandResult run( sw::InventoryCommandKind kind, int32 from, int32 to = sw::InventoryCommand::kNoSlot, int32 count = 0, const utf8* pEquipSlot = "" )
        {
            sw::InventoryCommand command{};
            command._kind      = kind;
            command._fromSlot  = from;
            command._toSlot    = to;
            command._count     = count;
            command._equipSlot = sw::hashed_string( pEquipSlot );
            return command.apply( _bag, _equipment, _listDropped );
        }
    };

    const sw::hashed_string kPotion{ "potion" };
    const sw::hashed_string kSword{ "sword" };
} // namespace

/** @brief [InventoryCommandTest] 옮기기는 같은 아이템이면 겹치고 다르면 바꾼다. 나누기는 일부만 떼어 빈 칸에 둔다 */
SW_TEST_CASE( InventoryCommandTest, MoveStacksOrSwapsAndSplitTakesPart )
{
    BagFixture fixture;
    SW_REQUIRE_EQUAL( 6, fixture._bag.addItem( kPotion, 6 ) );
    SW_REQUIRE_EQUAL( 1, fixture._bag.addItem( kSword, 1 ) );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Split, 0, sw::InventoryCommand::kNoSlot, 2 ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 4, fixture._bag.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 2, fixture._bag.getSlot( 2 )._count );                                                  // 첫 빈 칸
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Move, 2, 0 ) == sw::InventoryCommandResult::Ok ); // 같은 아이템 — 겹친다
    SW_EXPECT_EQUAL( 6, fixture._bag.getSlot( 0 )._count );
    SW_EXPECT_TRUE( fixture._bag.getSlot( 2 ).isEmpty() );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Move, 1, 0 ) == sw::InventoryCommandResult::Ok ); // 다른 아이템 — 바꾼다
    SW_EXPECT_TRUE( fixture._bag.getSlot( 0 )._itemID == kSword );
    SW_EXPECT_TRUE( fixture._bag.getSlot( 1 )._itemID == kPotion );
}

/** @brief [InventoryCommandTest] 리플레이 명령 트랙에 싣는 바이트는 같은 명령으로 읽히고, 명령 바이트를 실은 의도도 왕복한다. 범위 밖 종류는 거절한다 */
SW_TEST_CASE( InventoryCommandTest, CommandBytesRoundTripThroughIntent )
{
    sw::InventoryCommand command{};
    command._kind      = sw::InventoryCommandKind::Equip;
    command._fromSlot  = 3;
    command._toSlot    = -1;
    command._count     = 2;
    command._equipSlot = sw::hashed_string( "MainHand" );
    sw::BitWriter commandWriter;
    SW_REQUIRE_TRUE( command.write( commandWriter ) );

    sw::ControlIntent intent{};
    intent._listCommandByte.assign( commandWriter.getBytes().data(), commandWriter.getBytes().data() + commandWriter.getByteCount() );
    sw::BitWriter intentWriter;
    SW_REQUIRE_TRUE( intent.write( intentWriter ) );
    sw::ControlIntent read{};
    sw::BitReader     intentReader( intentWriter.getBytes().data(), intentWriter.getByteCount() );
    SW_REQUIRE_TRUE( read.read( intentReader ) );
    SW_EXPECT_TRUE( read == intent );

    sw::InventoryCommand readCommand{};
    sw::BitReader        commandReader( read._listCommandByte.data(), static_cast<int32>( read._listCommandByte.size() ) );
    SW_REQUIRE_TRUE( readCommand.read( commandReader ) );
    SW_EXPECT_TRUE( readCommand._kind == command._kind );
    SW_EXPECT_EQUAL( 3, readCommand._fromSlot );
    SW_EXPECT_EQUAL( -1, readCommand._toSlot );
    SW_EXPECT_EQUAL( 2, readCommand._count );
    SW_EXPECT_TRUE( readCommand._equipSlot == command._equipSlot );

    sw::InventoryCommand dye{};
    dye._kind             = sw::InventoryCommandKind::SetCustomization;
    dye._equipSlot        = sw::hashed_string( "Head" );
    dye._itemID           = sw::hashed_string( "potion" );
    dye._pickupName       = sw::hashed_string( "PotionPile" );
    dye._value._parameter = sw::hashed_string( "Tint" );
    dye._value._option    = sw::hashed_string( "Red" );
    dye._value._number._x = 0.25f;
    dye._value._number._w = 1.0f;
    sw::BitWriter dyeWriter;
    SW_REQUIRE_TRUE( dye.write( dyeWriter ) );
    sw::InventoryCommand readDye{};
    sw::BitReader        dyeReader( dyeWriter.getBytes().data(), dyeWriter.getByteCount() );
    SW_REQUIRE_TRUE( readDye.read( dyeReader ) );
    SW_EXPECT_TRUE( readDye._kind == sw::InventoryCommandKind::SetCustomization );
    SW_EXPECT_TRUE( readDye._itemID == dye._itemID );
    SW_EXPECT_TRUE( readDye._pickupName == dye._pickupName );
    SW_EXPECT_TRUE( readDye._value == dye._value );

    // 마지막 종류도 읽힌다 — 읽기는 종류의 범위를 열거 정보에서 본다(끝 열거자 이름을 코드에 적지 않는다)
    sw::InventoryCommand reroll{};
    reroll._kind = sw::InventoryCommandKind::Reroll;
    sw::BitWriter rerollWriter;
    SW_REQUIRE_TRUE( reroll.write( rerollWriter ) );
    sw::InventoryCommand readReroll{};
    sw::BitReader        rerollReader( rerollWriter.getBytes().data(), rerollWriter.getByteCount() );
    SW_REQUIRE_TRUE( readReroll.read( rerollReader ) );
    SW_EXPECT_TRUE( readReroll._kind == sw::InventoryCommandKind::Reroll );

    sw::BitWriter badWriter;
    badWriter.writeVarUint( 200u ); // 없는 종류
    badWriter.writeVarInt( 0 );
    badWriter.writeVarInt( 0 );
    badWriter.writeVarInt( 0 );
    badWriter.writeBlob( nullptr, 0 );
    sw::InventoryCommand bad{};
    sw::BitReader        badReader( badWriter.getBytes().data(), badWriter.getByteCount() );
    SW_EXPECT_FALSE( bad.read( badReader ) );
}

/** @brief [InventoryCommandTest] 읽기 상한보다 긴 이름(월드 오브젝트 이름은 상한이 없다)은 쓰지 않고 거절한다. 상한 길이는 쓰고 다시 읽힌다 */
SW_TEST_CASE( InventoryCommandTest, NameOverReadLimitIsNotWritten )
{
    SW_EXPECT_LOG( "InventoryCommand.NameTooLong" );
    sw::InventoryCommand pickUp{};
    pickUp._kind       = sw::InventoryCommandKind::PickUp;
    pickUp._pickupName = sw::hashed_string( sw::string( static_cast<size_t>( sw::InventoryCommand::kMaxNameBytes ) + 1, 'a' ) );
    sw::BitWriter tooLong;
    SW_EXPECT_FALSE( pickUp.write( tooLong ) );
    SW_EXPECT_EQUAL( 0, tooLong.getByteCount() );

    pickUp._pickupName = sw::hashed_string( sw::string( static_cast<size_t>( sw::InventoryCommand::kMaxNameBytes ), 'a' ) );
    sw::BitWriter atLimit;
    SW_REQUIRE_TRUE( pickUp.write( atLimit ) );
    sw::InventoryCommand read{};
    sw::BitReader        reader( atLimit.getBytes().data(), atLimit.getByteCount() );
    SW_REQUIRE_TRUE( read.read( reader ) );
    SW_EXPECT_TRUE( read._pickupName == pickUp._pickupName );
}

/** @brief [InventoryCommandTest] 서버가 거절할 요청 — 범위 밖 칸 · 같은 칸 · 빈 칸 · 0 이하 수량 · 가진 것보다 많은 수량(복제) · 전부 나누기는 아무것도 바꾸지 않는다 */
SW_TEST_CASE( InventoryCommandTest, RejectsForgedRequests )
{
    BagFixture fixture;
    SW_REQUIRE_EQUAL( 3, fixture._bag.addItem( kPotion, 3 ) );
    const uint32 revision = fixture._bag.getRevision();
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Move, 0, 9 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Move, -1, 1 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Move, 0, 0 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Move, 2, 0 ) == sw::InventoryCommandResult::EmptySlot );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Split, 0, sw::InventoryCommand::kNoSlot, -2 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Split, 0, sw::InventoryCommand::kNoSlot, 3 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Drop, 0, sw::InventoryCommand::kNoSlot, 4 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Drop, 0, sw::InventoryCommand::kNoSlot, 0 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_EQUAL( revision, fixture._bag.getRevision() );
    SW_EXPECT_EQUAL( 3, fixture._bag.getItemCount( kPotion ) );
    SW_EXPECT_TRUE( fixture._listDropped.empty() );
}

/** @brief [InventoryCommandTest] 버리기는 꺼낸 조각을 넘기고, 장착 · 해제는 장비 칸과 가방을 오가며 능력치가 따라온다. 쓰임이 없는 것은 쓰지 못한다 */
SW_TEST_CASE( InventoryCommandTest, DropEquipUnequipAndUse )
{
    BagFixture fixture;
    SW_REQUIRE_EQUAL( 5, fixture._bag.addItem( kPotion, 5 ) );
    SW_REQUIRE_EQUAL( 1, fixture._bag.addItem( kSword, 1 ) );
    SW_REQUIRE_EQUAL( 1, fixture._bag.addItem( sw::hashed_string( "stone" ), 1 ) );

    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Drop, 0, sw::InventoryCommand::kNoSlot, 2 ) == sw::InventoryCommandResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listDropped.size() );
    SW_EXPECT_EQUAL( 2, fixture._listDropped[0]._count );
    SW_EXPECT_EQUAL( 3, fixture._bag.getItemCount( kPotion ) );

    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Equip, 0, sw::InventoryCommand::kNoSlot, 0, "MainHand" ) == sw::InventoryCommandResult::Refused ); // 포션은 무기 칸에 못 낀다
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Equip, 1 ) == sw::InventoryCommandResult::Ok );                                                    // 받는 칸을 고른다
    const sw::InventorySlot* pWorn = fixture._equipment.findEquipped( sw::hashed_string( "MainHand" ) );
    SW_REQUIRE_TRUE( pWorn != nullptr );
    SW_EXPECT_TRUE( pWorn->_itemID == kSword );
    sw::StatBlock stats;
    fixture._equipment.computeStats( stats );
    SW_EXPECT_EQUAL( 12.0f, stats.getValue( sw::hashed_string( "attack" ) ) );
    SW_EXPECT_EQUAL( 0, fixture._bag.getItemCount( kSword ) );

    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Unequip, sw::InventoryCommand::kNoSlot, sw::InventoryCommand::kNoSlot, 0, "MainHand" ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture._bag.getItemCount( kSword ) );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Unequip, sw::InventoryCommand::kNoSlot, sw::InventoryCommand::kNoSlot, 0, "MainHand" ) == sw::InventoryCommandResult::EmptySlot );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Unequip, sw::InventoryCommand::kNoSlot, sw::InventoryCommand::kNoSlot, 0, "Tail" ) == sw::InventoryCommandResult::InvalidSlot );

    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Use, 0 ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 2, fixture._bag.getItemCount( kPotion ) );
    const sw::optional<int32> stoneSlot = fixture._bag.findFirstSlot( sw::hashed_string( "stone" ) );
    SW_REQUIRE_TRUE( stoneSlot.has_value() );
    SW_EXPECT_TRUE( fixture.run( sw::InventoryCommandKind::Use, stoneSlot.value() ) == sw::InventoryCommandResult::NotUsable );
}

/** @brief [InventoryCommandTest] 주기는 모르는 아이템 · 0 이하 수량 · 자리 없음을 거절하고, 받으면 가방에 넣는다. 스키마 · 월드가 필요한 종류는 가방만으로 적용하지 않는다 */
SW_TEST_CASE( InventoryCommandTest, GiveChecksTheBagAndWorldKindsNeedTheComponent )
{
    BagFixture           fixture;
    sw::InventoryCommand give{};
    give._kind   = sw::InventoryCommandKind::Give;
    give._itemID = sw::hashed_string( "ghost" );
    give._count  = 1;
    SW_EXPECT_TRUE( give.apply( fixture._bag, fixture._equipment, fixture._listDropped ) == sw::InventoryCommandResult::Refused );
    give._itemID = kPotion;
    give._count  = 0;
    SW_EXPECT_TRUE( give.apply( fixture._bag, fixture._equipment, fixture._listDropped ) == sw::InventoryCommandResult::InvalidCount );
    give._count = 3;
    SW_EXPECT_TRUE( give.apply( fixture._bag, fixture._equipment, fixture._listDropped ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 3, fixture._bag.getItemCount( kPotion ) );
    give._count = 41; // 네 칸 × 겹침 10 을 넘는다
    SW_EXPECT_TRUE( give.apply( fixture._bag, fixture._equipment, fixture._listDropped ) == sw::InventoryCommandResult::NoRoom );
    SW_EXPECT_EQUAL( 3, fixture._bag.getItemCount( kPotion ) );

    sw::InventoryCommand pickUp{};
    pickUp._kind = sw::InventoryCommandKind::PickUp;
    SW_EXPECT_TRUE( pickUp.apply( fixture._bag, fixture._equipment, fixture._listDropped ) == sw::InventoryCommandResult::InvalidSlot );
    sw::InventoryCommand dye{};
    dye._kind      = sw::InventoryCommandKind::SetCustomization;
    dye._equipSlot = sw::hashed_string( "Head" );
    SW_EXPECT_TRUE( dye.validate( fixture._bag, fixture._equipment ) == sw::InventoryCommandResult::EmptySlot );
}

/**
 * @brief [InventoryCommandTest] 저장된 차림을 놓을 때 칸 차례와 상관없이 조건이 맞고, 낀 채 숨김인 것은 숨김으로 남고, 낄 수 없는 것은 가방이 차도 잃지 않는다
 */
SW_TEST_CASE( InventoryCommandTest, RestoredWornItemsDoNotDependOnSlotOrderAndAreNeverLost )
{
    (void)sw::test::declareTestTag( "InventoryCommandTest.Plate" );
    (void)sw::test::declareTestTag( "InventoryCommandTest.Missing" ); // 선언했지만 어느 아이템도 갖지 않은 태그다
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="helm" category="Armor" slot="Head" maxStack="1"><Requires equippedTag="InventoryCommandTest.Plate"/></Item>
  <Item id="cape" category="Armor" slot="Back" maxStack="1" breakPolicy="KeepHidden"><Requires equippedTag="InventoryCommandTest.Missing"/></Item>
  <Item id="plate" category="Armor" slot="Body" maxStack="1" tags="InventoryCommandTest.Plate"/>
</ItemCatalog>)",
                                                 "InventoryCommandTest" ) );
    sw::Equipment equipment{ items, "Head,Back,Body", nullptr, nullptr };
    sw::Inventory bag{ items, 1 };
    SW_REQUIRE_EQUAL( 1, bag.addItem( sw::hashed_string( "plate" ), 1 ) ); // 가방이 찼다

    const auto makeWorn = []( const utf8* pSlot, const utf8* pItem )
    {
        sw::EquipmentSlot worn;
        worn._name         = sw::hashed_string( pSlot );
        worn._item._itemID = sw::hashed_string( pItem );
        worn._item._count  = 1;
        return worn;
    };
    SW_EXPECT_LOG( "Equipment.SavedItemNotWorn" );
    equipment.restoreWorn( { makeWorn( "Head", "helm" ), makeWorn( "Back", "cape" ), makeWorn( "Body", "plate" ), makeWorn( "Gone", "plate" ) }, bag );
    SW_EXPECT_NOT_NULL( equipment.findEquipped( sw::hashed_string( "Head" ) ) ); // 하나씩 끼면 Body 를 놓기 전이라 조건이 깨진다
    SW_EXPECT_NOT_NULL( equipment.findEquipped( sw::hashed_string( "Back" ) ) );
    SW_EXPECT_TRUE( equipment.isSuppressed( sw::hashed_string( "Back" ) ) );
    SW_EXPECT_NOT_NULL( equipment.findEquipped( sw::hashed_string( "Body" ) ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), bag.getOverflow().size() );
    SW_EXPECT_TRUE( bag.getOverflow()[0]._itemID == sw::hashed_string( "plate" ) );
}

/**
 * @brief [InventoryCommandTest] 세트 조건은 초기화에 준 세트 정보로 판정한다 — 조각을 낀 뒤에야 낄 수 있다
 */
SW_TEST_CASE( InventoryCommandTest, SetConditionUsesTheLookupGivenAtInitialize )
{
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="helm" category="Armor" slot="Head" maxStack="1"/>
  <Item id="cape" category="Armor" slot="Back" maxStack="1"><Requires set="Knight" pieces="1"/></Item>
</ItemCatalog>)",
                                                 "InventoryCommandTest" ) );
    sw::ValidationContext context;
    sw::XMLDocument       doc;
    SW_REQUIRE_TRUE( doc.parseData( R"(<EquipmentSetCatalog><Set id="Knight"><Piece slot="Head" items="helm"/></Set></EquipmentSetCatalog>)", "InventoryCommandTest" ) );
    sw::EquipmentSetCatalog sets;
    SW_REQUIRE_TRUE( sets.load( doc.getRoot(), context, sw::XMLSourceText{ "InventoryCommandTest", doc.getSourceText() } ) );
    sw::Equipment equipment{ items, "Head,Back", &sets, nullptr };
    SW_EXPECT_TRUE( equipment.evaluateEquip( sw::hashed_string( "Back" ), sw::hashed_string( "cape" ) ) == sw::EquipResult::ConditionNotMet );
    sw::InventorySlot helm;
    helm._itemID = sw::hashed_string( "helm" );
    helm._count  = 1;
    sw::vector<sw::InventorySlot> listRemoved;
    SW_REQUIRE_TRUE( equipment.equip( sw::hashed_string( "Head" ), helm, listRemoved ) == sw::EquipResult::Ok );
    SW_EXPECT_TRUE( equipment.canEquip( sw::hashed_string( "Back" ), sw::hashed_string( "cape" ) ) );
}

/**
 * @brief [InventoryCommandTest] 캐릭터 조건은 빌린 캐릭터 정보로 판정하고, 정보가 바뀌면 함께 벗겨진 것이 가방(차면 넘침)으로 간다
 */
SW_TEST_CASE( InventoryCommandTest, CharacterConditionFollowsTheBorrowedContext )
{
    (void)sw::test::declareTestTag( "InventoryCommandTest.Royal" );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="crown" category="Armor" slot="Head" maxStack="1"><Requires characterTag="InventoryCommandTest.Royal"/></Item>
  <Item id="belt" category="Armor" slot="Waist" maxStack="1" breakPolicy="KeepHidden"><Requires bodyShape="Slim,Average"/></Item>
</ItemCatalog>)",
                                                 "InventoryCommandTest" ) );
    sw::EquipmentCharacterContext character;
    character._tags.addTag( sw::test::declareTestTag( "InventoryCommandTest.Royal" ) );
    character._bodyShape = sw::hashed_string( "Slim" );
    sw::Equipment equipment{ items, "Head,Waist", nullptr, &character };
    sw::Inventory bag{ items, 0 };
    sw::InventorySlot item;
    item._count  = 1;
    item._itemID = sw::hashed_string( "crown" );
    sw::vector<sw::InventorySlot> listRemoved;
    SW_REQUIRE_TRUE( equipment.equip( sw::hashed_string( "Head" ), item, listRemoved ) == sw::EquipResult::Ok );
    item._itemID = sw::hashed_string( "belt" );
    SW_REQUIRE_TRUE( equipment.equip( sw::hashed_string( "Waist" ), item, listRemoved ) == sw::EquipResult::Ok );

    character._tags.clear();
    character._bodyShape = sw::hashed_string( "Heavy" );
    equipment.settleCharacterChange( bag );
    SW_EXPECT_NULL( equipment.findEquipped( sw::hashed_string( "Head" ) ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), bag.getOverflow().size() );
    SW_EXPECT_TRUE( bag.getOverflow()[0]._itemID == sw::hashed_string( "crown" ) );
    SW_EXPECT_TRUE( equipment.isSuppressed( sw::hashed_string( "Waist" ) ) );

    character._bodyShape = sw::hashed_string( "Average" );
    equipment.settleCharacterChange( bag );
    SW_EXPECT_FALSE( equipment.isSuppressed( sw::hashed_string( "Waist" ) ) );
}

/**
 * @brief [InventoryCommandTest] 시작 전에 받은 상태는 다시 떠도 그대로다 — 불러온 직후의 저장이 장비를 기본값으로 덮지 않는다
 */
SW_TEST_CASE( InventoryCommandTest, StateHeldBeforePlaySurvivesAnotherCapture )
{
    sw::GameObject characterOwner;
    sw::CharacterEquipmentComponent character{ characterOwner };
    const sw::vector<uint8>         saved{ 1, 2, 3, 4, 5 }; // 걸지 않은 바이트라 뜻은 상관없다
    sw::ComponentStateCodec::restoreComponent( character, sw::vector<uint8>( saved ) );
    sw::vector<uint8> captured;
    sw::ComponentStateCodec::make<sw::CharacterEquipmentComponent>( "CharacterEquipmentComponent" )._pWrite( character, captured, nullptr );
    SW_EXPECT_TRUE( captured == saved );
}

/**
 * @brief [InventoryCommandTest] 인벤토리 화면이 드는 장비 컴포넌트 약한 참조는 컴포넌트가 사라지면 빈다
 * @details 화면은 엔진 UI 가 소유해 씬 · 게임 인스턴스보다 오래 산다 — 날 포인터면 캐릭터가 지워진 뒤 다음 틱이 사라진 컴포넌트를 읽는다(상점 공급자와 같은 모양).
 */
SW_TEST_CASE( InventoryCommandTest, ScreenReferenceEmptiesWhenTheEquipmentComponentIsDestroyed )
{
    sw::WeakRef<sw::CharacterEquipmentComponent> reference;
    {
        sw::GameObject characterOwner;
        sw::CharacterEquipmentComponent character{ characterOwner };
        reference = sw::WeakRef<sw::CharacterEquipmentComponent>{ character };
        SW_EXPECT_TRUE( reference.get() == &character );
    }
    SW_EXPECT_NULL( reference.get() );
}

SW_TEST_FILE_END()
