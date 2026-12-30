#include "pch.h"

#include "Core/Base/expected.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/BankAccount.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ParcelTracker.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/AuctionHouse.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/PlayerStall.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShoppingBasket.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/NPCGuild.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCommerce )
using namespace sw;

namespace
{
    /** @struct ParcelTrackerTestAccess @brief `ParcelTracker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ParcelTrackerTestAccess
    {
        static constexpr const utf8* kComputeFee = "computeFee";

        static optional<int64> computeFee( const ParcelTracker& self, int32 distance, bool bLinked ) { return test::ReflectedMethod<optional<int64>( int32, bool )>::call( self, kComputeFee, distance, bLinked ); }
    };
} // namespace

// CommerceTest — 장바구니 · 물물 교환 · 교체 진열 · 창고 · 은행 · 택배 · 배달 의뢰 · 노점의 규칙(nogpu).

namespace
{
    constexpr const utf8* kItemXML = R"(<ItemCatalog>
  <Item id="potion" name="Potion" category="Food" maxStack="10" value="20"/>
  <Item id="sword" name="Sword" category="Weapon" maxStack="1" value="10"/>
  <Item id="gem" name="Gem" category="Loot" maxStack="1" value="100"/>
  <Item id="potion_2" name="Sample Potion" category="Food" maxStack="10"/>
  <Item id="sigil" name="Sigil" category="Loot" maxStack="1" value="10" bound="true"/>
</ItemCatalog>)";

    constexpr const utf8* kShopXML = R"(<ShopCatalog>
  <Shop id="shelf" currency="Gold" buybackLimit="0" rotationSize="3" rotationDays="1">
    <Stock item="potion" price="20" count="3"/>
    <Stock item="sword" price="30" count="5"/>
    <Stock item="gem" price="200" count="1"/>
    <Stock item="potion_2" price="1"/>
  </Shop>
  <Shop id="barter" currency="Gold" buybackLimit="0">
    <Stock item="potion" price="20" count="3"/>
    <Stock item="sword" price="0" count="2"><Cost item="potion" count="1"/></Stock>
  </Shop>
</ShopCatalog>)";

    struct CommerceFixture
    {
        sw::ItemCatalog _items;
        sw::ShopCatalog _shops;
        sw::Wallet      _wallet;

        CommerceFixture()
            : _items{}
            , _shops{}
            , _wallet{}
        {
            SW_EXPECT_TRUE( _items.loadFromDetachedText( kItemXML, "CommerceTest" ) );
            SW_EXPECT_TRUE( _shops.loadFromDetachedText( kShopXML, "CommerceTest" ) );
            _wallet.add( gold(), 100 );
        }

        static sw::hashed_string gold() { return sw::hashed_string( "Gold" ); }
        static sw::hashed_string name( const utf8* pName ) { return sw::hashed_string( pName ); }

        static sw::InventorySlot stack( const utf8* pItemID, int32 count )
        {
            sw::InventorySlot slot;
            slot._itemID = sw::hashed_string( pItemID );
            slot._count  = count;
            return slot;
        }
    };
} // namespace

SW_TEST_CASE( CommerceTest, CartIsAllOrNothingAndBarterConsumesMaterial )
{
    CommerceFixture fixture;
    sw::ShopManager shop{ fixture._shops, fixture._items };
    sw::Inventory   bag{ fixture._items, 4 };
    const auto      barter = CommerceFixture::name( "barter" );

    // 재료가 없으면 장바구니의 다른 줄도 사지 않는다
    const sw::vector<sw::ItemStack> listNoMaterial{
        { sw::CatalogKey<sw::ItemDef>{ CommerceFixture::name( "sword" ) }, 1 }
    };
    SW_EXPECT_TRUE( shop.buyCart( barter, listNoMaterial, fixture._wallet, bag ) == sw::ShopResult::MissingMaterial );
    SW_EXPECT_EQUAL( 2, shop.getStockCount( barter, CommerceFixture::name( "sword" ) ) );

    const sw::vector<sw::ItemStack> listTooMany{
        {sw::CatalogKey<sw::ItemDef>{ CommerceFixture::name( "potion" ) }, 2},
        {sw::CatalogKey<sw::ItemDef>{ CommerceFixture::name( "potion" ) }, 2}
    };
    SW_EXPECT_TRUE( shop.buyCart( barter, listTooMany, fixture._wallet, bag ) == sw::ShopResult::OutOfStock );
    SW_EXPECT_EQUAL( 100, fixture._wallet.getBalance( CommerceFixture::gold() ) );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( CommerceFixture::name( "potion" ) ) );

    int64                           paid = 0;
    const sw::vector<sw::ItemStack> listPotion{
        { sw::CatalogKey<sw::ItemDef>{ CommerceFixture::name( "potion" ) }, 2 }
    };
    SW_EXPECT_TRUE( shop.buyCart( barter, listPotion, fixture._wallet, bag, &paid ) == sw::ShopResult::Ok );
    SW_EXPECT_EQUAL( 40, paid );
    SW_EXPECT_TRUE( shop.buyCart( barter, listNoMaterial, fixture._wallet, bag ) == sw::ShopResult::Ok );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "potion" ) ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "sword" ) ) );
    SW_EXPECT_EQUAL( 60, fixture._wallet.getBalance( CommerceFixture::gold() ) );
}

SW_TEST_CASE( CommerceTest, StatDeltaComparesWornAndOfferedItem )
{
    sw::ItemCatalog items;
    SW_EXPECT_TRUE( items.loadFromDetachedText( R"(<ItemCatalog>
  <Item id="sword_old" slot="MainHand"><Stats attack="4" speed="1"/></Item>
  <Item id="sword_new" slot="MainHand"><Stats attack="7"/></Item>
</ItemCatalog>)",
                                                "CommerceTest" ) );
    const sw::ItemDef* const pWorn    = items.find( sw::hashed_string( "sword_old" ) );
    const sw::ItemDef* const pOffered = items.find( sw::hashed_string( "sword_new" ) );
    SW_ASSERT( pWorn != nullptr && pOffered != nullptr );
    const sw::string delta = pOffered->describeStatDelta( pWorn );
    SW_EXPECT_TRUE( delta.find( "attack +3" ) != sw::string::npos );
    SW_EXPECT_TRUE( delta.find( "speed -1" ) != sw::string::npos );
    SW_EXPECT_TRUE( pOffered->describeStatDelta( pOffered ).empty() );
}

SW_TEST_CASE( CommerceTest, NPCGuildRanksUpByCommissionAndKeepsItemsWhenShort )
{
    CommerceFixture     fixture;
    sw::Inventory       bag{ fixture._items, 4 };
    sw::NPCGuild::Rules rules{};
    rules._currency             = CommerceFixture::gold();
    rules._commissionItem       = CommerceFixture::name( "potion" );
    rules._joinFee              = 10;
    rules._commissionCount      = 2;
    rules._commissionReputation = 10;
    rules._commissionReward     = 5;
    rules._rankStep             = 10;
    rules._maxRank              = 1;
    rules._discountPerRank      = 10;
    sw::NPCGuild guild{ rules };
    SW_EXPECT_TRUE( guild.turnIn( bag, fixture._wallet ) == sw::NPCGuildResult::NotMember );
    SW_EXPECT_TRUE( guild.join( fixture._wallet ) == sw::NPCGuildResult::Ok );
    SW_EXPECT_EQUAL( 1, bag.addItem( CommerceFixture::name( "potion" ), 1 ) );
    SW_EXPECT_TRUE( guild.turnIn( bag, fixture._wallet ) == sw::NPCGuildResult::MissingItem );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "potion" ) ) );
    SW_EXPECT_EQUAL( 3, bag.addItem( CommerceFixture::name( "potion" ), 3 ) );
    SW_EXPECT_TRUE( guild.turnIn( bag, fixture._wallet ) == sw::NPCGuildResult::Ok );
    SW_EXPECT_TRUE( guild.turnIn( bag, fixture._wallet ) == sw::NPCGuildResult::Ok );
    SW_EXPECT_EQUAL( 1, guild.getRank() );
    SW_EXPECT_EQUAL( 10, guild.getReputation() );
    SW_EXPECT_EQUAL( 10, guild.getDiscountPercent() );
    SW_EXPECT_EQUAL( 100, fixture._wallet.getBalance( CommerceFixture::gold() ) );
}

SW_TEST_CASE( CommerceTest, NPCGuildStateRefusesCorruptMemberFlag )
{
    sw::NPCGuild guild{ sw::NPCGuild::Rules{} };
    sw::Archive  written;
    guild.writeState( written );

    sw::vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    bytes[bytes.size() - sizeof( int32 ) - 1] = 2; // 가입 깃발(평판 int32 바로 앞)
    sw::Archive corrupt( bytes.data(), bytes.size() );
    SW_EXPECT_FALSE( guild.readState( corrupt ) );
}

SW_TEST_CASE( CommerceTest, BarterBelowSellValueClosesShop )
{
    CommerceFixture fixture;
    sw::ShopCatalog shops;
    // 포션(되파는 값 10) 하나로 사는 gem 은 50 에 되팔리므로 열지 않는다
    SW_EXPECT_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="leak" currency="Gold" buybackLimit="0">
  <Stock item="gem" price="0"><Cost item="potion" count="1"/></Stock>
</Shop></ShopCatalog>)",
                                                "CommerceTest" ) );
    SW_EXPECT_LOG( "Shop.StockBelowSellPrice" );
    sw::ShopManager shop{ shops, fixture._items };
    SW_EXPECT_TRUE( shop.findRuntime( CommerceFixture::name( "leak" ) ) == nullptr );
}

/** @brief [CommerceTest] 할인은 조건(점원 호감 단계)이 맞을 때만 걸리고, 가장 싼 할인으로도 되파는 값보다 싸게 파는 가게는 열지 않는다. */
SW_TEST_CASE( CommerceTest, TierDiscountAppliesOnlyWhenTheConditionHolds )
{
    CommerceFixture fixture;
    sw::ShopCatalog shops;
    SW_REQUIRE_TRUE( shops.loadFromDetachedText( R"(<ShopCatalog><Shop id="regular" currency="Gold" buybackLimit="0">
  <Discount requires="reputationTier(npc.merchant) >= 1" multiplier="0.75"/>
  <Stock item="potion" price="20"/>
</Shop></ShopCatalog>)",
                                                 "CommerceTest" ) );
    sw::ReputationCatalog friendship;
    SW_REQUIRE_TRUE( friendship.loadFromDetachedText( R"(<ReputationCatalog><Faction id="npc.merchant"><Tier name="Stranger" min="0"/><Tier name="Regular" min="10"/></Faction></ReputationCatalog>)", "CommerceTest" ) );
    sw::ReputationState reputation{ friendship };
    sw::GameplayContext context;
    context.set<sw::ReputationContextKey>( &reputation );
    sw::ShopManager shop{ shops, fixture._items };
    shop.setConditionContext( &context );
    const auto regular = CommerceFixture::name( "regular" );
    const auto potion  = CommerceFixture::name( "potion" );

