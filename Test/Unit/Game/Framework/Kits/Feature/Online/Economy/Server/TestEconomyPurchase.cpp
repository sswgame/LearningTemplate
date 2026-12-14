// EconomyPurchaseTest — 구매 저장 규칙(메모리 저장소): 가상 화폐 가격은 재원(무상 → 유상) 순서로 나눠 내고, 같은 멱등 키로 다시 사면 원장이 한 번만 움직이며,
// 계정당 한도 · 잔액 부족 · 판매 기간 밖은 아무것도 바꾸지 않는다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDeliveryRecord.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestEconomyPurchase )

using namespace sw;

namespace
{
    constexpr uint64           kBuyer = 42;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };

    const utf8* const kCurrencyXML = R"(<CurrencyCatalog>
  <Currency id="cur.gold"/>
  <Currency id="cur.gem_free"/>
  <Currency id="cur.gem_paid" paid="true"/>
  <Currency id="cur.gem"><Funding asset="cur.gem_free"/><Funding asset="cur.gem_paid"/></Currency>
</CurrencyCatalog>)";

    const utf8* const kOfferXML = R"(<OfferCatalog>
  <Offer id="starter_pack" limit="1">
    <Price currency="cur.gem" amount="100"/>
    <Grant asset="item.sword" amount="1"/>
    <Grant asset="cur.gold" amount="500"/>
  </Offer>
  <Offer id="castle">
    <Price currency="cur.gem" amount="100000"/>
    <Grant asset="item.castle" amount="1"/>
  </Offer>
  <Offer id="expired" endMs="1000">
    <Price currency="cur.gold" amount="1"/>
    <Grant asset="item.hat" amount="1"/>
  </Offer>
</OfferCatalog>)";

    /** @brief 계정에 발행합니다. 분개 키는 자산 · 양으로 만든다(같은 키면 원장이 재생으로 막는다). */
    void grant( MemoryServiceDatabase& database, string_view assetID, int64 amount )
    {
        LedgerTransferRequest request{ test::OpenLedgerPolicy::get() };
        request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kBuyer ), LedgerAssetID::parseOrEmpty( assetID ), amount );
        StringBuilder<constant::buffer::kMax128> journalKey;
        journalKey.appendFormat( "test/grant/%#/%#", assetID, amount );
        request._journalKey = string( journalKey.view() );
        request._reason     = "test.grant";
        LedgerTransferResult result;
        SW_EXPECT_TRUE( Ledger::executeTransfer( database, request, result ) == LedgerResult::Ok );
    }

    int64 getBalanceOf( MemoryServiceDatabase& database, string_view assetID ) { return test::LedgerTestUtil::readAccountBalance( database, kBuyer, assetID ); }

    EconomyServiceResult buy( MemoryServiceDatabase& database, const CurrencyCatalog& currencies, const OfferCatalog& offers, string_view offerID, uint64 idempotencyLow )
    {
        EconomyPurchaseInput input;
        input._offerID    = string( offerID );
        input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, idempotencyLow );
        input._accountID  = kBuyer;
        input._now        = kNow;
        EconomyPurchaseReply reply;
        return EconomyStoreLogic::purchase( database, currencies, offers, input, reply );
    }

    struct Fixture
    {
        MemoryServiceDatabase database;
        CurrencyCatalog       currencies;
        OfferCatalog          offers;

        Fixture()
        {
            SW_EXPECT_TRUE( currencies.loadFromDetachedText( kCurrencyXML, "test" ) );
            SW_EXPECT_TRUE( offers.loadFromDetachedText( kOfferXML, "test" ) );
            grant( database, "cur.gem_free", 30 );
            grant( database, "cur.gem_paid", 100 );
        }
    };
} // namespace

/** @brief [EconomyPurchaseTest] 가상 화폐 가격은 무상 재원부터 쓰고 모자란 만큼 유상에서 낸다 — 지급은 모두 들어온다 */
SW_TEST_CASE( EconomyPurchaseTest, VirtualPriceSpendsFreeFundsFirst )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gem_free" ), int64( 0 ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gem_paid" ), int64( 30 ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.sword" ), int64( 1 ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gold" ), int64( 500 ) );
}

/** @brief [EconomyPurchaseTest] 같은 멱등 키로 다시 보내면(응답을 잃은 재시도) 원장은 한 번만 움직이고, 다른 키의 두 번째 구매는 계정당 한도에 걸린다 */
SW_TEST_CASE( EconomyPurchaseTest, RetryIsIdempotentAndLimitHolds )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok );
    const uint64 hashAfterFirst = fixture.database.computeContentHash();
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok ); // 지난 결과를 돌려준다
    SW_EXPECT_EQUAL( fixture.database.computeContentHash(), hashAfterFirst );
    grant( fixture.database, "cur.gem_paid", 1000 ); // 잔액 부족이 아니라 한도에 걸리는지 본다
    const uint64 hashWithFunds = fixture.database.computeContentHash();
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 2 ) == EconomyResult::LimitReached );
    SW_EXPECT_EQUAL( fixture.database.computeContentHash(), hashWithFunds );
}

