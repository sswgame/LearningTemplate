#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/GridInventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestTags.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/GridInventoryTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

namespace sw
{
    /** @brief 읽기 함수 없이 이름만 올린 조각 — '선언했지만 키트가 올라오지 않은' 조각(원문으로 맡는다)을 재현한다. 운영 선언 표에는 테스트 이름을 두지 않는다. */
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, testUnloadedKit, "TestUnloadedKitFragment", nullptr );
} // namespace sw

SW_TEST_FILE_BEGIN( TestInventory )
using namespace sw;

namespace
{
    /** @struct ShopManagerTestAccess @brief `ShopManager` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShopManagerTestAccess
    {
        static constexpr const utf8* kComputeSellTotal = "computeSellTotal";

        static int64 computeSellTotal( const ShopManager& self, const hashed_string& shopID, const hashed_string& itemID, int32 count ) { return test::ReflectedMethod<int64( const hashed_string&, const hashed_string&, int32 )>::call( self, kComputeSellTotal, shopID, itemID, count ); }
    };
} // namespace

// InventoryTest — 넣기(겹침 · 무게 한도), 빼기(모두 있을 때만), 상태 저장 왕복. 카탈로그는 글로 준다(nogpu).

namespace
{
    constexpr const utf8* kCatalogXML = R"(<ItemCatalog>
  <Item id="arrow" category="Ammo" maxStack="20" weight="0.1"/>
  <Item id="sword" category="Weapon" slot="MainHand" maxStack="1" weight="3" durability="100"/>
  <Item id="stone" category="Material" maxStack="10" weight="2"/>
</ItemCatalog>)";

    void registerCatalog( sw::ItemCatalog& outCatalog )
    {
        SW_REQUIRE_TRUE( outCatalog.loadFromDetachedText( kCatalogXML, "InventoryTest" ) );
    }

    const sw::hashed_string kArrow{ "arrow" };
    const sw::hashed_string kSword{ "sword" };
    const sw::hashed_string kStone{ "stone" };
} // namespace

/**
 * @brief [InventoryTest] `uniqueEquip` 값이 같은 장비는 하나만 낀다
 */
SW_TEST_CASE( InventoryTest, AllowsOnePerUniqueEquipGroup )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="exotic_blade" slot="MainHand" uniqueEquip="exoticWeapon"/>
  <Item id="exotic_bow" slot="OffHand" uniqueEquip="exoticWeapon"/>
  <Item id="exotic_helm" slot="Head" uniqueEquip="exoticArmor"/>
</ItemCatalog>)", "InventoryTest" ) );
    sw::Equipment equipment{ catalog, "Head,MainHand,OffHand", nullptr, nullptr };
    sw::Inventory inventory{ catalog, 3 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( sw::hashed_string( "exotic_blade" ), 1 ) );
    SW_REQUIRE_EQUAL( 1, inventory.addItem( sw::hashed_string( "exotic_bow" ), 1 ) );
    SW_REQUIRE_EQUAL( 1, inventory.addItem( sw::hashed_string( "exotic_helm" ), 1 ) );

    SW_EXPECT_TRUE( equipment.equipFromInventory( inventory, 0 ) == sw::EquipResult::Ok );
    SW_EXPECT_TRUE( equipment.equipFromInventory( inventory, 1 ) == sw::EquipResult::Excluded );
    SW_EXPECT_TRUE( equipment.equipFromInventory( inventory, 2 ) == sw::EquipResult::Ok );
}

/**
 * @brief [InventoryTest] 같은 아이템이 든 슬롯을 먼저 채우고, 넘치는 만큼 빈 슬롯으로 간다. 슬롯이 모자라면 넣은 수만 돌려준다
 */
SW_TEST_CASE( InventoryTest, FillsMatchingStacksFirst )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 3 };

    SW_EXPECT_EQUAL( 15, inventory.addItem( kArrow, 15 ) );
    SW_EXPECT_EQUAL( 1, inventory.addItem( kSword, 1 ) );
    SW_EXPECT_EQUAL( 10, inventory.addItem( kArrow, 10 ) ); // 첫 슬롯을 20 으로 채우고 5 는 마지막 빈 슬롯으로
    SW_EXPECT_EQUAL( 20, inventory.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 5, inventory.getSlot( 2 )._count );
    SW_EXPECT_EQUAL( 0, inventory.countEmptySlots() );

    SW_EXPECT_EQUAL( 15, inventory.addItem( kArrow, 40 ) ); // 화살 칸 둘의 남은 자리(0 + 15)만
    SW_EXPECT_EQUAL( 40, inventory.getItemCount( kArrow ) );
    SW_EXPECT_FALSE( inventory.hasRoomFor( kStone, 1 ) );
}

/**
 * @brief [InventoryTest] 바깥 되돌림을 받은 `addStacks` 는 사본을 따로 뜨지 않는다 — 실패하면 앞 조각이 든 채이고, 바깥 되돌림이 확정 없이 끝나면 가방이 처음으로 돌아간다
 * @details 제작 · 되사기 · 분해 · 장비 바꾸기가 이 길을 쓴다. 결함이면 실패한 거래가 반쯤 넣은 결과를 남기거나, 확정한 거래가 되돌아간다.
 */
SW_TEST_CASE( InventoryTest, AddStacksUnderAnOuterRollbackIsUndoneByIt )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 2 };
    SW_REQUIRE_EQUAL( 20, inventory.addItem( kArrow, 20 ) ); // 화살 칸은 가득 찼고 빈 칸은 하나다
    sw::InventorySlot stone;
    stone._itemID = kStone;
    stone._count  = 1;
    sw::InventorySlot arrow;
    arrow._itemID = kArrow;
    arrow._count  = 1;
    sw::vector<sw::InventorySlot> listStack;
    listStack.push_back( stone );
    listStack.push_back( arrow );
    {
        sw::ScopedRollback<sw::Inventory> rollback{ inventory };
        SW_EXPECT_FALSE( inventory.addStacks( listStack, rollback ) );
        SW_EXPECT_EQUAL( 1, inventory.getItemCount( kStone ) ); // 앞 조각은 들어가 있다 — 되돌림은 바깥 몫이다
    }
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kStone ) );
    SW_EXPECT_EQUAL( 20, inventory.getItemCount( kArrow ) );

    listStack.pop_back();
    {
        sw::ScopedRollback<sw::Inventory> rollback{ inventory };
        SW_EXPECT_TRUE( inventory.addStacks( listStack, rollback ) );
        rollback.commit();
    }
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kStone ) );
    listStack.push_back( arrow );
    SW_EXPECT_FALSE( inventory.addStacks( listStack ) ); // 바깥 되돌림이 없는 길은 스스로 되돌린다
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kStone ) );
}

/**
 * @brief [InventoryTest] 무게 한도를 넘는 만큼은 들어가지 않는다
 */
SW_TEST_CASE( InventoryTest, StopsAtTheWeightLimit )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 10, 7.0f };

    SW_EXPECT_EQUAL( 3, inventory.addItem( kStone, 5 ) ); // 2 × 3 = 6, 넷째는 8 이라 넘는다
    SW_EXPECT_TRUE( inventory.computeWeight() <= inventory.getMaxWeight() );
    SW_EXPECT_LOG( "Inventory.NegativeLimit" );
    SW_EXPECT_FALSE( inventory.setMaxWeight( -1.0f ) );
}

/**
 * @brief [InventoryTest] 빼기는 모두 있을 때만 한다 — 제작 · 거래가 반쯤 끝난 상태로 남지 않는다
 */
SW_TEST_CASE( InventoryTest, RemovesAllOrNothing )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 4 };
    SW_REQUIRE_EQUAL( 25, inventory.addItem( kArrow, 25 ) );

    const uint32 revision = inventory.getRevision();
    SW_EXPECT_FALSE( inventory.consumeItem( kArrow, 26 ) );
    SW_EXPECT_EQUAL( 25, inventory.getItemCount( kArrow ) );
    SW_EXPECT_EQUAL( revision, inventory.getRevision() );

    SW_EXPECT_TRUE( inventory.consumeItem( kArrow, 22 ) );
    SW_EXPECT_EQUAL( 3, inventory.getItemCount( kArrow ) );
    SW_EXPECT_TRUE( inventory.getRevision() != revision );
}

/**
 * @brief [InventoryTest] 가방을 새로 만들어 앞 개정 번호를 잇으면 번호가 거꾸로 가지 않는다(번호로 갱신을 판정하는 화면이 앞에 본 값과 같은 번호를 만나지 않는다)
 */
SW_TEST_CASE( InventoryTest, ContinuedRevisionNeverGoesBack )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory first{ catalog, 4 };
    SW_REQUIRE_EQUAL( 5, first.addItem( kArrow, 5 ) );
    const uint32 shown = first.getRevision();

    sw::Inventory restarted{ catalog, 4 };
    SW_EXPECT_TRUE( restarted.getRevision() <= shown ); // 이음 없이는 1 로 돌아가 앞 값과 같아질 수 있다
    restarted.continueRevisionAfter( shown );
    SW_EXPECT_TRUE( restarted.getRevision() > shown );
    SW_REQUIRE_EQUAL( 5, restarted.addItem( kArrow, 5 ) );
    SW_EXPECT_TRUE( restarted.getRevision() > shown );
}

/** @brief [InventoryTest] 빈 칸 하나가 쓰는 바이트가 `kSlotStateMinBytes` 다 — 칸을 더하고 상수를 두면 읽을 때 담은 개수를 거르는 하한과, 이 수로 바이트를 가르는 쪽이 어긋난다 */
SW_TEST_CASE( InventoryTest, EmptySlotWritesTheMinimumBytes )
{
    sw::Archive       bytes;
    sw::StateIO       io( bytes );
    sw::InventorySlot empty;
    sw::Inventory::serializeSlot( io, empty );
    SW_EXPECT_EQUAL( static_cast<size_t>( sw::Inventory::kSlotStateMinBytes ), static_cast<size_t>( bytes.getSize() ) );
}

/**
 * @brief [InventoryTest] 칸의 낱값은 목록(`SW_INVENTORY_SLOT_VALUE_LIST`)의 것이 모두 상태에 실리고 같음 판정에 든다 — 값을 더할 때 고치는 곳이 그 목록 한 줄이다
 * @details 앞에는 선언 · `isSameContent` · `serializeSlot` · `kSlotStateMinBytes` 네 곳을 따로 고쳤고, 하나를 빠뜨리면 그 값만 다른 칸이 같은 칸이 되거나 세이브에서 사라졌다.
 */
SW_TEST_CASE( InventoryTest, EverySlotValueIsCarriedAndCompared )
{
    sw::InventorySlot full;
    full._itemID           = kSword;
    full._count            = 1;
    full._quality          = 2;
    full._durability       = 3.5f;
    full._damage           = 0.25f;
    full._enhanceLevel     = 4;
    full._enhanceFailCount = 5;
    full._instanceID       = 77;

    sw::Archive written;
    sw::StateIO writing( written );
    sw::Inventory::serializeSlot( writing, full );
    sw::Archive       reading( written.getData(), written.getSize() );
    sw::StateIO       io( reading );
    sw::InventorySlot restored;
    sw::Inventory::serializeSlot( io, restored );
    SW_EXPECT_TRUE( io.isOk() );
    SW_EXPECT_TRUE( restored.isSameContent( full ) );

    // 낱값 하나만 초기값으로 돌려도 다른 칸이다. 위의 값은 모두 초기값이 아니다.
#define SW_TEST_SLOT_VALUE_DIFFERS( type, name, initial, stateBytes ) \
    {                                                                 \
        sw::InventorySlot changed = full;                             \
        changed.name              = decltype( changed.name ) initial; \
        SW_EXPECT_FALSE( changed.isSameContent( full ) );             \
    }
    SW_INVENTORY_SLOT_VALUE_LIST( SW_TEST_SLOT_VALUE_DIFFERS )
#undef SW_TEST_SLOT_VALUE_DIFFERS
}

/**
 * @brief [InventoryTest] 상태를 쓰고 같은 크기의 인벤토리에 읽으면 슬롯이 같다. 슬롯 수가 줄어도 빈 슬롯에 들어가면 그대로 읽힌다
 */