    SW_EXPECT_EQUAL( 20, shop.computeBuyPrice( regular, potion ).value() );
    SW_EXPECT_EQUAL( 10, reputation.changeValue( CommerceFixture::name( "npc.merchant" ), 10 ) );
    SW_EXPECT_EQUAL( 15, shop.computeBuyPrice( regular, potion ).value() );

    // 되파는 값(20 × 0.5 = 10)보다 싸지는 할인은 조건이 안 맞아도 가게를 열지 않는다
    sw::ShopCatalog cheap;
    SW_REQUIRE_TRUE( cheap.loadFromDetachedText( R"(<ShopCatalog><Shop id="leak" currency="Gold" buybackLimit="0"><Discount requires="reputationTier(npc.merchant) >= 1" multiplier="0.25"/><Stock item="potion" price="20"/></Shop></ShopCatalog>)",
                                                 "CommerceTest" ) );
    SW_EXPECT_LOG( "Shop.StockBelowSellPrice" );
    sw::ShopManager closed{ cheap, fixture._items };
    SW_EXPECT_TRUE( closed.findRuntime( CommerceFixture::name( "leak" ) ) == nullptr );
}

SW_TEST_CASE( CommerceTest, RotationIsDeterministicAndSurvivesState )
{
    CommerceFixture fixture;
    sw::ShopManager shop{ fixture._shops, fixture._items };
    const auto      shelf = CommerceFixture::name( "shelf" );
    const auto      gem   = CommerceFixture::name( "gem" );

    // 가게 id "shelf" 의 첫 회차는 셋째 항목이, 둘째 회차는 넷째 항목이 빠진다
    SW_EXPECT_FALSE( shop.isOnDisplay( shelf, gem ) );
    SW_EXPECT_TRUE( shop.isOnDisplay( shelf, CommerceFixture::name( "potion_2" ) ) );
    sw::Inventory bag{ fixture._items, 4 };
    SW_EXPECT_TRUE( shop.buy( shelf, gem, 1, fixture._wallet, bag ) == sw::ShopResult::NotOnDisplay );
    shop.advanceDay();
    SW_EXPECT_TRUE( shop.isOnDisplay( shelf, gem ) );
    SW_EXPECT_FALSE( shop.isOnDisplay( shelf, CommerceFixture::name( "potion_2" ) ) );

    sw::Archive archive;
    shop.writeState( archive );
    archive.setReadModeAndResetPosition( true );
    sw::ShopManager restored{ fixture._shops, fixture._items };
    SW_REQUIRE_TRUE( restored.readState( archive ) );
    SW_EXPECT_TRUE( restored.isOnDisplay( shelf, gem ) );
}