/** @brief [EconomyPurchaseTest] 응답을 잃은 재시도는 그사이 상품이 카탈로그에서 빠졌어도 지난 결과(Ok)를 받는다. 상품 · 판매 기간을 먼저 보면 이미 결제한 구매가 거절로 답한다 */
SW_TEST_CASE( EconomyPurchaseTest, ReplayComesBeforeOfferChecks )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok );
    const uint64 hashAfterFirst = fixture.database.computeContentHash();
    OfferCatalog withoutOffer;
    SW_REQUIRE_TRUE( withoutOffer.loadFromDetachedText( R"(<OfferCatalog><Offer id="other"><Price currency="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    EconomyPurchaseInput input;
    input._offerID    = "starter_pack";
    input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, 1 );
    input._accountID  = kBuyer;
    input._now        = kNow;
    EconomyPurchaseReply reply;
    SW_EXPECT_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, withoutOffer, input, reply ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( reply._bReplayed == SW_TRUE );
    SW_EXPECT_EQUAL( fixture.database.computeContentHash(), hashAfterFirst );
}

/** @brief [EconomyPurchaseTest] 영수증을 받는 서버의 원장 분개 보존이 환불 창보다 짧으면 기동 검사가 거절한다. 늦게 온 환불이 지워진 지급 분개를 찾지 못해 재화를 못 거둔다 */
SW_TEST_CASE( EconomyPurchaseTest, ShortJournalRetentionCannotServeRefunds )
{
    SW_EXPECT_FALSE( EconomyStoreLogic::isValidRefundRetention( 30 ) );
    SW_EXPECT_FALSE( EconomyStoreLogic::isValidRefundRetention( EconomyStoreLogic::kMinRefundJournalRetentionDays - 1 ) );
    SW_EXPECT_TRUE( EconomyStoreLogic::isValidRefundRetention( EconomyStoreLogic::kMinRefundJournalRetentionDays ) );
    SW_EXPECT_TRUE( EconomyStoreLogic::isValidRefundRetention( 0 ) ); // 지우지 않음
}

/** @brief [EconomyPurchaseTest] 결함: 깨진 구매 수 레코드를 0 으로 읽어 계정 한도가 다시 열렸다. 거절하고 아무것도 바꾸지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, UnreadablePurchaseCountRefusesPurchase )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    Fixture fixture;
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok );
    grant( fixture.database, "cur.gem_paid", 1000 );
    vector<ServiceRecord> listCount;
    SW_REQUIRE_TRUE( fixture.database.listRecords( EconomyStoreLogic::getPurchaseCountTable(), { "", "", 1 }, listCount ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listCount.size() );
    ServiceTransaction broken;
    ServiceStoreTestAccess::putBytes( broken, EconomyStoreLogic::getPurchaseCountTable(), listCount[0]._key, vector<uint8>{ uint8( 0xFF ) } ); // 끝나지 않은 가변 정수
    SW_REQUIRE_TRUE( fixture.database.commit( broken ) == ServiceStoreResult::Ok );
    const uint64 hashBroken = fixture.database.computeContentHash();
    SW_EXPECT_FALSE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 2 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( fixture.database.computeContentHash(), hashBroken );
}

/** @brief [EconomyPurchaseTest] 잔액이 모자라거나 판매 기간 밖이거나 모르는 상품이면 아무것도 바꾸지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, RefusalsChangeNothing )
{
    Fixture      fixture;
    const uint64 hashBefore = fixture.database.computeContentHash();
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "castle", 3 ).hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "expired", 4 ) == EconomyResult::NotOnSale );
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "no_such_offer", 5 ) == EconomyResult::UnknownOffer );
    SW_EXPECT_EQUAL( fixture.database.computeContentHash(), hashBefore );
}

/**
 * @brief [EconomyPurchaseTest] 상품 · 화폐 카탈로그는 원장 형식이 아닌 자산 id(대문자 · 빈 글 · 빠진 속성)를 읽는 자리에서 거절하고, 그런 행이 하나라도 있으면 파일째 받지 않는다
 * @details 틀린 행만 빼고 뜨면 가격표의 상품이 소리 없이 사라진다.
 */
SW_TEST_CASE( EconomyPurchaseTest, CatalogRejectsAssetIDsOutsideTheLedgerRule )
{
    SW_EXPECT_LOG( "OfferCatalog.LegAssetInvalid" );
    OfferCatalog offers;
    SW_EXPECT_FALSE( offers.loadFromDetachedText( R"(<OfferCatalog>
  <Offer id="good"><Price currency="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer>
  <Offer id="bad_grant"><Price currency="cur.gold" amount="1"/><Grant asset="Item.Hat" amount="1"/></Offer>
  <Offer id="bad_price"><Price currency="" amount="1"/><Grant asset="item.hat" amount="1"/></Offer>
  <Offer id="no_asset"><Price currency="cur.gold" amount="1"/><Grant amount="1"/></Offer>
</OfferCatalog>)",
                                                  "test" ) );
    SW_EXPECT_TRUE( offers.getOffers().empty() );

    SW_EXPECT_LOG( "CurrencyCatalog.FundingAssetInvalid" );
    CurrencyCatalog currencies;
    SW_EXPECT_FALSE( currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gem_paid"/><Currency id="cur.gem"><Funding asset="Cur.Gem_Paid"/></Currency></CurrencyCatalog>)", "test" ) );
    SW_EXPECT_TRUE( currencies.getCurrencies().empty() );
}

