#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternStore.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestWesternStore )
using namespace sw;

namespace
{
    /** @struct WesternStoreTestAccess @brief `WesternStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WesternStoreTestAccess
    {
        static constexpr const utf8* kGetShelfCount = "getShelfCount";

        static int32 getShelfCount( const WesternStore& self, const hashed_string& itemID ) { return test::ReflectedMethod<int32( const hashed_string& )>::call( self, kGetShelfCount, itemID ); }
    };
} // namespace

// WesternStoreTest — 집기 · 걸쳐 보기 · 계산 · 말에 싣기 · 값 안 치르고 나가기 · 재입고(nogpu).

namespace
{
    constexpr const utf8* kItemXML = R"(<ItemCatalog>
  <Item id="jerky" name="Jerky" category="Food" maxStack="10"/>
  <Item id="rifle" name="Rifle" category="Weapon"/>
  <Item id="hair_slick" name="Slick" category="Hair"/>
  <Item id="hair_braid" name="Braid" category="Hair"/>
</ItemCatalog>)";

    constexpr const utf8* kShopXML = R"(<ShopCatalog>
  <Shop id="general" currency="Dollar" buybackLimit="0" restockDays="1">
    <Stock item="jerky" price="2" count="4" restock="4"/>
    <Stock item="rifle" price="15" count="2" restock="2"/>
    <Stock item="hair_slick" price="3"/>
    <Stock item="hair_braid" price="3"/>
  </Shop>
</ShopCatalog>)";

    struct WesternStoreFixture
    {
        sw::ItemCatalog     _items;
        sw::ShopCatalog     _shops;
        sw::Wallet          _wallet;
        sw::WesternStoreDef _rules;

        WesternStoreFixture()
            : _items{}
            , _shops{}
            , _wallet{}
            , _rules{}
        {
            _rules._bagItem           = name( "burlap_sack" );
            _rules._listStyleCategory = { name( "Hair" ) };
            SW_EXPECT_TRUE( _items.loadFromDetachedText( kItemXML, "WesternStoreTest" ) );
            SW_EXPECT_TRUE( _shops.loadFromDetachedText( kShopXML, "WesternStoreTest" ) );
            _wallet.add( name( "Dollar" ), 20 );
        }

        static sw::hashed_string name( const utf8* pName ) { return sw::hashed_string( pName ); }
        int64                money() const { return _wallet.getBalance( name( "Dollar" ) ); }
    };
} // namespace

SW_TEST_CASE( WesternStoreTest, PickedGoodsLeaveTheShelfAndCheckoutPaysForThem )
{
    WesternStoreFixture fixture;
    sw::Inventory       bag{ fixture._items, 8 };
    sw::WesternStore    store{ fixture._rules, fixture._shops, fixture._items, fixture.name( "general" ), fixture._wallet, bag };
    SW_EXPECT_TRUE( store.isOpenable() );

    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "jerky" ) ) );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "jerky" ) ) );
    SW_EXPECT_EQUAL( WesternStoreTestAccess::getShelfCount( store, fixture.name( "jerky" ) ), 2 );
    SW_EXPECT_EQUAL( fixture.money(), 20 );

    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::Checkout, sw::hashed_string{} ) );
    SW_EXPECT_EQUAL( fixture.money(), 16 );
    SW_EXPECT_EQUAL( bag.getItemCount( fixture.name( "jerky" ) ), 2 );
    SW_EXPECT_EQUAL( WesternStoreTestAccess::getShelfCount( store, fixture.name( "jerky" ) ), 2 );

    sw::ItemStackList worn;
    store.computeWorn( worn );
    SW_EXPECT_EQUAL( worn.getItemCount( fixture.name( "burlap_sack" ) ), 1 ); // 봉투는 규칙이 고른 것이다

    store.advanceDay();
    SW_EXPECT_EQUAL( WesternStoreTestAccess::getShelfCount( store, fixture.name( "jerky" ) ), 4 );
}

SW_TEST_CASE( WesternStoreTest, CheckoutWithoutMoneyKeepsTheBasket )
{
    WesternStoreFixture fixture;
    sw::Inventory       bag{ fixture._items, 8 };
    sw::WesternStore    store{ fixture._rules, fixture._shops, fixture._items, fixture.name( "general" ), fixture._wallet, bag };
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "rifle" ) ) );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "rifle" ) ) );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::Checkout, sw::hashed_string{} ) == false );
    SW_EXPECT_TRUE( store.getLastResult() == sw::ShopResult::NotEnoughMoney );
    SW_EXPECT_EQUAL( store.getBasketItems().getTotalCount(), 2 );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::ReturnGoods, sw::hashed_string{} ) );
    SW_EXPECT_EQUAL( WesternStoreTestAccess::getShelfCount( store, fixture.name( "rifle" ) ), 2 );
}

SW_TEST_CASE( WesternStoreTest, TryingOnReplacesTheSameStyleAndWalkingOutRevertsIt )
{
    WesternStoreFixture fixture;
    sw::Inventory       bag{ fixture._items, 8 };
    sw::WesternStore    store{ fixture._rules, fixture._shops, fixture._items, fixture.name( "general" ), fixture._wallet, bag };
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "hair_slick" ) ) );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "hair_braid" ) ) );
    sw::ItemStackList worn;
    store.computeWorn( worn );
    SW_EXPECT_EQUAL( worn.getItemCount( fixture.name( "hair_braid" ) ), 1 );
    SW_EXPECT_EQUAL( worn.getItemCount( fixture.name( "hair_slick" ) ), 0 );

    SW_EXPECT_TRUE( store.takeUnpaid() == false ); // 시술은 훔칠 수 없다
    store.computeWorn( worn );
    SW_EXPECT_TRUE( worn.isEmpty() );
}

SW_TEST_CASE( WesternStoreTest, StyleCategoriesAndRulesComeFromTheCatalog )
{
    sw::WesternCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<WesternCatalog currency="Dollar"><Crime id="theft"/><Store bagItem="sack" styleCategories="Weapon, Tattoo"/></WesternCatalog>)", "WesternStoreTest" ) );
    SW_REQUIRE_NOT_NULL( catalog.findStore() );
    WesternStoreFixture fixture;
    sw::Inventory       bag{ fixture._items, 8 };
    sw::WesternStore    store{ *catalog.findStore(), fixture._shops, fixture._items, fixture.name( "general" ), fixture._wallet, bag };
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "rifle" ) ) );
    SW_EXPECT_TRUE( store.takeUnpaid() == false ); // 이 카탈로그에서는 무기가 시술 분류다

    sw::WesternCatalog plain;
    SW_REQUIRE_TRUE( plain.loadFromDetachedText( R"(<WesternCatalog currency="Dollar"><Crime id="theft"/></WesternCatalog>)", "WesternStoreTest" ) );
    SW_EXPECT_TRUE( plain.findStore() == nullptr );
}

SW_TEST_CASE( WesternStoreTest, UnpaidGoodsLeaveStockAndLoadOntoTheHorse )
{
    WesternStoreFixture fixture;
    sw::Inventory       bag{ fixture._items, 8 };
    sw::WesternStore    store{ fixture._rules, fixture._shops, fixture._items, fixture.name( "general" ), fixture._wallet, bag };
    SW_EXPECT_TRUE( store.canToggleCargo() == false );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "jerky" ) ) );
    SW_EXPECT_TRUE( store.takeUnpaid() );
    SW_EXPECT_EQUAL( fixture.money(), 20 );
    SW_EXPECT_EQUAL( WesternStoreTestAccess::getShelfCount( store, fixture.name( "jerky" ) ), 3 );

    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::Cargo, sw::hashed_string{} ) );
    SW_EXPECT_EQUAL( store.getLoadedItems().getItemCount( fixture.name( "jerky" ) ), 1 );
    sw::ItemStackList worn;
    store.computeWorn( worn );
    SW_EXPECT_TRUE( worn.isEmpty() );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::Cargo, sw::hashed_string{} ) );
    SW_EXPECT_TRUE( store.getLoadedItems().isEmpty() );
}

SW_TEST_CASE( WesternStoreTest, AnAngryShopkeeperSellsNothing )
{
    WesternStoreFixture fixture;
    sw::Inventory       bag{ fixture._items, 8 };
    sw::WesternStore    store{ fixture._rules, fixture._shops, fixture._items, fixture.name( "general" ), fixture._wallet, bag };
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::PickGoods, fixture.name( "jerky" ) ) );
    store.setServing( false );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::Checkout, sw::hashed_string{} ) == false );
    SW_EXPECT_EQUAL( fixture.money(), 20 );
    store.setServing( true );
    SW_EXPECT_TRUE( store.performInteraction( sw::WesternInteractionType::Checkout, sw::hashed_string{} ) );
    SW_EXPECT_EQUAL( fixture.money(), 18 );
}

SW_TEST_FILE_END()