SW_TEST_CASE( InventoryTest, StateRoundTrips )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory original{ catalog, 3, 50.0f };
    SW_REQUIRE_EQUAL( 12, original.addItem( kArrow, 12 ) );
    SW_REQUIRE_EQUAL( 1, original.addItem( kSword, 1 ) );
    SW_EXPECT_FALSE( original.reduceSlotDurability( original.findFirstSlot( kSword ).value(), 30.0f ) ); // 깎였지만 부서지지 않았다(70 남음)

    sw::Archive written;
    original.writeState( written );

    sw::Inventory restored{ catalog, 3 };
    sw::Archive   reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( original.getMaxWeight(), restored.getMaxWeight() );
    for ( int32 slot = 0; slot < original.getSlotCount(); ++slot )
    {
        SW_EXPECT_EQUAL( original.getSlot( slot )._itemID, restored.getSlot( slot )._itemID );
        SW_EXPECT_EQUAL( original.getSlot( slot )._count, restored.getSlot( slot )._count );
        SW_EXPECT_EQUAL( original.getSlot( slot )._durability, restored.getSlot( slot )._durability );
    }

    sw::Inventory smaller{ catalog, 2 };
    sw::Archive   again( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( smaller.readState( again ) ); // 셋째 슬롯이 비어 있어 둘에 다 든다
    SW_EXPECT_EQUAL( 12, smaller.getItemCount( kArrow ) );
    SW_EXPECT_EQUAL( 1, smaller.getItemCount( kSword ) );
    SW_EXPECT_TRUE( smaller.getOverflow().empty() );

    // 서버 개체 id 는 세이브를 지나도 남는다 — 빠지면 불러온 장비가 로컬 것이 되어 원장 개체가 둘로 늘어난다
    const int32       swordSlot = original.findFirstSlot( kSword ).value();
    sw::InventorySlot issued    = original.getSlot( swordSlot );
    issued._instanceID          = 0xab;
    SW_REQUIRE_TRUE( original.setSlotInstance( swordSlot, issued ) );
    sw::Archive saved;
    original.writeState( saved );
    sw::Inventory loaded{ catalog, 3 };
    sw::Archive   loading( saved.getData(), saved.getSize() );
    SW_REQUIRE_TRUE( loaded.readState( loading ) );
    SW_EXPECT_EQUAL( uint64( 0xab ), loaded.getSlot( swordSlot )._instanceID );
}

/**
 * @brief [InventoryTest] 슬롯 10 개 세이브를 설정 8 개 인벤토리로 읽으면 2 개가 넘침 목록으로 가고 잃은 아이템은 없다(감사 A-6).
 *        넘침 목록은 세이브에 실리고, 자리가 나면 돌려받고, UI 가 꺼내 갈 수 있다
 */
SW_TEST_CASE( InventoryTest, ShrunkSlotCountMovesExtraItemsToOverflow )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory original{ catalog, 10 };
    SW_REQUIRE_EQUAL( 10, original.addItem( kSword, 10 ) ); // 겹치지 않는 칼 열 자루가 슬롯 열을 채운다
    sw::Archive written;
    original.writeState( written );

    sw::Inventory smaller{ catalog, 8 };
    sw::Archive   reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( smaller.readState( reading ) );
    SW_EXPECT_EQUAL( 8, smaller.getItemCount( kSword ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, smaller.getOverflow().size() );
    int32 overflowCount = 0;
    for ( const sw::InventorySlot& stack : smaller.getOverflow() )
    {
        overflowCount += stack._count;
    }
    SW_EXPECT_EQUAL( 10, smaller.getItemCount( kSword ) + overflowCount ); // 잃은 아이템 0

    // 넘침 목록도 세이브에 실린다
    sw::Archive rewritten;
    smaller.writeState( rewritten );
    sw::Inventory reloaded{ catalog, 8 };
    sw::Archive   rereading( rewritten.getData(), rewritten.getSize() );
    SW_REQUIRE_TRUE( reloaded.readState( rereading ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, reloaded.getOverflow().size() );

    // 자리가 나면 돌려받고, 남은 것은 UI 가 꺼낸다
    SW_REQUIRE_TRUE( reloaded.consumeItem( kSword, 1 ) );
    SW_EXPECT_EQUAL( 1, reloaded.moveOverflowToSlots() );
    SW_EXPECT_EQUAL( 8, reloaded.getItemCount( kSword ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, reloaded.getOverflow().size() );
    const sw::InventorySlot taken = reloaded.takeOverflow( 0 );
    SW_EXPECT_EQUAL( kSword, taken._itemID );
    SW_EXPECT_TRUE( reloaded.getOverflow().empty() );
}

/**
 * @brief [InventoryTest] 꾸민 아이템(인스턴스 상태)은 같은 id 의 칸과 겹치지 않는다. 넣기 · 옮기기 · 정렬 · 자리 판정 모두 같고, 여러 개인 꾸민 묶음은 개수를 잃지 않는다
 * @details 결함: `addItem` 이 꾸민 칸에 평범한 화살을 쌓아 꾸미기를 퍼뜨렸고, `moveSlot` · `sortSlots` 가 꾸민 칸을 평범한 칸에 합쳐 꾸미기를 잃었다.
 *          `addStack` 은 꾸민 묶음을 1 개로 줄이고 true 를 돌려 나머지가 사라졌다.
 */
SW_TEST_CASE( InventoryTest, CustomizedItemNeverStacksWithPlainOnes )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::CustomizationValueSet dye;
    dye.setColor( sw::hashed_string( "Primary" ), sw::float4{ 0.9f, 0.1f, 0.1f, 1.0f } );
    dye.setSchemaVersion( 1 );
    sw::InventorySlot dyedArrow;
    dyedArrow._itemID = kArrow;
    dyedArrow._count  = 1;
    SW_REQUIRE_TRUE( dyedArrow.setCustomization( dye ) );

    sw::Inventory inventory{ catalog, 3 };
    SW_REQUIRE_EQUAL( 20, inventory.addItem( kArrow, 20 ) ); // 0 번 칸이 가득
    SW_REQUIRE_TRUE( inventory.addStack( dyedArrow ) );      // 1 번 칸
    SW_EXPECT_FALSE( inventory.hasRoomFor( kArrow, 21 ) );   // 꾸민 칸의 남은 자리(19)는 세지 않는다. 빈 2 번 칸(20)만
    SW_EXPECT_TRUE( inventory.hasRoomFor( kArrow, 20 ) );
    SW_EXPECT_EQUAL( 3, inventory.addItem( kArrow, 3 ) );
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 1 )._count );
    SW_EXPECT_EQUAL( 3, inventory.getSlot( 2 )._count );
    SW_EXPECT_TRUE( inventory.getSlot( 2 ).hasInstanceState() == false );

    SW_EXPECT_TRUE( inventory.moveSlot( 1, 2 ) ); // 합치지 않고 자리만 바꾼다
    SW_EXPECT_EQUAL( 3, inventory.getSlot( 1 )._count );
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 2 )._count );
    SW_EXPECT_TRUE( inventory.getSlot( 2 ).hasInstanceState() );

    inventory.sortSlots();
    int32 dyedCount = 0;
    for ( int32 slot = 0; slot < inventory.getSlotCount(); ++slot )
    {
        dyedCount += inventory.getSlot( slot ).hasInstanceState() ? inventory.getSlot( slot )._count : 0;
    }
    SW_EXPECT_EQUAL( 1, dyedCount );
    SW_EXPECT_EQUAL( 24, inventory.getItemCount( kArrow ) );

    sw::Inventory other{ catalog, 2 };
    dyedArrow._count = 3;
    SW_EXPECT_TRUE( other.addStack( dyedArrow ) );
    SW_EXPECT_EQUAL( 3, other.getItemCount( kArrow ) );
    SW_EXPECT_TRUE( other.getSlot( 0 ).hasInstanceState() );
    dyedArrow._count = 25; // 빈 칸 하나(20)에 다 들지 않는다 — 넣지 않는다
    SW_EXPECT_FALSE( other.addStack( dyedArrow ) );
    SW_EXPECT_EQUAL( 3, other.getItemCount( kArrow ) );
}

/**
 * @brief [InventoryTest] `tryAddItem` 은 모두 들어갈 때만 넣는다 — 자리가 모자라면 일부도 넣지 않고 가방은 그대로다
 * @details 변이: 자리 판정을 빼면 `addItem` 처럼 남은 5 개만 들어가 개수 단언이 진다.
 */
SW_TEST_CASE( InventoryTest, TryAddItemAddsAllOrNothing )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 1 }; // 한 칸 — 화살은 20 개까지 쌓인다
    SW_EXPECT_TRUE( inventory.tryAddItem( kArrow, 15 ) );
    SW_EXPECT_FALSE( inventory.tryAddItem( kArrow, 6 ) );
    SW_EXPECT_EQUAL( 15, inventory.getItemCount( kArrow ) );
    SW_EXPECT_TRUE( inventory.tryAddItem( kArrow, 5 ) );
    SW_EXPECT_EQUAL( 20, inventory.getItemCount( kArrow ) );
}

/**
 * @brief [InventoryTest] 품질이 다른 묶음은 같은 id 여도 겹치지 않는다. 넣기 · 자리 판정 · 옮기기 · 정렬 · 넣기 되돌리기가 같은 겹침 규칙을 본다
 * @details 변이: `InventorySlot::isStackOf` 의 품질 비교를 지우면 품질 2 화살이 보통 화살 칸에 쌓여 둘째 칸 단언부터 진다.
 */
SW_TEST_CASE( InventoryTest, DifferentQualityNeverStacks )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 3 };
    SW_REQUIRE_EQUAL( 5, inventory.addItem( kArrow, 5 ) );    // 0 번 칸: 보통
    SW_REQUIRE_EQUAL( 4, inventory.addItem( kArrow, 4, 2 ) ); // 1 번 칸: 품질 2
    SW_EXPECT_EQUAL( 5, inventory.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 4, inventory.getSlot( 1 )._count );
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 1 )._quality );
    SW_EXPECT_EQUAL( 3, inventory.addItem( kArrow, 3, 2 ) ); // 같은 품질은 그 칸에 쌓인다
    SW_EXPECT_EQUAL( 7, inventory.getSlot( 1 )._count );
    SW_EXPECT_EQUAL( 12, inventory.getItemCount( kArrow ) ); // 개수는 품질을 가리지 않고 센다
    SW_EXPECT_EQUAL( 0, inventory.addItem( kArrow, 1, -1 ) ); // 음수 품질은 넣지 않는다

    SW_EXPECT_TRUE( inventory.hasRoomFor( kArrow, 33, 2 ) );  // 품질 2 칸의 남은 13 + 빈 칸 20
    SW_EXPECT_FALSE( inventory.hasRoomFor( kArrow, 34, 2 ) ); // 보통 칸의 남은 자리는 세지 않는다
    SW_EXPECT_FALSE( inventory.hasRoomFor( kArrow, 21, 1 ) ); // 아직 없는 품질은 빈 칸뿐이다

    SW_EXPECT_TRUE( inventory.moveSlot( 1, 0 ) ); // 합치지 않고 자리만 바꾼다
    SW_EXPECT_EQUAL( 7, inventory.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 0 )._quality );
    SW_EXPECT_EQUAL( 5, inventory.getSlot( 1 )._count );

    SW_REQUIRE_TRUE( inventory.splitSlot( 0, 3 ).has_value() ); // 빈 2 번 칸으로 품질째 갈린다
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 2 )._quality );
    inventory.sortSlots(); // 품질 2 끼리만 다시 합친다
    SW_EXPECT_EQUAL( 7, inventory.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 0 )._quality );
    SW_EXPECT_EQUAL( 5, inventory.getSlot( 1 )._count );
    SW_EXPECT_EQUAL( 0, inventory.getSlot( 1 )._quality );
    SW_EXPECT_TRUE( inventory.getSlot( 2 ).isEmpty() );

    sw::InventorySlot fine;
    fine._itemID  = kArrow;
    fine._count   = 2;
    fine._quality = 1;
    SW_REQUIRE_TRUE( inventory.addStack( fine ) ); // 품질 1 은 빈 2 번 칸으로
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 2 )._count );
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 2 )._quality );
    fine._count = 3;
    SW_EXPECT_FALSE( inventory.removeStack( fine ) ); // 품질 1 은 둘뿐이다 — 다른 품질에서 채워 빼지 않는다
    SW_EXPECT_EQUAL( 14, inventory.getItemCount( kArrow ) );
    fine._count = 2;
    SW_EXPECT_TRUE( inventory.removeStack( fine ) );
    SW_EXPECT_TRUE( inventory.getSlot( 2 ).isEmpty() );
    SW_EXPECT_EQUAL( 12, inventory.getItemCount( kArrow ) );
}