/**
 * @brief [EconomyPurchaseTest] 상품이 카탈로그에 없는 화폐(`cur.`) · 아이템(`item.`)을 지급하거나 값으로 받으면 기동 검사가 그 상품과 자산을 찾는다. 아이템 카탈로그가 없으면 아이템을 주는 상품은 모두 걸린다
 * @details 변이: 검사를 빼면 정의 없는 `cur.gem_paid` 가 상한 0 · 양도 가능 자산으로 발행되고, 정의 없는 `item.crown` 은 인벤토리에 비출 수 없는 잔액으로 남는다.
 */
SW_TEST_CASE( EconomyPurchaseTest, OfferWithUndefinedAssetFailsTheStartupCheck )
{
    CurrencyCatalog currencies;
    SW_REQUIRE_TRUE( currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gold"/></CurrencyCatalog>)", "test" ) );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="hat"/></ItemCatalog>)", "test" ) );
    OfferCatalog defined;
    SW_REQUIRE_TRUE( defined.loadFromDetachedText( R"(<OfferCatalog><Offer id="hat"><Price currency="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    SW_EXPECT_FALSE( defined.findUndefinedAsset( currencies, &items ).has_value() );
    SW_EXPECT_TRUE( defined.findUndefinedAsset( currencies, nullptr ).has_value() ); // 아이템 카탈로그 없이는 대조할 수 없다

    OfferCatalog undefinedGrant;
    SW_REQUIRE_TRUE( undefinedGrant.loadFromDetachedText(
        R"(<OfferCatalog><Offer id="gems"><Product store="apple" id="com.x.gem"/><Grant asset="cur.gem_paid" amount="100"/></Offer></OfferCatalog>)", "test" ) );
    const optional<string> description = undefinedGrant.findUndefinedAsset( currencies, &items );
    SW_REQUIRE_TRUE( description.has_value() );
    SW_EXPECT_TRUE( description->find( "gems" ) != string::npos && description->find( "cur.gem_paid" ) != string::npos );

    OfferCatalog undefinedPrice;
    SW_REQUIRE_TRUE( undefinedPrice.loadFromDetachedText( R"(<OfferCatalog><Offer id="hat"><Price currency="cur.gem" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    SW_EXPECT_TRUE( undefinedPrice.findUndefinedAsset( currencies, &items ).has_value() );

    OfferCatalog undefinedItem;
    SW_REQUIRE_TRUE( undefinedItem.loadFromDetachedText( R"(<OfferCatalog><Offer id="crown"><Price currency="cur.gold" amount="1"/><Grant asset="item.crown" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    const optional<string> itemDescription = undefinedItem.findUndefinedAsset( currencies, &items );
    SW_REQUIRE_TRUE( itemDescription.has_value() );
    SW_EXPECT_TRUE( itemDescription->find( "item.crown" ) != string::npos );
}

/**
 * @brief [EconomyPurchaseTest] 유료 화폐 행 하나가 틀리면(id 규칙 밖) 화폐 카탈로그 읽기가 실패한다
 * @details 그 행만 빼고 뜨면 정의 없는 자산이 되어 `isTransferable` 이 참 · 상한이 0(원장 상한)으로 읽힌다. 유료 재화가 계정 사이로 옮겨진다.
 */
SW_TEST_CASE( EconomyPurchaseTest, OneBrokenCurrencyRowFailsTheCatalog )
{
    SW_EXPECT_LOG( "CurrencyCatalog.CurrencyIdMustZ" );
    CurrencyCatalog currencies;
    SW_EXPECT_FALSE( currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gold"/><Currency id="Cur.Gem_Paid" paid="true"/></CurrencyCatalog>)", "test" ) );
    SW_EXPECT_TRUE( currencies.findCurrency( "cur.gold" ) == nullptr );
}

/** @brief [EconomyPurchaseTest] 계정 삭제 → 경제 키트에 그 계정의 구매 수 레코드 0(`econ_purchase`). 잔액은 탈퇴 정리가 원장에서 소각한다(감사 P0-7) */
SW_TEST_CASE( EconomyPurchaseTest, AccountDeletionErasesPurchaseCounts )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( 1, fixture.database.countRecords( EconomyStoreLogic::getPurchaseCountTable() ) );
    SW_REQUIRE_TRUE( EconomyStoreLogic::deleteAccount( fixture.database, kBuyer, UnixMilliseconds{ 0 } ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture.database.countRecords( EconomyStoreLogic::getPurchaseCountTable() ) );
}

SW_TEST_FILE_END()
