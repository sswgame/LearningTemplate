#include "pch.h"

#include "Core/Memory/WeakRef.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/EquipmentSetCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestInventoryCommand )

// InventoryCommandTest — 가방 · 장비 조작 명령의 검사와 적용: 옮기기(겹치기 · 바꾸기), 나누기, 버리기, 장착 · 해제, 사용, 서버가 거절할 요청(범위 밖 · 복제 수량 · 음수), 명령 호출 바이트와 명령 함수만 부르기, 원격 검증 짝, 인벤토리 화면이 드는 장비 컴포넌트 약한 참조(nogpu).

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

        sw::InventoryCommandResult move( int32 from, int32 to ) { return sw::InventoryCommand::moveItem( _bag, from, to ); }
        sw::InventoryCommandResult split( int32 from, int32 count ) { return sw::InventoryCommand::splitItem( _bag, from, count ); }
        sw::InventoryCommandResult drop( int32 from, int32 count ) { return sw::InventoryCommand::dropItem( _bag, from, count, _listDropped ); }
        sw::InventoryCommandResult equip( int32 from, const utf8* pEquipSlot = "" ) { return sw::InventoryCommand::equipItem( _bag, _equipment, from, sw::hashed_string( pEquipSlot ) ); }
        sw::InventoryCommandResult unequip( const utf8* pEquipSlot ) { return sw::InventoryCommand::unequipItem( _bag, _equipment, sw::hashed_string( pEquipSlot ) ); }
        sw::InventoryCommandResult use( int32 from ) { return sw::InventoryCommand::useItem( _bag, from ); }
    };

    /** @brief 명령 호출 바이트 @p bytes 를 시작 전 장비 컴포넌트 @p character 의 명령 함수로 부릅니다. */
    sw::optional<sw::InventoryCommandResult> invokeCommand( const sw::BitWriter& bytes, sw::CharacterEquipmentComponent& character )
    {
        sw::BitReader reader( bytes.getBytes().data(), bytes.getByteCount() );
        return sw::GameCommandCall::invoke<sw::InventoryCommandResult>( reader, *sw::CharacterEquipmentComponent::StaticType(), &character );
    }

    const sw::hashed_string kPotion{ "potion" };
    const sw::hashed_string kSword{ "sword" };
} // namespace

/** @brief [InventoryCommandTest] 옮기기는 같은 아이템이면 겹치고 다르면 바꾼다. 나누기는 일부만 떼어 빈 칸에 둔다 */
SW_TEST_CASE( InventoryCommandTest, MoveStacksOrSwapsAndSplitTakesPart )
{
    BagFixture fixture;
    SW_REQUIRE_EQUAL( 6, fixture._bag.addItem( kPotion, 6 ) );
    SW_REQUIRE_EQUAL( 1, fixture._bag.addItem( kSword, 1 ) );
    SW_EXPECT_TRUE( fixture.split( 0, 2 ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 4, fixture._bag.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 2, fixture._bag.getSlot( 2 )._count );                   // 첫 빈 칸
    SW_EXPECT_TRUE( fixture.move( 2, 0 ) == sw::InventoryCommandResult::Ok ); // 같은 아이템 — 겹친다
    SW_EXPECT_EQUAL( 6, fixture._bag.getSlot( 0 )._count );
    SW_EXPECT_TRUE( fixture._bag.getSlot( 2 ).isEmpty() );
    SW_EXPECT_TRUE( fixture.move( 1, 0 ) == sw::InventoryCommandResult::Ok ); // 다른 아이템 — 바꾼다
    SW_EXPECT_TRUE( fixture._bag.getSlot( 0 )._itemID == kSword );
    SW_EXPECT_TRUE( fixture._bag.getSlot( 1 )._itemID == kPotion );
}

/** @brief [InventoryCommandTest] 리플레이 명령 트랙에 싣는 명령 호출 바이트(함수 이름 + 인자)는 의도에 실려 왕복하고, 그 이름의 명령 함수를 다시 부른다 */
SW_TEST_CASE( InventoryCommandTest, CommandCallBytesRoundTripThroughIntent )
{
    sw::BitWriter commandWriter;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( commandWriter, "equipItem", 3, sw::string_view( "MainHand" ) ) );

    sw::ControlIntent intent{};
    intent._listCommandByte.assign( commandWriter.getBytes().data(), commandWriter.getBytes().data() + commandWriter.getByteCount() );
    sw::BitWriter intentWriter;
    SW_REQUIRE_TRUE( intent.write( intentWriter ) );
    sw::ControlIntent read{};
    sw::BitReader     intentReader( intentWriter.getBytes().data(), intentWriter.getByteCount() );
    SW_REQUIRE_TRUE( read.read( intentReader ) );
    SW_EXPECT_TRUE( read == intent );

    // 되읽은 바이트는 그 이름의 명령 함수를 부른다 — 시작 전 컴포넌트라 함수 몸까지 가서 `InvalidSlot` 으로 답한다.
    sw::GameObject                                 characterOwner;
    sw::CharacterEquipmentComponent                character{ characterOwner };
    sw::BitReader                                  commandReader( read._listCommandByte.data(), static_cast<int32>( read._listCommandByte.size() ) );
    const sw::optional<sw::InventoryCommandResult> called =
        sw::GameCommandCall::invoke<sw::InventoryCommandResult>( commandReader, *sw::CharacterEquipmentComponent::StaticType(), &character );
    SW_REQUIRE_TRUE( called.has_value() );
    SW_EXPECT_TRUE( *called == sw::InventoryCommandResult::InvalidSlot );

    // 글 셋 · 실수 넷을 싣는 명령(염색)과 인자 없는 명령(정렬)도 같은 길로 불린다
    sw::BitWriter dyeWriter;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( dyeWriter, "dyeItem", sw::string_view( "Head" ), sw::string_view( "Tint" ), sw::string_view( "Red" ), 0.25f, 0.0f, 0.0f, 1.0f ) );
    SW_EXPECT_TRUE( invokeCommand( dyeWriter, character ) == sw::InventoryCommandResult::InvalidSlot );
    sw::BitWriter sortWriter;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( sortWriter, "sortItems" ) );
    SW_EXPECT_TRUE( invokeCommand( sortWriter, character ) == sw::InventoryCommandResult::InvalidSlot );
}