/**
 * @brief [InventoryTest] `countRemovable` 은 `removeStack` 이 덜어 낼 수 있는 수다 — 겹치는 조각은 같은 품질의 칸만, 닳는 아이템은 새것만 센다
 * @details 변이: `countRemovable` 이 id 만 견주면 품질 2 화살과 닳은 칼까지 세어 첫 단언부터 지고, 그 수로 부른 `removeStack` 은 아무것도 빼지 못한다.
 */
SW_TEST_CASE( InventoryTest, CountRemovableIsWhatRemoveStackTakes )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 4 };
    SW_REQUIRE_EQUAL( 5, inventory.addItem( kArrow, 5 ) );    // 0 번 칸: 보통 화살
    SW_REQUIRE_EQUAL( 4, inventory.addItem( kArrow, 4, 2 ) ); // 1 번 칸: 품질 2 화살
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kSword, 2 ) );    // 2 · 3 번 칸: 새 칼
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 3, 10.0f ) ); // 3 번 칸의 칼은 닳았다(부서지지는 않는다)

    sw::InventorySlot arrow;
    arrow._itemID = kArrow;
    arrow._count  = 1;
    SW_EXPECT_EQUAL( 5, inventory.countRemovable( arrow ) );
    arrow._quality = 2;
    SW_EXPECT_EQUAL( 4, inventory.countRemovable( arrow ) );
    arrow._count = 5;
    SW_EXPECT_FALSE( inventory.removeStack( arrow ) ); // 센 수(4)보다 많다
    arrow._count = 4;
    SW_EXPECT_TRUE( inventory.removeStack( arrow ) );
    SW_EXPECT_EQUAL( 5, inventory.getItemCount( kArrow ) );

    sw::InventorySlot sword;
    sword._itemID = kSword;
    sword._count  = 2;
    SW_EXPECT_EQUAL( 1, inventory.countRemovable( sword ) ); // 조각의 수는 보지 않는다 — 새 칼은 하나다
    SW_EXPECT_FALSE( inventory.removeStack( sword ) );
    sword._count = 1;
    SW_EXPECT_TRUE( inventory.removeStack( sword ) );
    SW_EXPECT_TRUE( inventory.getSlot( 2 ).isEmpty() );
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 3 )._count ); // 닳은 칼은 남는다
}

/**
 * @brief [InventoryTest] `findBestSlot` 은 점수가 가장 높은 칸을 고르고, 점수가 같으면 품질이 낮은 칸, 품질도 같으면 뒤쪽 칸이다
 * @details 변이: 점수가 같을 때 품질을 견주지 않으면 뒤쪽의 품질 2 칸이 나와 첫 단언이 지고, 점수를 보지 않고 품질만 낮추면 보통 칸이 나와 같은 단언이 진다.
 */
SW_TEST_CASE( InventoryTest, BestSlotIsTheCheapestAmongTheTopScores )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 5 };
    SW_REQUIRE_EQUAL( 21, inventory.addItem( kArrow, 21 ) );  // 0 · 1 번 칸: 보통(한 칸에 스무 개까지)
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kArrow, 1, 1 ) ); // 2 번 칸: 품질 1
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kArrow, 1, 2 ) ); // 3 번 칸: 품질 2

    const sw::optional<int32> atLeastOne = inventory.findBestSlot( kArrow, []( int32 quality )
    { return quality >= 1 ? 10 : 8; } );
    SW_REQUIRE_TRUE( atLeastOne.has_value() );
    SW_EXPECT_EQUAL( 2, *atLeastOne ); // 품질 1 · 2 가 같은 점수 — 품질이 낮은 쪽
    const sw::optional<int32> anyQuality = inventory.findBestSlot( kArrow, []( int32 /*quality*/ )
    { return 0; } );
    SW_REQUIRE_TRUE( anyQuality.has_value() );
    SW_EXPECT_EQUAL( 1, *anyQuality ); // 품질을 읽지 않으면 보통 칸, 보통 칸끼리는 뒤쪽
    const sw::optional<int32> onlyBest = inventory.findBestSlot( kArrow, []( int32 quality )
    { return quality; } );
    SW_REQUIRE_TRUE( onlyBest.has_value() );
    SW_EXPECT_EQUAL( 3, *onlyBest );
    const sw::optional<int32> missing = inventory.findBestSlot( kStone, []( int32 /*quality*/ )
    { return 0; } );
    SW_EXPECT_FALSE( missing.has_value() ); // 가방에 없다
}

/**
 * @brief [InventoryTest] id 로 소비하면 품질이 낮은 칸부터(같은 품질은 뒤쪽 칸부터) 줄고, 조각으로 꺼내면 뒤쪽 칸부터 품질째 나온다
 * @details 변이: `takeMatching` 이 `TakeOrder::LowestQualityFirst` 를 보지 않으면 소비가 뒤쪽 칸(품질 1)부터 줄어 1 번 칸 단언이 진다.
 */
SW_TEST_CASE( InventoryTest, ConsumeSpendsTheLowestQualityFirst )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 3 };
    SW_REQUIRE_EQUAL( 4, inventory.addItem( kArrow, 4, 2 ) ); // 0 번 칸: 품질 2
    SW_REQUIRE_EQUAL( 3, inventory.addItem( kArrow, 3 ) );    // 1 번 칸: 보통
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kArrow, 2, 1 ) ); // 2 번 칸: 품질 1

    SW_REQUIRE_TRUE( inventory.consumeItem( kArrow, 4 ) ); // 보통 셋을 다 쓰고 품질 1 하나
    SW_EXPECT_EQUAL( 4, inventory.getSlot( 0 )._count );
    SW_EXPECT_TRUE( inventory.getSlot( 1 ).isEmpty() );
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 2 )._count );
    SW_EXPECT_FALSE( inventory.consumeItem( kArrow, 6 ) ); // 모자라면 아무것도 빼지 않는다
    SW_EXPECT_EQUAL( 5, inventory.getItemCount( kArrow ) );

    sw::vector<sw::InventorySlot> listTaken;
    SW_REQUIRE_TRUE( inventory.takeItem( kArrow, 2, listTaken ) ); // 뒤쪽 칸(품질 1)의 하나, 그다음 0 번 칸(품질 2)의 하나
    SW_REQUIRE_EQUAL( size_t( 2 ), listTaken.size() );
    SW_EXPECT_EQUAL( 1, listTaken[0]._quality );
    SW_EXPECT_EQUAL( 2, listTaken[1]._quality );
    SW_EXPECT_EQUAL( 3, inventory.getSlot( 0 )._count );
}

/**
 * @brief [InventoryTest] 결함: 동작이 실패해 돌려놓는 아이템이 뺀 칸이 아니라 앞쪽 빈 칸으로 갔다. 뺀 칸에 그대로 돌아오고 남은 묶음에는 하나가 더해진다
 * @details 변이: `consumeForAction` 이 `addStack` 으로 돌려놓으면 화살이 빈 0 번 칸으로 가 1 번 칸 단언이 진다.
 */
SW_TEST_CASE( InventoryTest, FailedActionReturnsTheItemToItsSlot )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 3 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kStone, 1 ) );    // 0 번 칸
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kArrow, 1, 2 ) ); // 1 번 칸: 품질 2 하나
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kArrow, 2 ) );    // 2 번 칸: 보통 둘
    SW_REQUIRE_FALSE( inventory.takeFromSlot( 0, 1 ).isEmpty() ); // 0 번 칸을 비운다

    const sw::Delegate<bool()> refuse = SW_DELEGATE_LAMBDA( sw::Delegate<bool()>, []()
    { return false; } );
    SW_EXPECT_FALSE( inventory.consumeForAction( kArrow, refuse ) ); // 2 번 칸에서 하나를 뺐다 되돌린다
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 2 )._count );
    SW_REQUIRE_FALSE( inventory.takeFromSlot( 2, 2 ).isEmpty() );
    SW_EXPECT_FALSE( inventory.consumeForAction( kArrow, refuse ) ); // 1 번 칸의 하나를 뺐다 되돌린다 — 비워진 칸이다
    SW_EXPECT_TRUE( inventory.getSlot( 0 ).isEmpty() );
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 1 )._count );
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 1 )._quality );
}

/**
 * @brief [InventoryTest] 묶음의 품질은 상태 바이트를 지나도 남고, 읽은 가방도 품질이 다른 칸과 겹치지 않는다
 * @details 세이브 · 복제 · 리플레이는 모두 `Inventory::serializeSlot` 하나를 탄다. 변이: `serializeSlot` 의 품질 줄을 지우면 읽은 칸의 품질이 0 이다.
 */
SW_TEST_CASE( InventoryTest, QualityStateRoundTrips )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory original{ catalog, 3 };
    SW_REQUIRE_EQUAL( 5, original.addItem( kArrow, 5 ) );
    SW_REQUIRE_EQUAL( 4, original.addItem( kArrow, 4, 2 ) );

    sw::Archive written;
    original.writeState( written );
    sw::Inventory restored{ catalog, 3 };
    sw::Archive   reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getSlot( 0 ).isSameContent( original.getSlot( 0 ) ) );
    SW_EXPECT_TRUE( restored.getSlot( 1 ).isSameContent( original.getSlot( 1 ) ) );
    SW_EXPECT_EQUAL( 2, restored.getSlot( 1 )._quality );

    SW_EXPECT_EQUAL( 1, restored.addItem( kArrow, 1, 2 ) );
    SW_EXPECT_EQUAL( 5, restored.getSlot( 0 )._count );
    SW_EXPECT_EQUAL( 5, restored.getSlot( 1 )._count );
}

/**
 * @brief [InventoryTest] id · 수만 적은 조각(개발 명령 Give · 씬의 픽업)으로 넣은 닳는 아이템은 `addItem` 처럼 최대 내구도로 들어간다. 닳은 조각은 그 내구도 그대로다
 */
SW_TEST_CASE( InventoryTest, FreshDurableStackStartsAtMaxDurability )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 2 };

    sw::InventorySlot fresh;
    fresh._itemID = kSword;
    fresh._count  = 1;
    SW_REQUIRE_TRUE( inventory.addStack( fresh ) );
    SW_EXPECT_NEAR( 100.0f, inventory.getSlot( 0 )._durability, 0.0001f );

    sw::InventorySlot worn = fresh;
    worn._durability       = 40.0f;
    SW_REQUIRE_TRUE( inventory.addStack( worn ) );
    SW_EXPECT_NEAR( 40.0f, inventory.getSlot( 1 )._durability, 0.0001f );
}

/**
 * @brief [InventoryTest] 서버가 가진 장비 개체는 내구도가 0 이 되어도 칸에 남고, 깎인 만큼만 개체별로 모아 한 번 넘긴다
 */
SW_TEST_CASE( InventoryTest, ServerInstanceWearIsCollectedAndNeverRemovesTheSlot )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::Inventory inventory{ catalog, 2 };

    sw::InventorySlot serverSword;
    serverSword._itemID     = kSword;
    serverSword._count      = 1;
    serverSword._durability = 10.0f;
    serverSword._instanceID = uint64( 0xab );
    SW_REQUIRE_TRUE( inventory.addStack( serverSword ) );
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kSword, 1 ) );

    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 0, 4.0f ) );
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 0, 9.0f ) ); // 남은 6 만 닳는다
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 0, 1.0f ) ); // 이미 0 이다
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 1, 5.0f ) ); // 로컬 아이템은 서버에 넘길 마모가 없다
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 0 )._count );
    SW_EXPECT_NEAR( 0.0f, inventory.getSlot( 0 )._durability, 0.0001f );

    const sw::vector<sw::Inventory::ServerWear> listWear = inventory.takeServerWear();
    SW_REQUIRE_EQUAL( size_t{ 1 }, listWear.size() );
    SW_EXPECT_EQUAL( uint64( 0xab ), listWear[0]._instanceID );
    SW_EXPECT_NEAR( 10.0f, listWear[0]._wear, 0.0001f );
    SW_EXPECT_TRUE( inventory.takeServerWear().empty() );
}

/**
 * @brief [CraftingTest] 닳은 장비가 재료인 작업을 대기열에 넣었다 취소하면 같은 내구도로 돌아온다(새것이 되지 않는다, 감사 G-3). 저장 · 복원한 대기열도 같다
 */