SW_TEST_CASE( CommerceTest, BasketShowsShelfMinusPickedUntilCheckout )
{
    CommerceFixture    fixture;
    sw::ShopManager    shop{ fixture._shops, fixture._items };
    sw::Inventory      bag{ fixture._items, 4 };
    sw::ShoppingBasket basket{ CommerceFixture::name( "barter" ) };
    const auto         potion = CommerceFixture::name( "potion" );

    SW_EXPECT_TRUE( basket.pick( shop, potion, 2 ) );
    SW_EXPECT_FALSE( basket.pick( shop, potion, 2 ) );
    SW_EXPECT_EQUAL( 1, basket.getDisplayedCount( shop, potion ) );
    SW_EXPECT_EQUAL( 3, shop.getStockCount( CommerceFixture::name( "barter" ), potion ) );
    SW_EXPECT_TRUE( basket.returnItem( potion, 1 ) );
    SW_EXPECT_TRUE( basket.checkout( shop, fixture._wallet, bag ) == sw::ShopResult::Ok );
    SW_EXPECT_EQUAL( 0, basket.getPickedCount( potion ) );
    SW_EXPECT_EQUAL( 2, basket.getDisplayedCount( shop, potion ) );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( potion ) );
}

SW_TEST_CASE( CommerceTest, UnpaidBasketSurvivesState )
{
    CommerceFixture    fixture;
    sw::ShopManager    shop{ fixture._shops, fixture._items };
    sw::ShoppingBasket basket{ CommerceFixture::name( "barter" ) };
    const auto         potion = CommerceFixture::name( "potion" );
    SW_REQUIRE_TRUE( basket.pick( shop, potion, 2 ) );

    sw::Archive archive;
    basket.writeState( archive );
    archive.setReadModeAndResetPosition( true );
    sw::ShoppingBasket restored{ CommerceFixture::name( "barter" ) };
    SW_REQUIRE_TRUE( restored.readState( archive ) );
    SW_EXPECT_EQUAL( 2, restored.getPickedCount( potion ) );
    SW_EXPECT_EQUAL( 1, restored.getDisplayedCount( shop, potion ) );
}