/** @brief [InventoryCommandTest] 기록의 이름으로는 명령 함수만 불린다 — 없는 이름 · 검증 짝 · 결과 형식이 다른 반사 함수 · 잘린 인자는 부르지 않고 거절한다 */
SW_TEST_CASE( InventoryCommandTest, RecordedCallReachesOnlyCommandFunctions )
{
    sw::GameObject                  characterOwner;
    sw::CharacterEquipmentComponent character{ characterOwner };

    SW_EXPECT_LOG( "GameCommand.CallUnknown" );
    sw::BitWriter missing;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( missing, "conjureItem", 0, 1 ) );
    SW_EXPECT_FALSE( invokeCommand( missing, character ).has_value() );
    // 검증 짝은 `bool` 을, 벗기 개발 함수도 `bool` 을 돌려준다 — 가방 명령의 결과 형식이 아니라 명령이 아니다
    sw::BitWriter validator;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( validator, "validateMoveItem", 0, 1 ) );
    SW_EXPECT_FALSE( invokeCommand( validator, character ).has_value() );
    sw::BitWriter exec;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( exec, "unequipToBag", sw::string_view( "Head" ) ) );
    SW_EXPECT_FALSE( invokeCommand( exec, character ).has_value() );

    // 인자가 모자란 바이트(칸 둘을 받는 옮기기에 하나만)는 함수를 부르지 않는다
    SW_EXPECT_LOG( "GameCommand.CallBroken" );
    sw::BitWriter truncated;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( truncated, "moveItem", 0 ) );
    SW_EXPECT_FALSE( invokeCommand( truncated, character ).has_value() );
}

/** @brief [InventoryCommandTest] 읽기 상한보다 긴 글(월드 오브젝트 이름은 상한이 없다)은 쓰지 않고 거절한다. 상한 길이는 쓰고 다시 불린다 */
SW_TEST_CASE( InventoryCommandTest, TextOverReadLimitIsNotWritten )
{
    SW_EXPECT_LOG( "GameCommand.TextTooLong" );
    const sw::string longName( static_cast<size_t>( sw::GameCommandCall::kMaxNameBytes ) + 1, 'a' );
    sw::BitWriter    tooLong;
    SW_EXPECT_FALSE( sw::GameCommandCall::write( tooLong, "pickUpItem", sw::string_view( longName ) ) );

    sw::GameObject                  characterOwner;
    sw::CharacterEquipmentComponent character{ characterOwner };
    const sw::string                limitName( static_cast<size_t>( sw::GameCommandCall::kMaxNameBytes ), 'a' );
    sw::BitWriter                   atLimit;
    SW_REQUIRE_TRUE( sw::GameCommandCall::write( atLimit, "pickUpItem", sw::string_view( limitName ) ) );
    SW_EXPECT_TRUE( invokeCommand( atLimit, character ) == sw::InventoryCommandResult::InvalidSlot );
    // 시작 전 컴포넌트에 직접 부른 명령도 입구를 지나 같은 답을 낸다
    SW_EXPECT_TRUE( character.pickUpItem( limitName ) == sw::InventoryCommandResult::InvalidSlot );
}