SW_TEST_CASE( CraftingTest, CancelReturnsWornInputWithSameDurability )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="Reforge" time="5"><In item="sword"/><In item="stone" count="2"/><Out item="arrow" count="5"/></Recipe>
    </RecipeCatalog>)",
                                                   "CraftingTest" ) );
    const sw::hashed_string kReforge{ "Reforge" };

    sw::Inventory inventory{ catalog, 4 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kSword, 1 ) );
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kStone, 2 ) );
    const int32 swordSlot = inventory.findFirstSlot( kSword ).value();
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( swordSlot, 60.0f ) ); // 40 남음

    sw::Crafter crafter{ recipes };
    crafter.learnRecipe( kReforge );
    SW_REQUIRE_TRUE( crafter.enqueue( kReforge, inventory, sw::hashed_string{}, 1 ) == sw::CraftResult::Ok );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kSword ) );

    // 저장 · 복원한 대기열도 꺼낸 재료의 개체 상태를 들고 있다
    sw::Archive written;
    crafter.writeState( written );
    sw::Crafter restored{ recipes };
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_REQUIRE_TRUE( restored.cancel( 0, inventory ) );
    const sw::optional<int32> returnedSlot = inventory.findFirstSlot( kSword );
    SW_REQUIRE_TRUE( returnedSlot.has_value() );
    SW_EXPECT_EQUAL( 40.0f, inventory.getSlot( returnedSlot.value() )._durability );
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( kStone ) );
}

/**
 * @brief [CraftingTest] 태그 재료는 품질 하한을 지킨 것 가운데 낮은 품질부터 쓰고, id 재료로 쓴 것을 태그 재료로 다시 세지 않는다. 취소는 꺼낸 그 아이템을 돌려준다
 */
SW_TEST_CASE( CraftingTest, TagInputTakesTheLowestQualityThatFits )
{
    (void)sw::test::TestRunner::declareTestTag( "Test.Produce.Egg" );
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="egg" maxStack="9" tags="Test.Produce.Egg"/><Item id="fine_egg" maxStack="9" tags="Test.Produce.Egg" quality="1"/>
        <Item id="best_egg" maxStack="9" tags="Test.Produce.Egg" quality="2"/><Item id="cake" maxStack="9"/>
    </ItemCatalog>)",
                                                   "CraftingTest" ) );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="Fine" time="5"><InTag tag="Test.Produce" minQuality="1"/><Out item="cake"/></Recipe>
        <Recipe id="Pair"><In item="egg"/><InTag tag="Test.Produce.Egg"/><Out item="cake"/></Recipe>
    </RecipeCatalog>)",
                                                   "CraftingTest" ) );
    const sw::hashed_string kFine{ "Fine" };
    const sw::hashed_string kPair{ "Pair" };
    const sw::hashed_string kEgg{ "egg" };
    const sw::hashed_string kFineEgg{ "fine_egg" };
    const sw::hashed_string kBestEgg{ "best_egg" };
    const sw::hashed_string kNoStation{};
    sw::Crafter             crafter{ recipes };

    sw::Inventory inventory{ catalog, 6 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kEgg, 1 ) );
    SW_EXPECT_TRUE( crafter.evaluate( kFine, inventory, kNoStation, 1 ) == sw::CraftResult::MissingInputs ); // 품질이 모자라다
    SW_EXPECT_TRUE( crafter.evaluate( kPair, inventory, kNoStation, 1 ) == sw::CraftResult::MissingInputs ); // 하나를 두 줄에 세지 않는다

    SW_REQUIRE_EQUAL( 1, inventory.addItem( kFineEgg, 1 ) );
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kBestEgg, 1 ) );
    SW_EXPECT_TRUE( crafter.evaluate( kFine, inventory, kNoStation, 1, 2 ) == sw::CraftResult::Ok );
    SW_EXPECT_TRUE( crafter.evaluate( kFine, inventory, kNoStation, 1, 3 ) == sw::CraftResult::MissingInputs );

    SW_REQUIRE_TRUE( crafter.enqueue( kFine, inventory, kNoStation, 1 ) == sw::CraftResult::Ok );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kEgg ) );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kFineEgg ) );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kBestEgg ) ); // 뒤쪽 칸이지만 더 좋은 것은 남긴다
    SW_REQUIRE_TRUE( crafter.cancel( 0, inventory ) );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kFineEgg ) );

    SW_REQUIRE_TRUE( crafter.craft( kPair, inventory, kNoStation, 1 ) == sw::CraftResult::Ok );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kEgg ) );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kFineEgg ) );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kBestEgg ) );
}

/**
 * @brief [CraftingTest] 수확마다 붙은 품질(칸의 품질)이 태그 재료의 품질 하한을 채운다. 같은 달걀도 하한을 채운 것 중 낮은 품질부터 쓰고, 취소는 꺼낸 품질 그대로 돌려준다
 * @details 변이: `RecipeCatalogInternal::matchesInput` 이 칸의 품질을 보지 않으면 품질을 붙여 거둔 뒤의 `evaluate` 가 `MissingInputs` 다.
 */
SW_TEST_CASE( CraftingTest, HarvestQualityOnTheStackMeetsTheTagInput )
{
    (void)sw::test::TestRunner::declareTestTag( "Test.Produce.Egg" );
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="egg" maxStack="9" tags="Test.Produce.Egg"/><Item id="cake" maxStack="9"/>
    </ItemCatalog>)",
                                                   "CraftingTest" ) );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="Fine" time="5"><InTag tag="Test.Produce" minQuality="1"/><Out item="cake"/></Recipe>
    </RecipeCatalog>)",
                                                   "CraftingTest" ) );
    const sw::hashed_string kFine{ "Fine" };
    const sw::hashed_string kEgg{ "egg" };
    const sw::hashed_string kNoStation{};
    sw::Crafter             crafter{ recipes };

    sw::Inventory inventory{ catalog, 4 };
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kEgg, 2 ) ); // 보통으로 거둔 둘 — 0 번 칸
    SW_EXPECT_TRUE( crafter.evaluate( kFine, inventory, kNoStation, 1 ) == sw::CraftResult::MissingInputs );
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kEgg, 1, 1 ) ); // 품질 1 로 거둔 하나 — 1 번 칸
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kEgg, 1, 2 ) ); // 품질 2 로 거둔 하나 — 2 번 칸
    SW_EXPECT_TRUE( crafter.evaluate( kFine, inventory, kNoStation, 1, 2 ) == sw::CraftResult::Ok );
    SW_EXPECT_TRUE( crafter.evaluate( kFine, inventory, kNoStation, 1, 3 ) == sw::CraftResult::MissingInputs ); // 보통 달걀은 세지 않는다

    SW_REQUIRE_TRUE( crafter.enqueue( kFine, inventory, kNoStation, 1 ) == sw::CraftResult::Ok );
    SW_EXPECT_TRUE( inventory.getSlot( 1 ).isEmpty() );    // 뒤쪽 칸이 아니라 낮은 품질 1 을 썼다
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 2 )._quality ); // 더 좋은 것은 남는다
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 0 )._count );
    SW_REQUIRE_TRUE( crafter.cancel( 0, inventory ) );
    SW_EXPECT_EQUAL( 1, inventory.getSlot( 1 )._quality ); // 꺼낸 품질 그대로 돌아오고 보통 칸에 섞이지 않는다
    SW_EXPECT_EQUAL( 2, inventory.getSlot( 0 )._count );
}

/**
 * @brief [CraftingTest] 한 아이템이 여러 재료 줄에 맞으면 다른 줄이 다음 횟수에 쓸 것을 남긴다. 태그 줄을 적은 순서는 상관없다
 * @details 결함: 태그 줄이 품질만 보고 egg 부터 먹어 둘째 횟수의 좁은 줄이 비었다. 변이: `MaterialSlot::_lineCount` 비교를 지우면 진다.
 */
SW_TEST_CASE( CraftingTest, OverlappingInputsLeaveEnoughForTheNextUnit )
{
    (void)sw::test::TestRunner::declareTestTag( "Test.Produce.Egg" );
    (void)sw::test::TestRunner::declareTestTag( "Test.Produce.Milk" );
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
        <Item id="egg" maxStack="9" tags="Test.Produce.Egg"/><Item id="fine_egg" maxStack="9" tags="Test.Produce.Egg" quality="1"/>
        <Item id="milk" maxStack="9" tags="Test.Produce.Milk" quality="1"/><Item id="cake" maxStack="9"/>
    </ItemCatalog>)",
                                                   "CraftingTest" ) );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="IDAndTag"><In item="egg"/><InTag tag="Test.Produce.Egg"/><Out item="cake"/></Recipe>
        <Recipe id="NarrowFirst"><InTag tag="Test.Produce.Egg"/><InTag tag="Test.Produce"/><Out item="cake"/></Recipe>
        <Recipe id="WideFirst"><InTag tag="Test.Produce"/><InTag tag="Test.Produce.Egg"/><Out item="cake"/></Recipe>
    </RecipeCatalog>)",
                                                   "CraftingTest" ) );
    struct OverlapCase
    {
        sw::hashed_string _recipe;
        sw::hashed_string _otherItem;
    };
    const OverlapCase arrCase[] = {
        { sw::hashed_string( "IDAndTag" ), sw::hashed_string( "fine_egg" ) },
        { sw::hashed_string( "NarrowFirst" ), sw::hashed_string( "milk" ) },
        { sw::hashed_string( "WideFirst" ), sw::hashed_string( "milk" ) },
    };
    for ( const OverlapCase& overlap : arrCase )
    {
        sw::Inventory inventory{ catalog, 6 };
        sw::Crafter   crafter{ recipes };
        SW_REQUIRE_EQUAL( 2, inventory.addItem( sw::hashed_string( "egg" ), 2 ) );
        SW_REQUIRE_EQUAL( 2, inventory.addItem( overlap._otherItem, 2 ) );
        SW_EXPECT_TRUE( crafter.evaluate( overlap._recipe, inventory, sw::hashed_string{}, 1, 3 ) == sw::CraftResult::MissingInputs );
        SW_EXPECT_TRUE( crafter.craft( overlap._recipe, inventory, sw::hashed_string{}, 1, 2 ) == sw::CraftResult::Ok );
        SW_EXPECT_EQUAL( 0, inventory.getItemCount( sw::hashed_string( "egg" ) ) );
        SW_EXPECT_EQUAL( 0, inventory.getItemCount( overlap._otherItem ) );
        SW_EXPECT_EQUAL( 2, inventory.getItemCount( sw::hashed_string( "cake" ) ) );
    }
}

/**
 * @brief [CraftingTest] 결과 개수 × 횟수가 int32 를 넘으면 횟수가 틀린 것으로 거절한다
 * @details 변이: `evaluate` 의 결과 개수 검사를 지우면 첫 단언이 진다.
 */
SW_TEST_CASE( CraftingTest, OutputCountThatOverflowsIsRejected )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog><Recipe id="Quiver"><Out item="arrow" count="1000000"/></Recipe></RecipeCatalog>)", "CraftingTest" ) );
    const sw::hashed_string kRecipe{ "Quiver" };
    sw::Inventory           inventory{ catalog, 4 };
    sw::Crafter             crafter{ recipes };
    // 1000000 × 9999 는 int32 를 넘는다 — 결함이면 Ok 로 통과해 음수 개수를 넣으려 했다(아무것도 들어가지 않는다)
    SW_EXPECT_TRUE( crafter.evaluate( kRecipe, inventory, sw::hashed_string{}, 1, sw::Crafter::kMaxBatch ) == sw::CraftResult::InvalidCount );
    SW_EXPECT_TRUE( crafter.evaluate( kRecipe, inventory, sw::hashed_string{}, 1, 1 ) != sw::CraftResult::InvalidCount );
}

/**
 * @brief [CraftingTest] 결과 줄이 둘인데 빈 칸이 하나뿐이면 `NoRoom` 이고 재료는 그대로다
 * @details 결함: 결과 자리를 줄마다 따로 봐서 둘 다 통과한 뒤 둘째 결과(화살)가 버려졌다. 변이: `Inventory::addStacks` 대신 줄마다 `addItem` 하면 칼만 들어간다.
 */
SW_TEST_CASE( CraftingTest, OutputsThatDoNotAllFitAreRefused )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="Kit"><In item="stone" count="2"/><Out item="sword" count="1"/><Out item="arrow" count="1"/></Recipe>
    </RecipeCatalog>)",
                                                   "CraftingTest" ) );
    const sw::hashed_string kRecipe{ "Kit" };
    sw::Inventory           inventory{ catalog, 2 };
    SW_REQUIRE_EQUAL( 20, inventory.addItem( kArrow, 20 ) ); // 화살 칸은 가득 찼다
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kStone, 2 ) );   // 재료를 꺼내면 이 칸 하나만 빈다
    sw::Crafter crafter{ recipes };

    SW_EXPECT_TRUE( crafter.craft( kRecipe, inventory, sw::hashed_string{}, 1 ) == sw::CraftResult::NoRoom );
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( kStone ) );
    SW_EXPECT_EQUAL( 20, inventory.getItemCount( kArrow ) );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kSword ) );
}