SW_TEST_CASE( CommerceTest, BoundItemStaysOutOfParcelAndStall )
{
    CommerceFixture                  fixture;
    sw::ParcelTracker::DeliveryRules rates{};
    rates._currency = CommerceFixture::gold();
    rates._baseFee  = 5;
    sw::ParcelTracker      board{ rates };
    sw::PlayerStall::Rules desc{};
    desc._currency = CommerceFixture::gold();
    sw::PlayerStall stall{ fixture._items, desc };
    sw::Inventory   bag{ fixture._items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "sigil", 1 ) ) );

    SW_EXPECT_TRUE( board.send( bag, 0, 1, CommerceFixture::name( "Town" ), CommerceFixture::name( "Harbor" ), 1, true, false, fixture._wallet ) == sw::DeliveryResult::Bound );
    SW_EXPECT_TRUE( stall.list( bag, 0, 1, 10 ) == sw::MarketResult::Bound );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "sigil" ) ) );
    SW_EXPECT_EQUAL( 100, fixture._wallet.getBalance( CommerceFixture::gold() ) );
    SW_EXPECT_TRUE( board.getParcels().empty() );
    SW_EXPECT_TRUE( stall.getListings().empty() );
}

SW_TEST_CASE( CommerceTest, DebtDoesNotBlockFreeClaimOrBarter )
{
    CommerceFixture                  fixture;
    sw::ShopManager                  shop{ fixture._shops, fixture._items };
    sw::ParcelTracker::DeliveryRules rates{};
    sw::StorageVault::Desc           vaultDesc{};
    rates._currency        = CommerceFixture::gold();
    vaultDesc._slotsPerTab = 2;
    sw::ParcelTracker board{ rates };
    sw::StorageVault  vault{ fixture._items, vaultDesc };
    sw::Inventory     bag{ fixture._items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "gem", 1 ) ) );
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "potion", 1 ) ) );
    int32 parcelID = 0;
    SW_REQUIRE_TRUE( board.send( bag, 0, 1, CommerceFixture::name( "Town" ), CommerceFixture::name( "Harbor" ), 0, true, false, fixture._wallet, &parcelID ) == sw::DeliveryResult::Ok );
    board.advanceDay();
    SW_REQUIRE_TRUE( fixture._wallet.charge( CommerceFixture::gold(), 150 ) );

    SW_EXPECT_TRUE( fixture._wallet.canAfford( CommerceFixture::gold(), 0 ) );
    SW_EXPECT_FALSE( fixture._wallet.canAfford( CommerceFixture::gold(), 1 ) );
    SW_EXPECT_TRUE( sw::Wallet::isCovered( -50, 0 ) ); // 상점 화면도 이 판정이다
    SW_EXPECT_TRUE( board.claim( parcelID, CommerceFixture::name( "Harbor" ), vault, fixture._wallet ) == sw::DeliveryResult::Ok );
    const sw::vector<sw::ItemStack> listBarter{
        { sw::CatalogKey<sw::ItemDef>{ CommerceFixture::name( "sword" ) }, 1 }
    };
    SW_EXPECT_TRUE( shop.buyCart( CommerceFixture::name( "barter" ), listBarter, fixture._wallet, bag ) == sw::ShopResult::Ok );
    SW_EXPECT_TRUE( shop.buy( CommerceFixture::name( "barter" ), CommerceFixture::name( "potion" ), 1, fixture._wallet, bag ) == sw::ShopResult::NotEnoughMoney );
    SW_EXPECT_EQUAL( -50, fixture._wallet.getBalance( CommerceFixture::gold() ) );
}