/** @brief [InventoryCommandTest] 원격 호출의 검증 짝은 정상 클라이언트가 보낼 수 없는 꼴(음수 칸 · 0 이하 수량 · 상한을 넘는 이름 · 대상 없음)을 거짓으로 답한다 */
SW_TEST_CASE( InventoryCommandTest, ValidatorsRefuseForgedShapes )
{
    sw::GameObject                  characterOwner;
    sw::CharacterEquipmentComponent character{ characterOwner };
    const sw::string                longName( static_cast<size_t>( sw::GameCommandCall::kMaxNameBytes ) + 1, 'a' );

    SW_EXPECT_TRUE( character.validateMoveItem( 0, 1 ) );
    SW_EXPECT_FALSE( character.validateMoveItem( -1, 1 ) );
    SW_EXPECT_FALSE( character.validateMoveItem( 0, -1 ) );
    SW_EXPECT_TRUE( character.validateSplitItem( 0, 1 ) );
    SW_EXPECT_FALSE( character.validateSplitItem( 0, 0 ) );
    SW_EXPECT_FALSE( character.validateDropItem( 0, -3 ) );
    SW_EXPECT_FALSE( character.validateDropItem( -1, 1 ) );
    SW_EXPECT_TRUE( character.validateEquipItem( 0, "" ) ); // 빈 칸 이름은 "받는 칸을 고른다" 다
    SW_EXPECT_FALSE( character.validateEquipItem( 0, longName ) );
    SW_EXPECT_FALSE( character.validateEquipItem( -1, "Head" ) );
    SW_EXPECT_FALSE( character.validateUnequipItem( "" ) );
    SW_EXPECT_FALSE( character.validateUnequipItem( longName ) );
    SW_EXPECT_FALSE( character.validateUseItem( -1 ) );
    SW_EXPECT_FALSE( character.validateDisassembleItem( -1 ) );
    SW_EXPECT_TRUE( character.validatePickUpItem( "Pickup" ) );
    SW_EXPECT_FALSE( character.validatePickUpItem( "" ) );
    SW_EXPECT_FALSE( character.validatePickUpItem( longName ) );
    SW_EXPECT_TRUE( character.validateDyeItem( "Head", "Tint", "", 0.5f, 0.5f, 0.5f, 1.0f ) );
    SW_EXPECT_FALSE( character.validateDyeItem( "Head", "", "", 0.5f, 0.5f, 0.5f, 1.0f ) );
    SW_EXPECT_FALSE( character.validateDyeItem( "Head", "Tint", longName, 0.5f, 0.5f, 0.5f, 1.0f ) );

    // 대상은 장비 칸 이름이거나, 비우고 가방 칸(0 이상)이다
    SW_EXPECT_TRUE( character.validateEnhanceItem( "Head", sw::InventoryCommand::kNoSlot ) );
    SW_EXPECT_TRUE( character.validateEnhanceItem( "", 2 ) );
    SW_EXPECT_FALSE( character.validateEnhanceItem( "", sw::InventoryCommand::kNoSlot ) );
    SW_EXPECT_FALSE( character.validateEnhanceItem( longName, 0 ) );
    SW_EXPECT_FALSE( character.validateDevolveItem( "Head", -2 ) );
    SW_EXPECT_FALSE( character.validateSocketItem( "Head", sw::InventoryCommand::kNoSlot, -1, 0 ) );
    SW_EXPECT_FALSE( character.validateSocketItem( "Head", sw::InventoryCommand::kNoSlot, 0, -1 ) );
    SW_EXPECT_FALSE( character.validateUnsocketItem( "", 0, -1 ) );
    SW_EXPECT_FALSE( character.validateRerollItem( "", 0, -1 ) );
    SW_EXPECT_TRUE( character.validateEvolveItem( "", 0, "sword" ) );
    SW_EXPECT_FALSE( character.validateEvolveItem( "", 0, "" ) );
}