/** @brief [CraftingTest] 처음부터 알지 않는 조합법은 배우기 전에 거절하고 재료를 남기며, 배우면 만든다 */
SW_TEST_CASE( CraftingTest, UnlearnedRecipeIsRefusedUntilItIsLearned )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog><Recipe id="Secret" known="false"><In item="stone" count="1"/><Out item="arrow" count="1"/></Recipe></RecipeCatalog>)", "CraftingTest" ) );
    const sw::hashed_string kRecipe{ "Secret" };
    sw::Inventory           inventory{ catalog, 4 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kStone, 1 ) );
    sw::Crafter crafter{ recipes };

    SW_EXPECT_TRUE( crafter.craft( kRecipe, inventory, sw::hashed_string{}, 1 ) == sw::CraftResult::NotLearned );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kStone ) );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kArrow ) );
    crafter.learnRecipe( kRecipe );
    SW_EXPECT_TRUE( crafter.craft( kRecipe, inventory, sw::hashed_string{}, 1 ) == sw::CraftResult::Ok );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kStone ) );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kArrow ) );
}

/**
 * @brief [CraftingTest] 결함: 명령 바이트의 제작 횟수가 int32 재료 곱을 넘쳐 "재료 충분" 으로 통과하고 그 횟수만큼 돌았다 — 상한 밖 횟수는 거절하고 곱은 int64 다
 */
SW_TEST_CASE( CraftingTest, HugeCountIsRejectedWithoutOverflow )
{
    sw::ItemCatalog catalog;
    registerCatalog( catalog );
    sw::RecipeCatalog recipes;
    SW_REQUIRE_TRUE( recipes.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="Arrows"><In item="stone" count="2"/><Out item="arrow" count="1"/></Recipe>
    </RecipeCatalog>)",
                                                   "CraftingTest" ) );
    const sw::hashed_string kRecipe{ "Arrows" };
    sw::Inventory           inventory{ catalog, 4 };
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kStone, 2 ) );
    sw::Crafter crafter{ recipes };
    crafter.learnRecipe( kRecipe );

    // 2 × 1073741824 은 int32 로 0 이 된다 — 상한이 먼저 거절한다
    SW_EXPECT_TRUE( crafter.evaluate( kRecipe, inventory, sw::hashed_string{}, 1, 1073741824 ) == sw::CraftResult::InvalidCount );
    SW_EXPECT_TRUE( crafter.craft( kRecipe, inventory, sw::hashed_string{}, 1, 0 ) == sw::CraftResult::InvalidCount );
    SW_EXPECT_TRUE( crafter.enqueue( kRecipe, inventory, sw::hashed_string{}, 1, sw::Crafter::kMaxBatch + 1 ) == sw::CraftResult::InvalidCount );
    SW_EXPECT_TRUE( crafter.evaluate( kRecipe, inventory, sw::hashed_string{}, 1, sw::Crafter::kMaxBatch ) == sw::CraftResult::MissingInputs );
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( kStone ) );

    // 제작 명령(`enqueue`)의 횟수는 대기열이 묶는다 — 넘친 횟수는 재료를 꺼내기 전에 거절한다
    SW_EXPECT_TRUE( crafter.enqueue( kRecipe, inventory, sw::hashed_string{}, 1, 1073741824 ) == sw::CraftResult::InvalidCount );
    SW_EXPECT_TRUE( crafter.enqueue( kRecipe, inventory, sw::hashed_string{}, 1, 0 ) == sw::CraftResult::InvalidCount );
    SW_EXPECT_EQUAL( 2, inventory.getItemCount( kStone ) );
}

/**
 * @brief [ShopTest] 닳은 칼을 팔고 되사면 같은 내구도로 돌아오고 받은 돈 그대로 낸다(새것이 되지 않는다, 감사 G-3). 저장 · 복원한 되사기 목록도 같다
 */
SW_TEST_CASE( ShopTest, BuyBackReturnsWornItemWithSameDurability )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="sword" category="Weapon" slot="MainHand" maxStack="1" weight="3" value="40" durability="100"/>
</ItemCatalog>)",
                                                   "ShopTest" ) );
    sw::ShopCatalog shops;
    SW_REQUIRE_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="smith" currency="Gold" sellMultiplier="0.5" buybackLimit="2"/></ShopCatalog>)", "ShopTest" ) );
    const sw::hashed_string kSmith{ "smith" };

    sw::Inventory inventory{ catalog, 2 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kSword, 1 ) );
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( inventory.findFirstSlot( kSword ).value(), 60.0f ) ); // 40 남음

    sw::ShopManager shop{ shops, catalog };
    sw::Wallet      wallet;
    int64           received = 0;
    SW_REQUIRE_TRUE( shop.sell( kSmith, kSword, 1, wallet, inventory, &received ) == sw::ShopResult::Ok );
    SW_EXPECT_EQUAL( int64( 20 ), received );
    SW_EXPECT_EQUAL( 0, inventory.getItemCount( kSword ) );

    // 저장 · 복원한 가게도 판 조각의 개체 상태를 들고 있다
    sw::Archive written;
    shop.writeState( written );
    sw::ShopManager restored{ shops, catalog };
    sw::Archive     reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );

    SW_EXPECT_TRUE( restored.buyBack( kSmith, 1, wallet, inventory ) == sw::ShopResult::InvalidCount );
    int64 paid = 0;
    SW_REQUIRE_TRUE( restored.buyBack( kSmith, 0, wallet, inventory, &paid ) == sw::ShopResult::Ok );
    SW_EXPECT_EQUAL( received, paid );
    SW_EXPECT_EQUAL( int64( 0 ), wallet.getBalance( restored.getCurrency( kSmith ) ) );
    const sw::optional<int32> returnedSlot = inventory.findFirstSlot( kSword );
    SW_REQUIRE_TRUE( returnedSlot.has_value() );
    SW_EXPECT_EQUAL( 40.0f, inventory.getSlot( returnedSlot.value() )._durability );
    SW_EXPECT_TRUE( static_cast<const sw::ShopManager&>( restored ).findRuntime( kSmith )->_listBuyback.empty() );
}

/**
 * @brief [ShopTest] 같은 id 의 칼 둘 중 닳은 것을 슬롯으로 골라 팔면 새 칼이 남고, 되사기는 따로 `BoughtBack` 으로 알린다(감사 G-3)
 */
SW_TEST_CASE( ShopTest, SellsChosenSlotAndReportsBuyBack )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="sword" category="Weapon" slot="MainHand" maxStack="1" weight="3" value="40" durability="100"/>
</ItemCatalog>)",
                                                   "ShopTest" ) );
    sw::ShopCatalog shops;
    SW_REQUIRE_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="smith" currency="Gold" buybackLimit="1"/></ShopCatalog>)", "ShopTest" ) );
    const sw::hashed_string kSmith{ "smith" };

    sw::Inventory inventory{ catalog, 3 };
    SW_REQUIRE_EQUAL( 2, inventory.addItem( kSword, 2 ) );         // 슬롯 0 · 1
    SW_EXPECT_FALSE( inventory.reduceSlotDurability( 0, 70.0f ) ); // 앞 칼만 닳았다(30 남음). id 판 `sell` 은 뒤 슬롯부터 뺀다

    sw::ShopManager shop{ shops, catalog };
    sw::Wallet      wallet;
    SW_EXPECT_TRUE( shop.sell( kSmith, 2, 1, wallet, inventory ) == sw::ShopResult::NotOwned ); // 빈 슬롯
    SW_EXPECT_TRUE( shop.sell( kSmith, 0, 2, wallet, inventory ) == sw::ShopResult::NotOwned ); // 그 슬롯에 둘은 없다
    SW_REQUIRE_TRUE( shop.sell( kSmith, 0, 1, wallet, inventory ) == sw::ShopResult::Ok );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kSword ) );
    SW_EXPECT_EQUAL( 100.0f, inventory.getSlot( inventory.findFirstSlot( kSword ).value() )._durability );
    SW_REQUIRE_EQUAL( size_t( 1 ), static_cast<const sw::ShopManager&>( shop ).findRuntime( kSmith )->_listBuyback.size() );
    SW_EXPECT_EQUAL( 30.0f, static_cast<const sw::ShopManager&>( shop ).findRuntime( kSmith )->_listBuyback[0]._listPiece[0]._durability );

    // 상점 데이터는 buybackLimit 를 적어야 한다(없으면 카탈로그를 파일째 거절한다 — 기본값에 기대지 않는다)
    sw::ShopCatalog missingLimit;
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "Shop.ShopInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( missingLimit.loadFromDetachedText( R"(<ShopCatalog><Shop id="smith" currency="Gold" buybackLimit="0"/><Shop id="bare" currency="Gold"/></ShopCatalog>)", "ShopTest" ) );
    SW_EXPECT_TRUE( missingLimit.isEmpty() );

    SW_REQUIRE_TRUE( shop.buyBack( kSmith, 0, wallet, inventory ) == sw::ShopResult::Ok );
    sw::vector<sw::ShopManager::Event> listEvent;
    shop.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == sw::ShopManager::Event::Type::Sold );
    SW_EXPECT_TRUE( listEvent[1]._type == sw::ShopManager::Event::Type::BoughtBack );
}

/**
 * @brief [ShopTest] 통화를 적지 않은 가게는 파일째 거절한다 — 정해 둔 통화로 열면 다른 통화를 쓰는 게임의 가게가 조용히 그 통화를 받는다
 */
SW_TEST_CASE( ShopTest, ShopWithoutCurrencyIsRejected )
{
    sw::ShopCatalog shops;
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "Shop.ShopInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="smith" buybackLimit="0"/></ShopCatalog>)", "ShopTest" ) );
    SW_EXPECT_TRUE( shops.isEmpty() );
}

/**
 * @brief [WalletTest] 잔액이 int64 를 넘칠 더하기 · 빼기는 거절하고 잔액은 그대로다
 * @details 결함: 넘침은 정의되지 않은 동작이라 큰 잔액이 음수로 뒤집혀 빚이 되거나 그 반대가 됐다. 변이: 검사를 지우면 잔액이 바뀐다.
 */
SW_TEST_CASE( WalletTest, RefusesAnAmountThatOverflowsTheBalance )
{
    constexpr int64         kMax = std::numeric_limits<int64>::max();
    const sw::hashed_string kGold{ "Gold" };
    sw::Wallet              wallet;
    wallet.setBalance( kGold, kMax - 5 );
    SW_EXPECT_LOG( "Wallet.BalanceOverflow" );
    SW_EXPECT_FALSE( wallet.add( kGold, 10 ) ); // 거절을 부른 쪽이 본다
    SW_EXPECT_EQUAL( kMax - 5, wallet.getBalance( kGold ) );
    SW_EXPECT_TRUE( wallet.add( kGold, 5 ) ); // 딱 맞는 값은 든다
    SW_EXPECT_EQUAL( kMax, wallet.getBalance( kGold ) );

    const sw::hashed_string kDebt{ "Debt" };
    SW_EXPECT_TRUE( wallet.charge( kDebt, kMax ) );
    SW_EXPECT_FALSE( wallet.charge( kDebt, 2 ) );
    SW_EXPECT_EQUAL( -kMax, wallet.getBalance( kDebt ) );
}

/**
 * @brief [WalletTest] 값 목록은 모두 낼 수 있을 때만 빠진다 — 한 통화가 모자라면 다른 통화도 그대로이고, 같은 통화의 두 줄은 합으로 본다
 * @details 변이: 줄마다 따로 보고 빼면 나무가 모자란 목록에서 금 5 가 빠지고, 금 6 두 줄(합 12)이 잔액 10 에서 한 줄만 빠진다.
 */