SW_TEST_CASE( CommerceTest, VaultDepositWithdrawExpandAndState )
{
    CommerceFixture        fixture;
    sw::StorageVault::Desc desc{};
    desc._currency    = CommerceFixture::gold();
    desc._tabPrice    = 60;
    desc._slotsPerTab = 1;
    desc._maxTabs     = 2;
    sw::StorageVault vault{ fixture._items, desc };
    sw::Inventory    bag{ fixture._items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "sword", 1 ) ) );
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "gem", 1 ) ) );

    SW_EXPECT_TRUE( vault.deposit( bag, 0, 1 ) == sw::StorageResult::Ok );
    SW_EXPECT_TRUE( vault.deposit( bag, 1, 1 ) == sw::StorageResult::NoRoom );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "gem" ) ) );
    SW_EXPECT_TRUE( vault.buyTab( fixture._wallet ) == sw::StorageResult::Ok );
    SW_EXPECT_TRUE( vault.buyTab( fixture._wallet ) == sw::StorageResult::TabLimit );
    SW_EXPECT_TRUE( vault.deposit( bag, 1, 1 ) == sw::StorageResult::Ok );
    SW_EXPECT_EQUAL( 40, fixture._wallet.getBalance( CommerceFixture::gold() ) );

    sw::Archive archive;
    vault.writeState( archive );
    archive.setReadModeAndResetPosition( true );
    sw::StorageVault restored{ fixture._items, desc };
    SW_REQUIRE_TRUE( restored.readState( archive ) );
    SW_EXPECT_EQUAL( 2, restored.getTabCount() );
    SW_EXPECT_TRUE( restored.withdraw( bag, 1, 0, 1 ) == sw::StorageResult::Ok );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "gem" ) ) );
}

SW_TEST_CASE( CommerceTest, BankInterestLoanLimitAndRepay )
{
    CommerceFixture        fixture;
    sw::BankAccount::Rules terms{};
    terms._currency    = CommerceFixture::gold();
    terms._loanLimit   = 100;
    terms._depositRate = 1000;
    terms._loanRate    = 200;
    sw::BankAccount account{ terms };

    SW_EXPECT_TRUE( account.deposit( fixture._wallet, 101 ) == sw::BankResult::NotEnoughMoney );
    SW_EXPECT_TRUE( account.deposit( fixture._wallet, 100 ) == sw::BankResult::Ok );
    SW_EXPECT_TRUE( account.borrow( fixture._wallet, 101 ) == sw::BankResult::OverLoanLimit );
    SW_EXPECT_TRUE( account.borrow( fixture._wallet, 50 ) == sw::BankResult::Ok );
    account.advanceDay();
    SW_EXPECT_EQUAL( 110, account.getSavings() );
    SW_EXPECT_EQUAL( 51, account.getDebt() ); // 대출 이자는 올림
    SW_EXPECT_TRUE( account.withdraw( fixture._wallet, 10 ) == sw::BankResult::Ok );
    SW_EXPECT_TRUE( account.repay( fixture._wallet, 1000 ) == sw::BankResult::Ok );
    SW_EXPECT_EQUAL( 0, account.getDebt() );
    SW_EXPECT_EQUAL( 9, fixture._wallet.getBalance( CommerceFixture::gold() ) );
    SW_EXPECT_TRUE( account.repay( fixture._wallet, 1 ) == sw::BankResult::NoDebt );
}