/** @brief [InventoryCommandTest] 서버가 거절할 요청 — 범위 밖 칸 · 같은 칸 · 빈 칸 · 0 이하 수량 · 가진 것보다 많은 수량(복제) · 전부 나누기는 아무것도 바꾸지 않는다 */
SW_TEST_CASE( InventoryCommandTest, RejectsForgedRequests )
{
    BagFixture fixture;
    SW_REQUIRE_EQUAL( 3, fixture._bag.addItem( kPotion, 3 ) );
    const uint32 revision = fixture._bag.getRevision();
    SW_EXPECT_TRUE( fixture.move( 0, 9 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.move( -1, 1 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.move( 0, 0 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.move( 2, 0 ) == sw::InventoryCommandResult::EmptySlot );
    SW_EXPECT_TRUE( fixture.split( 0, -2 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( fixture.split( 0, 3 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( fixture.split( 7, 1 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.drop( 0, 4 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( fixture.drop( 0, 0 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( fixture.drop( -1, 1 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.equip( 9 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.equip( 2 ) == sw::InventoryCommandResult::EmptySlot );
    SW_EXPECT_TRUE( fixture.use( -1 ) == sw::InventoryCommandResult::InvalidSlot );
    SW_EXPECT_TRUE( fixture.use( 2 ) == sw::InventoryCommandResult::EmptySlot );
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

    SW_EXPECT_TRUE( fixture.drop( 0, 2 ) == sw::InventoryCommandResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listDropped.size() );
    SW_EXPECT_EQUAL( 2, fixture._listDropped[0]._count );
    SW_EXPECT_EQUAL( 3, fixture._bag.getItemCount( kPotion ) );

    SW_EXPECT_TRUE( fixture.equip( 0, "MainHand" ) == sw::InventoryCommandResult::Refused ); // 포션은 무기 칸에 못 낀다
    SW_EXPECT_TRUE( fixture.equip( 1, "Tail" ) == sw::InventoryCommandResult::InvalidSlot ); // 없는 장비 칸
    SW_EXPECT_TRUE( fixture.equip( 1 ) == sw::InventoryCommandResult::Ok );                  // 받는 칸을 고른다
    const sw::InventorySlot* pWorn = fixture._equipment.findEquipped( sw::hashed_string( "MainHand" ) );
    SW_REQUIRE_TRUE( pWorn != nullptr );
    SW_EXPECT_TRUE( pWorn->_itemID == kSword );
    sw::StatBlock stats;
    fixture._equipment.computeStats( stats );
    SW_EXPECT_EQUAL( 12.0f, stats.getValue( sw::hashed_string( "attack" ) ) );
    SW_EXPECT_EQUAL( 0, fixture._bag.getItemCount( kSword ) );

    SW_EXPECT_TRUE( fixture.unequip( "MainHand" ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture._bag.getItemCount( kSword ) );
    SW_EXPECT_TRUE( fixture.unequip( "MainHand" ) == sw::InventoryCommandResult::EmptySlot );
    SW_EXPECT_TRUE( fixture.unequip( "Tail" ) == sw::InventoryCommandResult::InvalidSlot );

    SW_EXPECT_TRUE( fixture.use( 0 ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 2, fixture._bag.getItemCount( kPotion ) );
    const sw::optional<int32> stoneSlot = fixture._bag.findFirstSlot( sw::hashed_string( "stone" ) );
    SW_REQUIRE_TRUE( stoneSlot.has_value() );
    SW_EXPECT_TRUE( fixture.use( stoneSlot.value() ) == sw::InventoryCommandResult::NotUsable );
}

/** @brief [InventoryCommandTest] 주기는 모르는 아이템 · 0 이하 수량 · 자리 없음을 거절하고, 받으면 가방에 넣는다 */
SW_TEST_CASE( InventoryCommandTest, GiveChecksTheBag )
{
    BagFixture fixture;
    SW_EXPECT_TRUE( sw::InventoryCommand::giveItem( fixture._bag, sw::hashed_string( "ghost" ), 1 ) == sw::InventoryCommandResult::Refused );
    SW_EXPECT_TRUE( sw::InventoryCommand::giveItem( fixture._bag, kPotion, 0 ) == sw::InventoryCommandResult::InvalidCount );
    SW_EXPECT_TRUE( sw::InventoryCommand::giveItem( fixture._bag, kPotion, 3 ) == sw::InventoryCommandResult::Ok );
    SW_EXPECT_EQUAL( 3, fixture._bag.getItemCount( kPotion ) );
    SW_EXPECT_TRUE( sw::InventoryCommand::giveItem( fixture._bag, kPotion, 41 ) == sw::InventoryCommandResult::NoRoom ); // 네 칸 × 겹침 10 을 넘는다
    SW_EXPECT_EQUAL( 3, fixture._bag.getItemCount( kPotion ) );
}

/**
 * @brief [InventoryCommandTest] 저장된 차림을 놓을 때 칸 차례와 상관없이 조건이 맞고, 낀 채 숨김인 것은 숨김으로 남고, 낄 수 없는 것은 가방이 차도 잃지 않는다
 */
SW_TEST_CASE( InventoryCommandTest, RestoredWornItemsDoNotDependOnSlotOrderAndAreNeverLost )
{
    (void)sw::test::TestRunner::declareTestTag( "InventoryCommandTest.Plate" );
    (void)sw::test::TestRunner::declareTestTag( "InventoryCommandTest.Missing" ); // 선언했지만 어느 아이템도 갖지 않은 태그다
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
    SW_REQUIRE_TRUE( sw::DataDocumentUtil::parseData( doc, R"(<EquipmentSetCatalog><Set id="Knight"><Piece slot="Head" items="helm"/></Set></EquipmentSetCatalog>)", "InventoryCommandTest" ) );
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
    (void)sw::test::TestRunner::declareTestTag( "InventoryCommandTest.Royal" );
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="crown" category="Armor" slot="Head" maxStack="1"><Requires characterTag="InventoryCommandTest.Royal"/></Item>
  <Item id="belt" category="Armor" slot="Waist" maxStack="1" breakPolicy="KeepHidden"><Requires bodyShape="Slim,Average"/></Item>
</ItemCatalog>)",
                                                 "InventoryCommandTest" ) );
    sw::EquipmentCharacterContext character;
    character._tags.addTag( sw::test::TestRunner::declareTestTag( "InventoryCommandTest.Royal" ) );
    character._bodyShape = sw::hashed_string( "Slim" );
    sw::Equipment     equipment{ items, "Head,Waist", nullptr, &character };
    sw::Inventory     bag{ items, 0 };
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

/** @brief [InventoryCommandTest] 몸이 받지 못하는 아이템은 까닭(`BodyUnsupported`)과 함께 거절하고, 낀 뒤에 몸이 바뀌면 깨진 조건처럼 벗긴다 */
SW_TEST_CASE( InventoryCommandTest, BodyThatCannotWearTheItemRefusesIt )
{
    sw::ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="tail_ring" category="Armor" slot="Waist" maxStack="1"/></ItemCatalog>)", "InventoryCommandTest" ) );
    bool                          bHasTail = false;
    sw::EquipmentCharacterContext character;
    character._canBodyWear = SW_DELEGATE_LAMBDA( sw::Delegate<bool( const sw::hashed_string& )>, [&bHasTail]( const sw::hashed_string& itemID )
    { return bHasTail || itemID != sw::hashed_string( "tail_ring" ); } );
    sw::Equipment     equipment{ items, "Waist", nullptr, &character };
    sw::Inventory     bag{ items, 0 };
    sw::InventorySlot item;
    item._count  = 1;
    item._itemID = sw::hashed_string( "tail_ring" );
    sw::vector<sw::InventorySlot> listRemoved;
    SW_EXPECT_TRUE( equipment.equip( sw::hashed_string( "Waist" ), item, listRemoved ) == sw::EquipResult::BodyUnsupported );
    SW_EXPECT_NULL( equipment.findEquipped( sw::hashed_string( "Waist" ) ) );

    bHasTail = true;
    SW_REQUIRE_TRUE( equipment.equip( sw::hashed_string( "Waist" ), item, listRemoved ) == sw::EquipResult::Ok );
    bHasTail = false;
    equipment.settleCharacterChange( bag );
    SW_EXPECT_NULL( equipment.findEquipped( sw::hashed_string( "Waist" ) ) );
    SW_EXPECT_EQUAL( size_t( 1 ), bag.getOverflow().size() );
}

/**
 * @brief [InventoryCommandTest] 시작 전에 받은 상태는 다시 떠도 그대로다 — 불러온 직후의 저장이 장비를 기본값으로 덮지 않는다
 */
SW_TEST_CASE( InventoryCommandTest, StateHeldBeforePlaySurvivesAnotherCapture )
{
    sw::GameObject                  characterOwner;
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
        sw::GameObject                  characterOwner;
        sw::CharacterEquipmentComponent character{ characterOwner };
        reference = sw::WeakRef<sw::CharacterEquipmentComponent>{ character };
        SW_EXPECT_TRUE( reference.get() == &character );
    }
    SW_EXPECT_NULL( reference.get() );
}

SW_TEST_FILE_END()