SW_TEST_CASE( WalletTest, CostListIsPaidWholeOrNotAtAll )
{
    const sw::hashed_string kGold{ "Gold" };
    const sw::hashed_string kWood{ "Wood" };
    sw::Wallet              wallet;
    SW_REQUIRE_TRUE( wallet.add( kGold, 10 ) );
    SW_REQUIRE_TRUE( wallet.add( kWood, 3 ) );

    const sw::vector<sw::WalletBalance> listShort{ sw::WalletBalance{ kGold, 5 }, sw::WalletBalance{ kWood, 4 } };
    const bool                          bShortAffordable = wallet.canAffordAll<&sw::WalletBalance::_currency, &sw::WalletBalance::_amount>( listShort );
    const bool                          bShortSpent      = wallet.trySpendAll<&sw::WalletBalance::_currency, &sw::WalletBalance::_amount>( listShort );
    SW_EXPECT_FALSE( bShortAffordable );
    SW_EXPECT_FALSE( bShortSpent );
    SW_EXPECT_EQUAL( int64( 10 ), wallet.getBalance( kGold ) );

    const sw::vector<sw::WalletBalance> listTwice{ sw::WalletBalance{ kGold, 6 }, sw::WalletBalance{ kGold, 6 } };
    const bool                          bTwiceSpent = wallet.trySpendAll<&sw::WalletBalance::_currency, &sw::WalletBalance::_amount>( listTwice );
    SW_EXPECT_FALSE( bTwiceSpent );
    SW_EXPECT_EQUAL( int64( 10 ), wallet.getBalance( kGold ) );

    const sw::vector<sw::WalletBalance> listExactByte{ sw::WalletBalance{ kGold, 10 }, sw::WalletBalance{ kWood, 3 } };
    const bool                          bExactSpent = wallet.trySpendAll<&sw::WalletBalance::_currency, &sw::WalletBalance::_amount>( listExactByte );
    SW_EXPECT_TRUE( bExactSpent );
    SW_EXPECT_EQUAL( int64( 0 ), wallet.getBalance( kGold ) );
    SW_EXPECT_EQUAL( int64( 0 ), wallet.getBalance( kWood ) );
}

/**
 * @brief [WalletTest] 통화 이름이 빈 지급은 오류로 알리고 버린다. 줄 것이 없는(0 이하) 더하기는 알리지 않는다
 * @details 변이: 알리지 않으면 반환값을 보지 않는 부르는 쪽(대부분)의 지급이 말없이 사라진다.
 */
SW_TEST_CASE( WalletTest, AddWithoutACurrencyIsReported )
{
    sw::Wallet wallet;
    SW_EXPECT_FALSE( wallet.add( sw::hashed_string{}, 0 ) );
    SW_EXPECT_FALSE( wallet.add( sw::hashed_string{ "Gold" }, 0 ) );
    SW_EXPECT_LOG( "Wallet.NoCurrency" );
    SW_EXPECT_FALSE( wallet.add( sw::hashed_string{}, 5 ) );
}

/**
 * @brief [ShopTest] 판 돈을 더하면 지갑이 넘치는 팔기는 물건을 꺼내기 전에 `WalletFull` 로 거절한다
 * @details 결함: 지갑이 넘침을 거절해도 가게는 이미 물건을 꺼낸 뒤라 물건만 사라지고 `Ok` 였다. 변이: 팔기의 지갑 검사를 지우면 칼이 사라진다.
 */
SW_TEST_CASE( ShopTest, SellThatOverflowsTheWalletKeepsTheItem )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="sword" maxStack="1" value="40"/></ItemCatalog>)", "ShopTest" ) );
    sw::ShopCatalog shops;
    SW_REQUIRE_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="smith" currency="Gold" buybackLimit="1"/></ShopCatalog>)", "ShopTest" ) );
    const sw::hashed_string kSmith{ "smith" };

    sw::Inventory inventory{ catalog, 2 };
    SW_REQUIRE_EQUAL( 1, inventory.addItem( kSword, 1 ) );
    sw::ShopManager shop{ shops, catalog };
    sw::Wallet      wallet;
    wallet.setBalance( shop.getCurrency( kSmith ), std::numeric_limits<int64>::max() - 1 );

    SW_EXPECT_TRUE( shop.sell( kSmith, kSword, 1, wallet, inventory ) == sw::ShopResult::WalletFull );
    SW_EXPECT_TRUE( shop.sell( kSmith, 0, 1, wallet, inventory ) == sw::ShopResult::WalletFull );
    SW_EXPECT_EQUAL( 1, inventory.getItemCount( kSword ) );
    SW_EXPECT_EQUAL( std::numeric_limits<int64>::max() - 1, wallet.getBalance( shop.getCurrency( kSmith ) ) );
}

/**
 * @brief [ShopTest] NaN · 무한대 가격 배율은 `setPriceModifier` 와 상태 읽기가 모두 거절한다
 * @details 결함: 음수만 막아 NaN · 무한대 배율이 가격 반올림의 int32 변환(정의되지 않은 동작)까지 갔다. 변이: 유한 검사를 지우면 배율이 들어간다.
 */
SW_TEST_CASE( ShopTest, NonFinitePriceModifierIsRefused )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="sword" maxStack="1" value="40"/></ItemCatalog>)", "ShopTest" ) );
    sw::ShopCatalog shops;
    SW_REQUIRE_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="smith" currency="Gold" buybackLimit="0"/></ShopCatalog>)", "ShopTest" ) );
    const sw::hashed_string kSmith{ "smith" };
    sw::ShopManager         shop{ shops, catalog };

    SW_EXPECT_LOG( "Shop.ShopStateRefusedPriceModifiers" );
    SW_EXPECT_LOG( "Shop.ShopStateRefusedPriceModifiers" );
    SW_EXPECT_FALSE( shop.setPriceModifier( kSmith, std::numeric_limits<float32>::quiet_NaN(), 1.0f ) );
    SW_EXPECT_FALSE( shop.setPriceModifier( kSmith, 1.0f, std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_EQUAL( int64( 20 ), ShopManagerTestAccess::computeSellTotal( shop, kSmith, kSword, 1 ) ); // 값 40 × 기본 sellMultiplier 0.5, 배율은 그대로 1
    // 시세가 더 떨어지지 않으면 개수만큼 돌지 않고 곱한다(결함: 미리보기가 int32 최댓값을 물으면 21 억 번 돌았다)
    SW_EXPECT_EQUAL( int64( 20 ) * std::numeric_limits<int32>::max(), ShopManagerTestAccess::computeSellTotal( shop, kSmith, kSword, std::numeric_limits<int32>::max() ) );

    // 단가 × 배율이 int32 를 넘으면 반올림 변환 전에 int32 최댓값으로 묶는다
    sw::ShopCatalog huge;
    SW_REQUIRE_TRUE( huge.loadFromDetachedText( R"(<ShopCatalog><Shop id="smith" currency="Gold" buyMultiplier="1e30" sellMultiplier="1e30" buybackLimit="0"><Stock item="sword"/></Shop></ShopCatalog>)", "ShopTest" ) );
    sw::ShopManager hugeShop{ huge, catalog };
    SW_EXPECT_EQUAL( std::numeric_limits<int32>::max(), hugeShop.computeBuyPrice( kSmith, kSword ).value_or( 0 ) );

    // 상태 바이트의 배율 칸(1.0f)을 무한대로 바꾸면 읽기가 거절한다
    sw::Archive written;
    shop.writeState( written );
    sw::vector<uint8> listByte( written.getData(), written.getData() + written.getSize() );
    const float32     kOne      = 1.0f;
    const float32     kInfinity = std::numeric_limits<float32>::infinity();
    uint8             arrOne[sizeof( float32 )]; // 상태 바이트끼리 견준다
    sw::Memory::copy( arrOne, &kOne, sizeof( arrOne ) );
    size_t foundAt = listByte.size();
    for ( size_t offset = 0; offset + sizeof( float32 ) <= listByte.size(); ++offset )
    {
        if ( foundAt == listByte.size() && sw::Memory::compare( listByte.data() + offset, arrOne, sizeof( arrOne ) ) == 0 )
            foundAt = offset;
    }
    SW_REQUIRE_TRUE( foundAt < listByte.size() );
    sw::Memory::copy( listByte.data() + foundAt, &kInfinity, sizeof( float32 ) );
    sw::ShopManager restored{ shops, catalog };
    sw::Archive     patchedReading( listByte.data(), listByte.size() );
    SW_EXPECT_FALSE( restored.readState( patchedReading ) );
}

/**
 * @brief [WalletTest] 같은 통화가 둘 든 바이트는 거절한다 — 잔액을 바꾸는 길은 첫 칸만 봐서 뒤 칸은 화면 · 세이브에만 남는 둘째 잔액이 된다
 * @details 같은 길이의 두 이름 중 하나를 다른 이름으로 바꿔 만든다. 변이: 읽기 검사의 중복 확인을 지우면 고친 바이트가 읽힌다.
 */
SW_TEST_CASE( WalletTest, RestoreRefusesTheSameCurrencyTwice )
{
    sw::Wallet wallet;
    wallet.add( sw::hashed_string{ "Gold" }, 3 );
    wallet.add( sw::hashed_string{ "Gems" }, 4 );
    sw::Archive written;
    wallet.writeState( written );
    sw::vector<uint8> listByte( written.getData(), written.getData() + written.getSize() );

    size_t foundAt = listByte.size();
    for ( size_t offset = 0; offset + 4 <= listByte.size(); ++offset )
    {
        if ( sw::Memory::compare( listByte.data() + offset, "Gems", 4 ) == 0 )
            foundAt = offset;
    }
    SW_REQUIRE_TRUE( foundAt < listByte.size() );

    sw::Wallet  intact;
    sw::Archive intactReading( listByte.data(), listByte.size() );
    SW_EXPECT_TRUE( intact.readState( intactReading ) );

    sw::Memory::copy( listByte.data() + foundAt, "Gold", 4 );
    sw::Wallet  restored;
    sw::Archive patchedReading( listByte.data(), listByte.size() );
    SW_EXPECT_FALSE( restored.readState( patchedReading ) );
    SW_EXPECT_TRUE( restored.getBalances().empty() );
}

/** @brief [ShopTest] 손님에게 사는 값이 파는 값보다 큰 가게(sellMultiplier > buyMultiplier)가 있으면 카탈로그를 파일째 거절한다 — 사고 되팔기만으로 돈이 무한히 는다(감사 G-8) */
SW_TEST_CASE( ShopTest, SellAboveBuyIsRejected )
{
    SW_EXPECT_LOG( "Shop.SellAboveBuy" );
    SW_EXPECT_LOG( "Shop.ShopInvalidFieldsSkipped" );
    sw::ShopCatalog shops;
    SW_EXPECT_FALSE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="fair" currency="Gold" buyMultiplier="1" sellMultiplier="0.5" buybackLimit="0"/><Shop id="leak" currency="Gold" buyMultiplier="1" sellMultiplier="1.5" buybackLimit="0"/></ShopCatalog>)",
                                                 "ShopTest" ) );
    SW_EXPECT_TRUE( shops.isEmpty() );

    SW_REQUIRE_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="fair" currency="Gold" buyMultiplier="1" sellMultiplier="0.5" buybackLimit="0"/></ShopCatalog>)", "ShopTest" ) );
    SW_EXPECT_TRUE( shops.find( sw::hashed_string{ "fair" } ) != nullptr );
}

/**
 * @brief [ShopTest] 진열 고정 단가가 되파는 값보다 싼 가게는 열지 않고, 그렇게 만드는 가격 배율도 거절한다
 * @details 결함: 배율 비만 봐서 값 40 칼을 10 에 팔고 20 에 되사는 가게가 통과했다. 변이: `initialize` 의 검사를 지우면 `leak` 가게에서 칼을 산다.
 */
SW_TEST_CASE( ShopTest, StockPriceBelowSellPriceIsRefused )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="sword" maxStack="1" value="40"/></ItemCatalog>)", "ShopTest" ) );
    sw::ShopCatalog shops;
    SW_REQUIRE_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog>
  <Shop id="leak" currency="Gold" buybackLimit="0"><Stock item="sword" price="10"/></Shop>
  <Shop id="fair" currency="Gold" buybackLimit="0"><Stock item="sword" price="30"/></Shop>
</ShopCatalog>)",
                                                 "ShopTest" ) );
    const sw::hashed_string kLeak{ "leak" };
    const sw::hashed_string kFair{ "fair" };
    SW_EXPECT_LOG( "Shop.StockBelowSellPrice" );
    sw::ShopManager shop{ shops, catalog }; // 되파는 값은 40 × 기본 sellMultiplier 0.5 = 20
    SW_EXPECT_TRUE( shop.findRuntime( kLeak ) == nullptr );
    SW_REQUIRE_TRUE( shop.findRuntime( kFair ) != nullptr );

    sw::Inventory inventory{ catalog, 2 };
    sw::Wallet    wallet;
    wallet.setBalance( shop.getCurrency( kLeak ), 100 );
    SW_EXPECT_TRUE( shop.buy( kLeak, kSword, 1, wallet, inventory ) == sw::ShopResult::UnknownShop );

    // 30 × 0.6 = 18 < 20 — 할인 배율도 되팔기 값 아래로는 내리지 못한다
    SW_EXPECT_LOG( "Shop.StockBelowSellPrice" );
    SW_EXPECT_FALSE( shop.setPriceModifier( kFair, 0.6f, 1.0f ) );
    SW_EXPECT_TRUE( shop.setPriceModifier( kFair, 0.7f, 1.0f ) ); // 21 >= 20
    SW_EXPECT_EQUAL( 21, shop.computeBuyPrice( kFair, kSword ).value_or( 0 ) );
}