SW_TEST_CASE( CommerceTest, ParcelFeeTravelAndReturn )
{
    CommerceFixture                  fixture;
    sw::ParcelTracker::DeliveryRules rates{};
    rates._currency       = CommerceFixture::gold();
    rates._baseFee        = 5;
    rates._feePerDistance = 1;
    rates._holdDays       = 1;
    sw::ParcelTracker      board{ rates };
    sw::StorageVault::Desc desc{};
    desc._slotsPerTab = 2;
    sw::StorageVault vault{ fixture._items, desc };
    sw::Inventory    bag{ fixture._items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "gem", 1 ) ) );
    const auto town   = CommerceFixture::name( "Town" );
    const auto harbor = CommerceFixture::name( "Harbor" );

    SW_EXPECT_EQUAL( 7, ParcelTrackerTestAccess::computeFee( board, 2, true ).value() );
    SW_EXPECT_EQUAL( 21, ParcelTrackerTestAccess::computeFee( board, 2, false ).value() );
    SW_EXPECT_FALSE( ParcelTrackerTestAccess::computeFee( board, -1, true ).has_value() );
    int32 parcelID = 0;
    SW_EXPECT_TRUE( board.send( bag, 0, 1, town, harbor, 2, true, true, fixture._wallet, &parcelID ) == sw::DeliveryResult::Ok );
    SW_EXPECT_EQUAL( 100, fixture._wallet.getBalance( CommerceFixture::gold() ) ); // 착불
    SW_EXPECT_TRUE( board.claim( parcelID, harbor, vault, fixture._wallet ) == sw::DeliveryResult::InTransit );
    for ( int32 day = 0; day < 4; ++day )
    {
        board.advanceDay(); // 이틀 가고, 하루 기다리고, 다음 날 반송한다
    }
    SW_EXPECT_TRUE( board.claim( parcelID, harbor, vault, fixture._wallet ) == sw::DeliveryResult::NotHere );
    board.advanceDay();
    board.advanceDay();

    sw::Archive archive;
    board.writeState( archive );
    archive.setReadModeAndResetPosition( true );
    sw::ParcelTracker restored{ rates };
    SW_REQUIRE_TRUE( restored.readState( archive ) );
    SW_EXPECT_TRUE( restored.claim( parcelID, town, vault, fixture._wallet ) == sw::DeliveryResult::Ok );
    SW_EXPECT_EQUAL( 100, fixture._wallet.getBalance( CommerceFixture::gold() ) ); // 반송은 착불이 없다
    SW_EXPECT_EQUAL( 1, vault.getItemCount( CommerceFixture::name( "gem" ) ) );
}

SW_TEST_CASE( CommerceTest, JobPaysByCargoConditionAndExpires )
{
    CommerceFixture              fixture;
    sw::DeliveryContract::JobDef job{};
    job._destination = CommerceFixture::name( "Harbor" );
    job._currency    = CommerceFixture::gold();
    job._reward      = 20;
    job._daysLimit   = 1;
    sw::DeliveryContract contract;
    int64                paid = 0;

    SW_EXPECT_TRUE( contract.accept( job ) == sw::DeliveryResult::Ok );
    SW_EXPECT_TRUE( contract.accept( job ) == sw::DeliveryResult::Busy );
    contract.damage( 0.25f );
    SW_EXPECT_TRUE( contract.complete( CommerceFixture::name( "Town" ), fixture._wallet, paid ) == sw::DeliveryResult::NotHere );
    SW_EXPECT_TRUE( contract.complete( job._destination, fixture._wallet, paid ) == sw::DeliveryResult::Ok );
    SW_EXPECT_EQUAL( 15, paid );

    SW_EXPECT_TRUE( contract.accept( job ) == sw::DeliveryResult::Ok );
    contract.advanceDay();
    contract.advanceDay();
    SW_EXPECT_TRUE( contract.complete( job._destination, fixture._wallet, paid ) == sw::DeliveryResult::Expired );
    SW_EXPECT_FALSE( contract.isActive() );
    SW_EXPECT_EQUAL( 115, fixture._wallet.getBalance( CommerceFixture::gold() ) );
}

SW_TEST_CASE( CommerceTest, JobCargoTravelsAndRunningDamagesIt )
{
    CommerceFixture              fixture;
    sw::DeliveryContract::JobDef job{};
    job._destination = CommerceFixture::name( "Harbor" );
    job._currency    = CommerceFixture::gold();
    job._reward      = 20;
    job._distance    = 8.0f;
    sw::DeliveryCarrierDef carrier{};
    carrier._name      = CommerceFixture::name( "Cart" );
    carrier._walkSpeed = 2.0f;
    carrier._runSpeed  = 4.0f;
    carrier._runImpact = 0.125f;
    sw::DeliveryContract contract;
    int64                paid = 0;

    SW_EXPECT_TRUE( contract.load( carrier ) == sw::DeliveryResult::NoContract );
    SW_EXPECT_TRUE( contract.accept( job ) == sw::DeliveryResult::Ok );
    contract.setMovement( sw::DeliveryMovement::Walk ); // 싣기 전에는 움직이지 않는다
    contract.advance( sw::GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 0.0f, contract.getProgress(), 1e-4f );
    SW_EXPECT_TRUE( contract.complete( job._destination, fixture._wallet, paid ) == sw::DeliveryResult::InTransit );
    SW_EXPECT_TRUE( contract.load( carrier ) == sw::DeliveryResult::Ok );
    SW_EXPECT_TRUE( contract.load( carrier ) == sw::DeliveryResult::Busy );
    contract.setMovement( sw::DeliveryMovement::Walk );
    contract.advance( sw::GameSeconds{ 2.0f } ); // 4 m, 화물은 그대로다
    SW_EXPECT_NEAR( 0.5f, contract.getProgress(), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, contract.getCondition(), 1e-4f );
    contract.setMovement( sw::DeliveryMovement::Run );
    contract.advance( sw::GameSeconds{ 5.0f } ); // 남은 4 m 만 간다: 4 × 0.125 = 0.5 가 깎인다
    SW_EXPECT_NEAR( 0.5f, contract.getCondition(), 1e-4f );
    SW_EXPECT_TRUE( contract.complete( job._destination, fixture._wallet, paid ) == sw::DeliveryResult::Ok );
    SW_EXPECT_EQUAL( 10, paid );
}

SW_TEST_CASE( CommerceTest, StallSellsAtValueAndExpiresOverpriced )
{
    CommerceFixture        fixture;
    sw::PlayerStall::Rules desc{};
    desc._currency          = CommerceFixture::gold();
    desc._maxListings       = 2;
    desc._commissionPercent = 10;
    desc._expiryDays        = 2;
    sw::PlayerStall stall{ fixture._items, desc };
    sw::Inventory   bag{ fixture._items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "potion", 2 ) ) );

    SW_EXPECT_TRUE( stall.list( bag, 0, 1, 20 ) == sw::MarketResult::Ok );
    SW_EXPECT_TRUE( stall.list( bag, 0, 1, 40 ) == sw::MarketResult::Ok ); // 시세의 두 배는 안 팔린다
    stall.advanceDay();
    SW_EXPECT_EQUAL( 18, stall.getEarnings() );

    sw::Archive archive;
    stall.writeState( archive );
    archive.setReadModeAndResetPosition( true );
    sw::PlayerStall restored{ fixture._items, desc };
    SW_REQUIRE_TRUE( restored.readState( archive ) );
    restored.advanceDay();
    SW_EXPECT_TRUE( restored.getListings().empty() );
    SW_EXPECT_TRUE( restored.reclaim( bag ) == sw::MarketResult::Ok );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "potion" ) ) );
    SW_EXPECT_TRUE( restored.collect( fixture._wallet ) == sw::MarketResult::Ok );
    SW_EXPECT_EQUAL( 118, fixture._wallet.getBalance( CommerceFixture::gold() ) );
}