/**
 * @brief [ItemCatalogTest] 선언했지만 키트가 올라오지 않은 조각은 원문으로 맡고 아이템은 남는다. 맡은 원문을 다시 읽으면 같은 원소다(저장 왕복)
 * @details 결함: 키트 DLL 이 없는 바이너리(에디터 · 서버 · 쿠커)가 공통 items.xml 을 읽으면 `ItemCatalog.UnknownFragment` 로 helmet_knight 같은 아이템이 통째로 빠졌다.
 */
SW_TEST_CASE( ItemCatalogTest, KeepsFragmentOfUnloadedKitAsOpaque )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="helm" slot="Head"><TestUnloadedKitFragment tier="2" slot="Helmet"/><GridShape w="2"/></Item></ItemCatalog>)",
                                                   "ItemCatalogTest" ) );
    const sw::ItemDef* pHelm = catalog.find( sw::hashed_string{ "helm" } );
    SW_REQUIRE_TRUE( pHelm != nullptr );
    SW_EXPECT_TRUE( pHelm->findFragment<sw::ItemGridShape>() != nullptr ); // 등록된 조각은 그대로 읽힌다
    SW_REQUIRE_EQUAL( size_t{ 1 }, pHelm->_listOpaqueFragment.size() );
    const sw::ItemDef::OpaqueFragment& opaque = pHelm->_listOpaqueFragment[0];
    SW_EXPECT_EQUAL( sw::string( "TestUnloadedKitFragment" ), opaque._elementName );

    sw::XMLDocument reread;
    SW_REQUIRE_TRUE( reread.parse( opaque._xmlText, "ItemCatalogTest" ) );
    const sw::XMLNode root = reread.getRoot();
    SW_REQUIRE_TRUE( root.isValid() );
    SW_EXPECT_EQUAL( sw::string( "TestUnloadedKitFragment" ), sw::string( root.getName() ) );
    SW_REQUIRE_TRUE( root.findAttribute( "tier" ) != nullptr );
    SW_EXPECT_EQUAL( sw::string( "2" ), sw::string( root.findAttribute( "tier" ) ) );
    SW_EXPECT_EQUAL( sw::string( "Helmet" ), sw::string( root.findAttribute( "slot" ) ) );
}

/** @brief [ItemCatalogTest] 어느 키트도 선언하지 않은 조각 이름(오타)은 오류이고 카탈로그를 파일째 거절한다. 맡은 조각이 둘이어도 오류다 */
SW_TEST_CASE( ItemCatalogTest, RefusesUndeclaredAndDuplicateOpaqueFragment )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "ItemCatalog.DuplicateFragment" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    sw::ItemCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="typo"><GridShap w="2"/></Item>
  <Item id="twice"><TestUnloadedKitFragment/><TestUnloadedKitFragment/></Item>
  <Item id="fine"/>
</ItemCatalog>)",
                                                   "ItemCatalogTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

/** @brief [ItemCatalogTest] 내구도가 있는데 겹침이 1 보다 크면 카탈로그를 파일째 거절한다. 겹침 수를 1 로 잘라 넣지 않는다 */
SW_TEST_CASE( ItemCatalogTest, RefusesStackingItemWithDurability )
{
    SW_EXPECT_LOG( "ItemCatalog.DurabilityStacks" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    sw::ItemCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="worn" maxStack="5" durability="10"/></ItemCatalog>)", "ItemCatalogTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="single" maxStack="1" durability="10"/></ItemCatalog>)", "ItemCatalogTest" ) );
    SW_EXPECT_TRUE( catalog.find( sw::hashed_string{ "single" } ) != nullptr );
}

/** @brief [LootCatalogTest] 통화 줄은 지갑에, 아이템 줄은 목록에 간다. 지갑 없이 굴리면 통화를 주지 않고 알린다. 대상이 없거나 둘인 줄이 하나라도 있으면 파일째 거절한다 */
SW_TEST_CASE( LootCatalogTest, CurrencyEntriesGoToTheWallet )
{
    SW_EXPECT_LOG( "LootTable.EntryNeedsOneTarget" );
    SW_EXPECT_LOG( "LootTable.CurrencyWithoutWallet" );
    sw::LootCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="chest" rolls="0">
  <Always currency="Coins" min="5"/>
  <Always item="gem" currency="Coins"/>
  <Always/>
</Table></LootCatalog>)",
                                                   "LootCatalogTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="chest" rolls="0">
  <Always currency="Coins" min="5"/>
  <Always item="gem"/>
</Table></LootCatalog>)",
                                                   "LootCatalogTest" ) );
    sw::DeterministicRandom32 random( 7 );
    sw::ItemStackList         items;
    sw::Wallet                wallet;
    SW_REQUIRE_TRUE( catalog.roll( sw::hashed_string{ "chest" }, nullptr, random, items, wallet ) );
    SW_EXPECT_EQUAL( int64{ 5 }, wallet.getBalance( sw::hashed_string{ "Coins" } ) );
    SW_EXPECT_EQUAL( 1, items.getItemCount( sw::hashed_string{ "gem" } ) );

    sw::ItemStackList itemsOnly;
    SW_REQUIRE_TRUE( catalog.roll( sw::hashed_string{ "chest" }, nullptr, random, itemsOnly ) );
    SW_EXPECT_EQUAL( 1, itemsOnly.getItemCount( sw::hashed_string{ "gem" } ) );
}

/**
 * @brief [LootCatalogTest] 적지 않은 `max` 는 빈 값(`optional`)이라 검사하지 않고, `min` 보다 작게 적은 `max` 는 파일째 거절한다
 * @details 결함: 적었는지를 속성 글에서 따로 찾던 곳은 칸을 개명해도 따라오지 않아 검사가 조용히 꺼졌다. 틀린 줄만 빼고 로드가 성공했다.
 */
SW_TEST_CASE( LootCatalogTest, UnwrittenMaxIsEmpty )
{
    SW_EXPECT_LOG( "LootTable.MaxLessMin" );
    sw::LootCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="chest"><Entry item="gem" min="2"/><Entry item="coin" min="5" max="1"/></Table></LootCatalog>)", "LootCatalogTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="chest"><Entry item="gem" min="2"/></Table></LootCatalog>)", "LootCatalogTest" ) );
    const sw::LootTableDef* pTable = catalog.find( sw::hashed_string{ "chest" } );
    SW_REQUIRE_TRUE( pTable != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pTable->_listEntry.size() );
    SW_EXPECT_EQUAL( pTable->_listEntry[0]._minCount, pTable->_listEntry[0]._maxCount );
}

/**
 * @brief [LootCatalogTest] 굴리기 한 번의 판정 수에 상한이 있다 — 자기를 부르는 표의 굴림이 깊이만큼 거듭제곱으로 불어 멈추지 않는다
 * @details 결함: `rolls="100"` 인 표가 자기를 부르면 깊이 상한 8 까지 100^8 번을 굴려 게임 스레드가 멈췄다.
 *          변이: `RollSteps::spend` 검사를 지우면 이 테스트가 끝나지 않는다.
 */
SW_TEST_CASE( LootCatalogTest, RollStopsAtTheStepLimit )
{
    SW_EXPECT_LOG( "LootTable.RollStepLimit" );
    sw::LootCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="loop" rolls="100"><Entry item="gem" weight="1"/><Entry table="loop" weight="1"/></Table></LootCatalog>)",
                                                   "LootCatalogTest" ) );
    sw::DeterministicRandom32 random( 7 );
    sw::ItemStackList         items;
    SW_REQUIRE_TRUE( catalog.roll( sw::hashed_string{ "loop" }, nullptr, random, items ) );
    SW_EXPECT_TRUE( items.getItemCount( sw::hashed_string{ "gem" } ) < sw::LootCatalog::kMaxRollSteps );
}

/**
 * @brief [LootCatalogTest] 나올 확률 계산도 안쪽 표 방문 수에 상한이 있다 — 자기를 열여섯 번 부르는 표가 16^7 번 방문으로 불지 않는다
 * @details 결함: 굴리기만 상한을 두고 `computeDropChance` 는 깊이 상한 8 만 봐서 도감 · 툴팁이 게임 스레드를 멈췄다.
 *          변이: `computeEntryChance` 의 `spend` 를 지우면 이 테스트가 끝나지 않는다.
 */
SW_TEST_CASE( LootCatalogTest, DropChanceStopsAtTheStepLimit )
{
    SW_EXPECT_LOG( "LootTable.DropChanceStepLimit" );
    sw::LootCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="loop"><Entry item="gem" weight="1"/>
<Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/>
<Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/>
<Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/>
<Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/><Entry table="loop" weight="1"/>
</Table></LootCatalog>)",
                                                   "LootCatalogTest" ) );
    const float32 chance = catalog.computeDropChance( sw::hashed_string{ "loop" }, sw::hashed_string{ "gem" }, nullptr );
    SW_EXPECT_TRUE( 0.0f < chance && chance <= 1.0f );
}

/** @brief [LootCatalogTest] 조건이 거짓인 줄은 가중치 합에서 빠지고 확률 표시가 실제 굴림과 같다 */
SW_TEST_CASE( LootCatalogTest, ClosedLinesAreLeftOutOfRollAndChance )
{
    const sw::FlagName quest = sw::test::TestRunner::declareTestFlag( "lootTestQuest" );
    sw::LootCatalog    catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"xml(<LootCatalog><Table id="chest">
  <Always item="key" when="flag(lootTestQuest)"/>
  <Entry item="gem" weight="1"/>
  <Entry item="relic" weight="3" when="flag(lootTestQuest)"/>
</Table></LootCatalog>)xml",
                                                   "LootCatalogTest" ) );
    const sw::hashed_string chest{ "chest" };
    sw::GameFlags           flags;
    sw::GameplayContext     context;
    context.set<sw::GameFlagsContextKey>( &flags );
    constexpr int32 kRollCount = 400;

    for ( const bool bQuest : { false, true } )
    {
        if ( bQuest )
            flags.setFlag( quest );
        const float32 keyChance   = catalog.computeDropChance( chest, sw::hashed_string{ "key" }, &context );
        const float32 relicChance = catalog.computeDropChance( chest, sw::hashed_string{ "relic" }, &context );
        SW_EXPECT_NEAR( bQuest ? 1.0f : 0.0f, keyChance, 0.001f );
        SW_EXPECT_NEAR( bQuest ? 0.75f : 0.0f, relicChance, 0.001f );

        sw::DeterministicRandom32 random( 11 );
        sw::ItemStackList         items;
        for ( int32 count = 0; count < kRollCount; ++count )
        {
            SW_REQUIRE_TRUE( catalog.roll( chest, &context, random, items ) );
        }
        SW_EXPECT_EQUAL( bQuest ? kRollCount : 0, items.getItemCount( sw::hashed_string{ "key" } ) );
        const float32 relicShare = static_cast<float32>( items.getItemCount( sw::hashed_string{ "relic" } ) ) / static_cast<float32>( kRollCount );
        SW_EXPECT_NEAR( relicChance, relicShare, 0.1f );
        SW_EXPECT_EQUAL( kRollCount, items.getItemCount( sw::hashed_string{ "gem" } ) + items.getItemCount( sw::hashed_string{ "relic" } ) );
    }
}

/** @brief [LootCatalogTest] 안쪽 표까지 조건 줄이 있으면 문맥 없는 굴림 · 확률은 오류이고 아무것도 주지 않는다 */
SW_TEST_CASE( LootCatalogTest, ConditionalTableNeedsAContext )
{
    (void)sw::test::TestRunner::declareTestFlag( "lootTestQuest" );
    sw::LootCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"xml(<LootCatalog>
<Table id="outer"><Always item="coin"/><Entry table="inner"/></Table>
<Table id="inner"><Entry item="relic" when="flag(lootTestQuest)"/></Table>
</LootCatalog>)xml",
                                                   "LootCatalogTest" ) );
    SW_EXPECT_LOG( "LootTable.ContextMissing" );
    sw::DeterministicRandom32 random( 3 );
    sw::ItemStackList         items;
    SW_EXPECT_FALSE( catalog.roll( sw::hashed_string{ "outer" }, nullptr, random, items ) );
    SW_EXPECT_TRUE( items.isEmpty() );
    SW_EXPECT_NEAR( 0.0f, catalog.computeDropChance( sw::hashed_string{ "outer" }, sw::hashed_string{ "coin" }, nullptr ), 0.001f );
}

/** @brief [LootCatalogTest] 조건 없는 표는 문맥이 있든 없든 같은 시드에서 같은 것이 나온다 */
SW_TEST_CASE( LootCatalogTest, UnconditionalTableIgnoresTheContext )
{
    sw::LootCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="chest" rolls="1" rollsMax="3" none="1">
  <Always item="coin" chance="0.5"/>
  <Entry item="gem" weight="2" min="1" max="4"/>
  <Entry item="pelt" weight="1"/>
</Table></LootCatalog>)",
                                                   "LootCatalogTest" ) );
    const sw::GameplayContext context{};
    sw::DeterministicRandom32 randomWithout( 19 );
    sw::DeterministicRandom32 randomWith( 19 );
    sw::ItemStackList         itemsWithout;
    sw::ItemStackList         itemsWith;
    for ( int32 count = 0; count < 32; ++count )
    {
        SW_REQUIRE_TRUE( catalog.roll( sw::hashed_string{ "chest" }, nullptr, randomWithout, itemsWithout ) );
        SW_REQUIRE_TRUE( catalog.roll( sw::hashed_string{ "chest" }, &context, randomWith, itemsWith ) );
    }
    for ( const utf8* pItem : { "coin", "gem", "pelt" } )
    {
        SW_EXPECT_EQUAL( itemsWithout.getItemCount( sw::hashed_string{ pItem } ), itemsWith.getItemCount( sw::hashed_string{ pItem } ) );
    }
}

/** @brief [LootCatalogTest] 틀린 조건식이 있는 표는 파일째 거절한다 */
SW_TEST_CASE( LootCatalogTest, BrokenWhenFailsToLoad )
{
    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    SW_EXPECT_LOG( "LootTable.BadWhen" );
    sw::LootCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<LootCatalog><Table id="chest"><Entry item="gem" when="1 &amp;&amp;"/></Table></LootCatalog>)", "LootCatalogTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

/**
 * @brief [ItemStackListTest] int32 를 넘기는 더하기는 하지 않고 false 를 돌려준다 — 결함이면 개수가 음수로 돌았다
 * @details 옮기기의 받는 쪽이 넘치면 보낸 쪽도 그대로다. 결함: 보낸 쪽에서 뺀 뒤 받는 쪽이 거절해 아이템이 사라졌다. 합(`getTotalCount`)은 int32 최댓값에서 멈춘다.
 */
SW_TEST_CASE( ItemStackListTest, AddRefusesACountOverflow )
{
    SW_EXPECT_LOG( "ItemStackList.CountOverflow" );
    constexpr int32         kMax = std::numeric_limits<int32>::max();
    const sw::hashed_string kGem{ "gem" };
    sw::ItemStackList       items;
    SW_EXPECT_TRUE( items.addItem( kGem, kMax ) );
    SW_EXPECT_FALSE( items.addItem( kGem, 1 ) );
    SW_EXPECT_EQUAL( kMax, items.getItemCount( kGem ) );

    sw::ItemStackList source;
    SW_REQUIRE_TRUE( source.addItem( kGem, 3 ) );
    SW_EXPECT_FALSE( source.moveItemTo( items, kGem, 2 ) );
    SW_EXPECT_EQUAL( 3, source.getItemCount( kGem ) );
    SW_EXPECT_EQUAL( kMax, items.getItemCount( kGem ) );

    SW_REQUIRE_TRUE( items.addItem( sw::hashed_string{ "ore" }, 5 ) );
    SW_EXPECT_EQUAL( kMax, items.getTotalCount() );
}

/** @brief [ItemStackListTest] 재료 묶음은 모두 있을 때만 모두 빠진다 — 하나라도 모자라면 앞 재료도 그대로다 */
SW_TEST_CASE( ItemStackListTest, RemoveAllTakesEveryCostOrNothing )
{
    const sw::hashed_string kGem{ "gem" };
    const sw::hashed_string kOre{ "ore" };
    sw::ItemStackList       items;
    SW_REQUIRE_TRUE( items.addItem( kGem, 3 ) );
    SW_REQUIRE_TRUE( items.addItem( kOre, 1 ) );
    sw::ItemStackList cost;
    SW_REQUIRE_TRUE( cost.addItem( kGem, 2 ) );
    SW_REQUIRE_TRUE( cost.addItem( kOre, 2 ) );
    SW_EXPECT_FALSE( items.tryRemoveAll( cost ) );
    SW_EXPECT_EQUAL( 3, items.getItemCount( kGem ) );
    SW_EXPECT_EQUAL( 1, items.getItemCount( kOre ) );

    SW_REQUIRE_TRUE( items.addItem( kOre, 1 ) );
    SW_EXPECT_TRUE( items.tryRemoveAll( cost ) );
    SW_EXPECT_EQUAL( 1, items.getItemCount( kGem ) );
    SW_EXPECT_EQUAL( 0, items.getItemCount( kOre ) );
}

/** @brief [ItemStackListTest] 같은 종류 · 개수면 추가한 순서가 달라도 같고, 개수 하나나 종류 하나가 다르면 다르다 */
SW_TEST_CASE( ItemStackListTest, SameItemsIgnoresOrder )
{
    const sw::hashed_string kGem{ "gem" };
    const sw::hashed_string kOre{ "ore" };
    sw::ItemStackList       lhs;
    sw::ItemStackList       rhs;
    SW_REQUIRE_TRUE( lhs.addItem( kGem, 2 ) );
    SW_REQUIRE_TRUE( lhs.addItem( kOre, 1 ) );
    SW_REQUIRE_TRUE( rhs.addItem( kOre, 1 ) );
    SW_REQUIRE_TRUE( rhs.addItem( kGem, 2 ) );
    SW_EXPECT_TRUE( lhs.hasSameItems( rhs ) );

    SW_REQUIRE_TRUE( rhs.addItem( kGem, 1 ) );
    SW_EXPECT_FALSE( lhs.hasSameItems( rhs ) );

    sw::ItemStackList partial;
    SW_REQUIRE_TRUE( partial.addItem( kGem, 2 ) );
    SW_EXPECT_FALSE( partial.hasSameItems( lhs ) );
    SW_EXPECT_FALSE( lhs.hasSameItems( partial ) );
}

/** @brief [GridInventoryTest] 격자를 줄이면 밖의 아이템은 빈 자리로 옮기고, 자리가 없으면 그대로 두고 거절한다 */
SW_TEST_CASE( GridInventoryTest, ResizeMovesItemsOrRefuses )
{
    const sw::GridInventory::ShapeDelegate lookup( []( const sw::hashed_string& itemID, sw::GridItemShape& outShape )
    {
        outShape = sw::GridItemShape{};
        return itemID == kStone;
    } );
    sw::GridInventory grid;
    SW_REQUIRE_TRUE( grid.initialize( lookup, 3, 1 ) );
    SW_REQUIRE_TRUE( sw::GridInventoryTestAccess::placeItem( grid, kStone, 1, 2, 0, false ).has_value() );

    SW_EXPECT_TRUE( grid.resize( 2, 1 ) );
    SW_EXPECT_TRUE( grid.findInstanceAt( 0, 0 ).has_value() );
    SW_REQUIRE_TRUE( sw::GridInventoryTestAccess::placeItem( grid, kStone, 1, 1, 0, false ).has_value() );
    SW_EXPECT_FALSE( grid.resize( 1, 1 ) );
    SW_EXPECT_EQUAL( 2, grid.getWidth() );
    SW_EXPECT_EQUAL( 2, grid.getItemCount( kStone ) );
}

/**
 * @brief [GridInventoryTest] 품질이 다른 묶음은 격자에서도 겹치지 않고(가방과 같은 겹침 키), 품질은 상태를 지나도 남는다
 * @details 변이: `GridInventory::addItem` 이 품질을 견주지 않으면 품질 1 돌이 보통 돌 칸에 쌓여 아이템이 하나다.
 */
SW_TEST_CASE( GridInventoryTest, DifferentQualityNeverStacks )
{
    const sw::GridInventory::ShapeDelegate lookup( []( const sw::hashed_string& itemID, sw::GridItemShape& outShape )
    {
        outShape           = sw::GridItemShape{};
        outShape._maxStack = 5;
        return itemID == kStone;
    } );
    sw::GridInventory grid;
    SW_REQUIRE_TRUE( grid.initialize( lookup, 3, 1 ) );
    SW_EXPECT_EQUAL( 2, grid.addItem( kStone, 2 ) );
    SW_EXPECT_EQUAL( 2, grid.addItem( kStone, 2, 1 ) );  // 품질 1 은 새 칸으로
    SW_EXPECT_EQUAL( 1, grid.addItem( kStone, 1, 1 ) );  // 같은 품질 칸에 쌓인다
    SW_EXPECT_EQUAL( 0, grid.addItem( kStone, 1, -1 ) ); // 음수 품질은 넣지 않는다
    SW_REQUIRE_EQUAL( size_t( 2 ), grid.getItems().size() );
    SW_EXPECT_EQUAL( 2, grid.getItems()[0]._count );
    SW_EXPECT_EQUAL( 3, grid.getItems()[1]._count );
    SW_EXPECT_EQUAL( 1, grid.getItems()[1]._quality );

    sw::Archive bytes;
    grid.writeState( bytes );
    sw::GridInventory restored;
    SW_REQUIRE_TRUE( restored.initialize( lookup, 3, 1 ) );
    sw::Archive reading( bytes.getData(), bytes.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), restored.getItems().size() );
    SW_EXPECT_EQUAL( 1, restored.getItems()[1]._quality );
    SW_EXPECT_EQUAL( 5, restored.getItemCount( kStone ) );
}

/** @brief [GridInventoryTest] 상태는 아이템만 싣고 셀은 다시 놓아 만든다 — 겹치거나 격자 밖이거나 모르는 아이템이면 거절하고 지금 상태를 지킨다 */
SW_TEST_CASE( GridInventoryTest, ReadRefusesItemsThatDoNotFitTheirCells )
{
    const auto makeLookup = []( int32 width )
    {
        return sw::GridInventory::ShapeDelegate( [width]( const sw::hashed_string& itemID, sw::GridItemShape& outShape )
        {
            outShape._width = width;
            return itemID == kStone;
        } );
    };
    sw::GridInventory written;
    SW_REQUIRE_TRUE( written.initialize( makeLookup( 1 ), 2, 1 ) );
    SW_REQUIRE_TRUE( sw::GridInventoryTestAccess::placeItem( written, kStone, 1, 0, 0, false ).has_value() );
    const sw::optional<uint32> second = sw::GridInventoryTestAccess::placeItem( written, kStone, 1, 1, 0, false );
    SW_REQUIRE_TRUE( second.has_value() );
    sw::Archive bytes;
    written.writeState( bytes );

    sw::GridInventory restored;
    SW_REQUIRE_TRUE( restored.initialize( makeLookup( 1 ), 2, 1 ) );
    sw::Archive reading( bytes.getData(), bytes.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.findInstanceAt( 1, 0 ) == second );
    SW_EXPECT_EQUAL( 0, restored.countFreeCells() );

    sw::GridInventory wider; // 모양이 바뀌어 첫 아이템이 둘째 칸까지 차지한다 — 겹친다
    SW_REQUIRE_TRUE( wider.initialize( makeLookup( 2 ), 2, 1 ) );
    sw::Archive readingWider( bytes.getData(), bytes.getSize() );
    SW_EXPECT_FALSE( wider.readState( readingWider ) );
    SW_EXPECT_TRUE( wider.getItems().empty() );

    sw::GridInventory unknown; // 모양을 모르는 격자
    SW_REQUIRE_TRUE( unknown.initialize( sw::GridInventory::ShapeDelegate{}, 2, 1 ) );
    sw::Archive readingUnknown( bytes.getData(), bytes.getSize() );
    SW_EXPECT_FALSE( unknown.readState( readingUnknown ) );
    SW_EXPECT_EQUAL( 2, unknown.countFreeCells() );
}

SW_TEST_FILE_END()