SW_TEST_CASE( CommerceTest, AuctionEscrowsBidsAndSettlesByMail )
{
    CommerceFixture         fixture;
    sw::AuctionHouse::Rules rules{};
    rules._currency             = CommerceFixture::gold();
    rules._maxListingsPerSeller = 2;
    rules._durationDays         = 2;
    rules._depositPercent       = 10;
    rules._commissionPercent    = 10;
    rules._historyLimit         = 4;
    sw::AuctionHouse auction{ fixture._items, rules };
    sw::Inventory    bag{ fixture._items, 4 };
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "sword", 1 ) ) );
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "gem", 1 ) ) );
    SW_REQUIRE_TRUE( bag.addStack( CommerceFixture::stack( "sigil", 1 ) ) );
    const sw::hashed_string player = CommerceFixture::name( "Player" );
    const sw::hashed_string npc    = CommerceFixture::name( "Npc" );
    const sw::hashed_string second = CommerceFixture::name( "Second" );
    sw::Wallet              npcWallet;
    sw::Wallet              secondWallet;
    npcWallet.add( CommerceFixture::gold(), 100 );
    secondWallet.add( CommerceFixture::gold(), 100 );

    int32 swordID = 0;
    SW_EXPECT_TRUE( auction.list( player, bag, fixture._wallet, 2, 1, 20, 0 ) == sw::MarketResult::Bound );
    SW_EXPECT_TRUE( auction.list( player, bag, fixture._wallet, 0, 1, 20, 19 ) == sw::MarketResult::InvalidPrice );
    SW_REQUIRE_TRUE( auction.list( player, bag, fixture._wallet, 0, 1, 20, 50, &swordID ) == sw::MarketResult::Ok );
    SW_EXPECT_EQUAL( 98, fixture._wallet.getBalance( CommerceFixture::gold() ) );
    SW_EXPECT_EQUAL( 50, auction.findCheapestBuyout( CommerceFixture::name( "sword" ) ) );

    SW_EXPECT_TRUE( auction.bid( player, fixture._wallet, swordID, 30 ) == sw::MarketResult::OwnListing );
    SW_EXPECT_TRUE( auction.bid( npc, npcWallet, swordID, 19 ) == sw::MarketResult::BidTooLow );
    SW_EXPECT_TRUE( auction.bid( npc, npcWallet, swordID, 20 ) == sw::MarketResult::Ok );
    SW_EXPECT_TRUE( auction.cancel( player, swordID ) == sw::MarketResult::HasBids );
    SW_EXPECT_TRUE( auction.bid( second, secondWallet, swordID, 20 ) == sw::MarketResult::BidTooLow );
    SW_EXPECT_TRUE( auction.bid( second, secondWallet, swordID, 21 ) == sw::MarketResult::Ok );
    SW_EXPECT_TRUE( auction.claim( npc, npcWallet, bag ) == sw::MarketResult::Ok );
    SW_EXPECT_EQUAL( 100, npcWallet.getBalance( CommerceFixture::gold() ) ); // 밀린 입찰금은 돌려받는다

    auction.advanceDay();
    auction.advanceDay();
    SW_EXPECT_TRUE( auction.getListings().empty() );
    SW_EXPECT_EQUAL( 21, auction.computeAveragePrice( CommerceFixture::name( "sword" ) ) );
    SW_EXPECT_TRUE( auction.claim( player, fixture._wallet, bag ) == sw::MarketResult::Ok );
    SW_EXPECT_EQUAL( 119, fixture._wallet.getBalance( CommerceFixture::gold() ) ); // 21 - 수수료 2 + 보증금 2

    // 유찰 — 저장을 지나 돌려받고 보증금은 잃는다
    SW_REQUIRE_TRUE( auction.list( player, bag, fixture._wallet, 1, 1, 100, 0 ) == sw::MarketResult::Ok );
    sw::Archive archive;
    auction.writeState( archive );
    archive.setReadModeAndResetPosition( true );
    sw::AuctionHouse restored{ fixture._items, rules };
    SW_REQUIRE_TRUE( restored.readState( archive ) );
    restored.advanceDay();
    restored.advanceDay();
    SW_EXPECT_EQUAL( 1, restored.countMail( player ) );
    SW_EXPECT_TRUE( restored.claim( player, fixture._wallet, bag ) == sw::MarketResult::Ok );
    SW_EXPECT_EQUAL( 1, bag.getItemCount( CommerceFixture::name( "gem" ) ) );
    SW_EXPECT_EQUAL( 109, fixture._wallet.getBalance( CommerceFixture::gold() ) );
}

SW_TEST_FILE_END()
