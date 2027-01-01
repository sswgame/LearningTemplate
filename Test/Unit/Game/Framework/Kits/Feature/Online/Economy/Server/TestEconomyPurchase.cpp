// EconomyPurchaseTest — 구매 저장 규칙(메모리 저장소): 가상 화폐 가격은 재원(무상 → 유상) 순서로 나눠 내고, 같은 멱등 키로 다시 사면 원장이 한 번만 움직이며,
// 계정당 한도 · 잔액 부족 · 판매 기간 밖은 아무것도 바꾸지 않는다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDeliveryRecord.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyMarketLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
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
    <Price asset="cur.gem" amount="100"/>
    <Grant asset="item.sword" amount="1"/>
    <Grant asset="cur.gold" amount="500"/>
  </Offer>
  <Offer id="castle">
    <Price asset="cur.gem" amount="100000"/>
    <Grant asset="item.castle" amount="1"/>
  </Offer>
  <Offer id="expired" endMs="1000">
    <Price asset="cur.gold" amount="1"/>
    <Grant asset="item.hat" amount="1"/>
  </Offer>
</OfferCatalog>)";

    /** @brief 계정에 발행합니다. 분개 키는 자산 · 양으로 만든다(같은 키면 원장이 재생으로 막는다). */
    void grant( MemoryServiceDatabase& database, string_view assetID, int64 amount )
    {
        StringBuilder<constant::buffer::kMax128> journalKey;
        journalKey.appendFormat( "test/grant/%#/%#", assetID, amount );
        test::LedgerTestUtil::grant( database, test::OpenLedgerPolicy::get(), kBuyer, assetID, amount, journalKey.view() );
    }

    int64 getBalanceOf( MemoryServiceDatabase& database, string_view assetID ) { return test::LedgerTestUtil::readAccountBalance( database, kBuyer, assetID ); }

    EconomyServiceResult buy( MemoryServiceDatabase& database, const CurrencyCatalog& currencies, const OfferCatalog& offers, string_view offerID, uint64 idempotencyLow )
    {
        EconomyStoreLogic::PurchaseInput input;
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

    constexpr uint64 kOtherAccount = 43;

    /** @brief 칸 1 개에서 시작해 100 골드로 한 번(1 칸) 늘리는 창고 정책입니다. */
    EconomyStashSettings makeStashPolicy()
    {
        EconomyStashSettings policy;
        policy._baseSlotCount     = 1;
        policy._slotsPerExpansion = 1;
        policy._maxExpansionCount = 1;
        policy._expansionCurrency = "cur.gold";
        policy._expansionPrice    = 100;
        return policy;
    }

    EconomyServiceResult moveStash( Fixture& fixture, uint64 accountID, string_view assetID, int64 amount, bool bDeposit, uint64 idempotencyLow, EconomyStashReply& outReply )
    {
        EconomyStoreLogic::StashMoveInput input;
        input._assetID    = LedgerAssetID::parseOrEmpty( assetID );
        input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( accountID ), 9, idempotencyLow );
        input._amount     = amount;
        input._accountID  = accountID;
        input._now        = kNow;
        input._bDeposit   = bDeposit ? SW_TRUE : SW_FALSE;
        return EconomyStoreLogic::moveStash( fixture.database, fixture.currencies.getLedgerPolicy(), makeStashPolicy(), input, outReply );
    }

    EconomyServiceResult expandStash( Fixture& fixture, uint64 idempotencyLow, EconomyStashReply& outReply )
    {
        EconomyStoreLogic::StashExpandInput input;
        input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 10, idempotencyLow );
        input._accountID  = kBuyer;
        input._now        = kNow;
        return EconomyStoreLogic::expandStash( fixture.database, fixture.currencies, makeStashPolicy(), input, outReply );
    }

    const utf8* const kShopOfferXML = R"(<OfferCatalog>
  <Offer id="hat" refundDays="7" giftable="true"><Price asset="cur.gold" amount="30"/><Grant asset="item.hat" amount="1"/></Offer>
  <Offer id="kept"><Price asset="cur.gold" amount="1"/><Grant asset="item.stone" amount="1"/></Offer>
  <Offer id="core" refundDays="7"><Price asset="cur.gold" amount="10"/><Grant asset="item.core" amount="1"/></Offer>
</OfferCatalog>)";

    struct ShopFixture : Fixture
    {
        OfferCatalog shop;

        ShopFixture()
        {
            SW_EXPECT_TRUE( shop.loadFromDetachedText( kShopOfferXML, "test" ) );
            grant( database, "cur.gold", 100 );
        }
    };

    string makeKey( uint64 accountID, uint64 idempotencyLow )
    {
        return LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( accountID ), 11, idempotencyLow );
    }

    EconomyServiceResult refund( ShopFixture& fixture, uint64 accountID, const string& purchaseKey, UnixMilliseconds now )
    {
        EconomyStoreLogic::RefundInput input;
        input._purchaseKey = purchaseKey;
        input._accountID   = accountID;
        input._now         = now;
        EconomyPurchaseReply reply;
        return EconomyStoreLogic::refundPurchase( fixture.database, fixture.currencies, fixture.shop, input, reply );
    }

    EconomyServiceResult gift( ShopFixture& fixture, string_view offerID, uint64 recipientID, uint64 idempotencyLow, const IAccountBlockList* pBlockList = nullptr )
    {
        EconomyStoreLogic::GiftInput input;
        input._offerID     = string( offerID );
        input._journalKey  = makeKey( kBuyer, idempotencyLow );
        input._accountID   = kBuyer;
        input._recipientID = recipientID;
        input._now         = kNow;
        input._pBlockList  = pBlockList;
        EconomyPurchaseReply reply;
        return EconomyStoreLogic::giftPurchase( fixture.database, fixture.currencies, fixture.shop, input, reply );
    }

    /** @brief 장비 `core` 를 사고 받은 개체 id 를 돌려줍니다. 구매 키는 `makeKey( kBuyer, idempotencyLow )` 입니다. */
    LedgerAssetID buyCore( ShopFixture& fixture, uint64 idempotencyLow )
    {
        ItemCatalog items;
        SW_EXPECT_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="core" category="Armor" slot="Head" durability="40"/></ItemCatalog>)", "test" ) );
        EconomyStoreLogic::PurchaseInput input;
        input._offerID      = "core";
        input._journalKey   = makeKey( kBuyer, idempotencyLow );
        input._accountID    = kBuyer;
        input._now          = kNow;
        input._pItemCatalog = &items;
        input._randomRoll   = 0x1000 + idempotencyLow;
        input._bRandomReady = SW_TRUE;
        EconomyPurchaseReply reply;
        SW_EXPECT_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, fixture.shop, input, reply ) == EconomyResult::Ok );
        for ( const LedgerBalance& balance : reply._listBalance )
        {
            if ( balance._assetID.getType() == LedgerAssetType::ItemInstance )
                return balance._assetID;
        }
        return LedgerAssetID{};
    }

    /** @brief 수수료 5%, 값 1..1000, 계정당 1 건, 1 시간 동안 파는 거래소입니다. */
    EconomyMarketSettings makeMarketPolicy( EconomyMarketScope scope, string_view world, string_view channel )
    {
        EconomyMarketSettings policy;
        policy._scope               = scope;
        policy._worldName           = string( world );
        policy._channelName         = string( channel );
        policy._priceCurrency       = "cur.gold";
        policy._feePercent          = 5;
        policy._minPrice            = 1;
        policy._maxPrice            = 1000;
        policy._maxListingCount     = 1;
        policy._listingDuration     = Duration::fromHours( 1 );
        policy._expirySweepInterval = Duration::fromSeconds( 60 );
        policy._expirySweepMaxCount = 64;
        policy._requestSpan         = Duration::fromSeconds( 60 );
        policy._requestLimit        = 30;
        return policy;
    }

    /** @brief 요청마다 다른 @p idempotencyLow 를 준다. 같은 값이면 원장이 재시도로 본다. */
    EconomyMarketLogic::Input makeMarketInput( uint64 accountID, string_view listingID, uint64 idempotencyLow )
    {
        EconomyMarketLogic::Input input;
        input._listingID  = string( listingID );
        input._journalKey = makeKey( accountID, idempotencyLow );
        input._accountID  = accountID;
        input._now        = kNow;
        return input;
    }

    EconomyServiceResult sellHat( ShopFixture& fixture, const EconomyMarketSettings& policy, string_view listingID, int64 price, uint64 idempotencyLow )
    {
        EconomyMarketLogic::Input input = makeMarketInput( kBuyer, listingID, idempotencyLow );
        input._assetID           = LedgerAssetID::parseOrEmpty( "item.hat" );
        input._amount            = 1;
        input._price             = price;
        EconomyPurchaseReply reply;
        return EconomyMarketLogic::sell( fixture.database, fixture.currencies, policy, input, reply );
    }

    EconomyServiceResult buyListing( ShopFixture& fixture, const EconomyMarketSettings& policy, uint64 accountID, string_view listingID, uint64 idempotencyLow )
    {
        const EconomyMarketLogic::Input input = makeMarketInput( accountID, listingID, idempotencyLow );
        EconomyPurchaseReply     reply;
        uint64                   sellerID = 0;
        vector<LedgerBalance>    listSellerChange;
        return EconomyMarketLogic::buy( fixture.database, fixture.currencies, policy, input, reply, sellerID, listSellerChange );
    }

    EconomyMarketSweepStats sweepListings( ShopFixture& fixture, UnixMilliseconds now, int32 maxCount = 64, const ServiceTTLDuePass& pass = {} )
    {
        EconomyMarketSweepStats stats;
        EconomyMarketLogic::sweepExpired( fixture.database, fixture.currencies, now, maxCount, pass, stats );
        return stats;
    }

    int32 countExpiryRows( ShopFixture& fixture ) { return fixture.database.countRecords( EconomyMarketLogic::getExpiryTable() ); }

    size_t countListings( ShopFixture& fixture, const EconomyMarketSettings& policy, uint64 accountID )
    {
        EconomyMarketReply reply;
        SW_EXPECT_TRUE( EconomyMarketLogic::browse( fixture.database, policy, accountID, EconomyMarketRequest{}, kNow, reply ) == EconomyResult::Ok );
        return reply._listListing.size();
    }

    /** @brief 표 하나를 처음 읽기 바로 앞에 같은 데이터베이스로 다른 일을 한 번 끼워 넣는 연결입니다. 첫 재생 확인을 지난 뒤 같은 키의 앞 요청이 먼저 커밋하는 틈을 만듭니다. */
    template <typename TCut>
    class ReadInterleavingConnection final : public IServiceStoreConnection
    {
    public:
        ReadInterleavingConnection( MemoryServiceDatabase& database, const hashed_string& cutTable, TCut cut )
            : _database{ database }
            , _cutTable{ cutTable }
            , _cut{ std::move( cut ) }
        {
        }

        [[nodiscard]] ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override
        {
            if ( _bCutDone == SW_FALSE && table == _cutTable )
            {
                _bCutDone = SW_TRUE;
                _cut();
            }
            return _database.readRecord( table, key, outRecord );
        }

    protected:
        [[nodiscard]] ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override
        {
            return ServiceCommitRunner::commitOnce( _database, transaction, pOutInfo );
        }
        [[nodiscard]] ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override
        {
            return ServiceStoreTestAccess::listRecords( _database, table, query, outListRecord );
        }

    private:
        MemoryServiceDatabase& _database;
        hashed_string          _cutTable;
        TCut                   _cut;
        uint8                  _bCutDone{ SW_FALSE };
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
    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok ); // 지난 결과를 돌려준다
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashAfterFirst );
    grant( fixture.database, "cur.gem_paid", 1000 ); // 잔액 부족이 아니라 한도에 걸리는지 본다
    const uint64 hashWithFunds = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 2 ) == EconomyResult::LimitReached );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashWithFunds );
}

/** @brief [EconomyPurchaseTest] 응답을 잃은 재시도는 그사이 상품이 카탈로그에서 빠졌어도 지난 결과(Ok)를 받는다. 상품 · 판매 기간을 먼저 보면 이미 결제한 구매가 거절로 답한다 */
SW_TEST_CASE( EconomyPurchaseTest, ReplayComesBeforeOfferChecks )
{
    Fixture fixture;
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 1 ) == EconomyResult::Ok );
    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    OfferCatalog withoutOffer;
    SW_REQUIRE_TRUE( withoutOffer.loadFromDetachedText( R"(<OfferCatalog><Offer id="other"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    EconomyStoreLogic::PurchaseInput input;
    input._offerID    = "starter_pack";
    input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, 1 );
    input._accountID  = kBuyer;
    input._now        = kNow;
    EconomyPurchaseReply reply;
    SW_EXPECT_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, withoutOffer, input, reply ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( reply._bReplayed == SW_TRUE );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashAfterFirst );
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
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( fixture.database, EconomyStoreLogic::getPurchaseCountTable(), { "", "", 1 }, listCount ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listCount.size() );
    ServiceTransaction broken;
    ServiceStoreTestAccess::putBytes( broken, EconomyStoreLogic::getPurchaseCountTable(), listCount[0]._key, vector<uint8>{ uint8( 0xFF ) } ); // 끝나지 않은 가변 정수
    SW_REQUIRE_TRUE( fixture.database.commit( broken ) == ServiceStoreResult::Ok );
    const uint64 hashBroken = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_FALSE( buy( fixture.database, fixture.currencies, fixture.offers, "starter_pack", 2 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBroken );
}

/** @brief [EconomyPurchaseTest] 잔액이 모자라거나 판매 기간 밖이거나 모르는 상품이면 아무것도 바꾸지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, RefusalsChangeNothing )
{
    Fixture      fixture;
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "castle", 3 ).hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "expired", 4 ) == EconomyResult::NotOnSale );
    SW_EXPECT_TRUE( buy( fixture.database, fixture.currencies, fixture.offers, "no_such_offer", 5 ) == EconomyResult::UnknownOffer );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBefore );
}

/** @brief [EconomyPurchaseTest] 장비 개체 id 를 지급에 적은 상품은 읽는 자리에서 거절한다. 개체는 상태를 적는 발행으로만 생긴다 */
SW_TEST_CASE( EconomyPurchaseTest, CatalogRejectsItemInstances )
{
    SW_EXPECT_LOG( "OfferCatalog.OfferMalformedNeedsGrants" );
    OfferCatalog offers;
    SW_EXPECT_FALSE( offers.loadFromDetachedText(
        R"(<OfferCatalog><Offer id="blade"><Price asset="cur.gold" amount="1"/><Grant asset="item.blade_rune-0000000000000001" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    SW_EXPECT_TRUE( offers.getOffers().empty() );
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
  <Offer id="good"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer>
  <Offer id="bad_grant"><Price asset="cur.gold" amount="1"/><Grant asset="Item.Hat" amount="1"/></Offer>
  <Offer id="bad_price"><Price asset="" amount="1"/><Grant asset="item.hat" amount="1"/></Offer>
  <Offer id="no_asset"><Price asset="cur.gold" amount="1"/><Grant amount="1"/></Offer>
</OfferCatalog>)",
                                                  "test" ) );
    SW_EXPECT_TRUE( offers.getOffers().empty() );

    SW_EXPECT_LOG( "CurrencyCatalog.FundingAssetInvalid" );
    CurrencyCatalog currencies;
    SW_EXPECT_FALSE( currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gem_paid"/><Currency id="cur.gem"><Funding asset="Cur.Gem_Paid"/></Currency></CurrencyCatalog>)", "test" ) );
    SW_EXPECT_TRUE( currencies.findCurrency( "cur.gem_paid" ) == nullptr && currencies.findCurrency( "cur.gem" ) == nullptr ); // 틀린 행이 있으면 파일째 받지 않는다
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
    SW_REQUIRE_TRUE( defined.loadFromDetachedText( R"(<OfferCatalog><Offer id="hat"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    SW_EXPECT_FALSE( defined.findUndefinedAsset( currencies, &items ).has_value() );
    SW_EXPECT_TRUE( defined.findUndefinedAsset( currencies, nullptr ).has_value() ); // 아이템 카탈로그 없이는 대조할 수 없다

    OfferCatalog undefinedGrant;
    SW_REQUIRE_TRUE( undefinedGrant.loadFromDetachedText(
        R"(<OfferCatalog><Offer id="gems" payAmount="1200"><Product store="apple" id="com.x.gem"/><Grant asset="cur.gem_paid" amount="100"/></Offer></OfferCatalog>)", "test" ) );
    const optional<string> description = undefinedGrant.findUndefinedAsset( currencies, &items );
    SW_REQUIRE_TRUE( description.has_value() );
    SW_EXPECT_TRUE( description->find( "gems" ) != string::npos && description->find( "cur.gem_paid" ) != string::npos );

    OfferCatalog undefinedPrice;
    SW_REQUIRE_TRUE( undefinedPrice.loadFromDetachedText( R"(<OfferCatalog><Offer id="hat"><Price asset="cur.gem" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    SW_EXPECT_TRUE( undefinedPrice.findUndefinedAsset( currencies, &items ).has_value() );

    OfferCatalog undefinedItem;
    SW_REQUIRE_TRUE( undefinedItem.loadFromDetachedText( R"(<OfferCatalog><Offer id="crown"><Price asset="cur.gold" amount="1"/><Grant asset="item.crown" amount="1"/></Offer></OfferCatalog>)", "test" ) );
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

/** @brief [EconomyPurchaseTest] 같은 화폐 id 를 두 번 적으면 읽기가 실패한다. 뒤 행이 앞 행을 바꾸면 유료 표시(`paid`)가 말없이 사라져 계정 사이로 옮겨진다 */
SW_TEST_CASE( EconomyPurchaseTest, DuplicateCurrencyRowFailsTheCatalog )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    CurrencyCatalog currencies;
    SW_EXPECT_FALSE( currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gem" paid="true"/><Currency id="cur.gem"/></CurrencyCatalog>)", "test" ) );
    SW_EXPECT_TRUE( currencies.findCurrency( "cur.gem" ) == nullptr );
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

/**
 * @brief [EconomyPurchaseTest] 창고에 넣은 것은 원장에서 계정을 떠난다. 같은 키의 재시도는 한 번만 옮기고, 새 키로 이미 넣은 재화를 또 넣거나 든 것보다 많이 빼면 아무것도 바꾸지 않는다
 * @details 변이: 창고를 세이브처럼 잔액과 따로 적으면 옛 상태를 다시 보내 복제된다.
 */
SW_TEST_CASE( EconomyPurchaseTest, StashMovesOnceAndNeverDuplicates )
{
    Fixture fixture;
    grant( fixture.database, "cur.gold", 50 );
    EconomyStashReply reply;
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, "cur.gold", 50, true, 1, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gold" ), int64( 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), reply._listStash.size() );
    SW_EXPECT_EQUAL( reply._listStash[0]._amount, int64( 50 ) );

    const uint64 hashDeposited = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( moveStash( fixture, kBuyer, "cur.gold", 50, true, 1, reply ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( reply._bReplayed == SW_TRUE );
    SW_EXPECT_TRUE( moveStash( fixture, kBuyer, "cur.gold", 50, true, 2, reply ).hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( moveStash( fixture, kBuyer, "cur.gold", 51, false, 3, reply ).hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashDeposited );

    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, "cur.gold", 50, false, 4, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gold" ), int64( 50 ) );
    SW_EXPECT_TRUE( reply._listStash.empty() );
}

/** @brief [EconomyPurchaseTest] 창고는 요청한 계정의 것이다: 다른 계정에게는 비어 있고 빼지 못한다. 유료 재화는 넣지 못한다(환불 회수 회피) */
SW_TEST_CASE( EconomyPurchaseTest, StashRefusesOtherAccountsAndPaidCurrency )
{
    Fixture fixture;
    grant( fixture.database, "cur.gold", 50 );
    EconomyStashReply reply;
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, "cur.gold", 50, true, 1, reply ) == EconomyResult::Ok );
    const uint64 hashDeposited = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );

    SW_EXPECT_TRUE( EconomyStoreLogic::readStash( fixture.database, makeStashPolicy(), kOtherAccount, reply ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( reply._listStash.empty() );
    SW_EXPECT_TRUE( moveStash( fixture, kOtherAccount, "cur.gold", 50, false, 2, reply ).hasError( OnlineError::kInsufficientFunds ) );
    SW_EXPECT_TRUE( moveStash( fixture, kBuyer, "cur.gem_paid", 10, true, 3, reply ) == EconomyResult::NotTransferable );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashDeposited );
}

/** @brief [EconomyPurchaseTest] 귀속 장비는 본인 창고에는 맡기고 되찾지만 다른 계정으로는 옮기지 못한다. 지갑은 가진 장비의 상태를 함께 싣는다 */
SW_TEST_CASE( EconomyPurchaseTest, BoundEquipmentUsesOwnStashOnly )
{
    Fixture             fixture;
    const LedgerAssetID blade = LedgerAssetID::parseOrEmpty( "item.blade_rune-0000000000000001" );
    LedgerItemState     state;
    state._enhanceLevel                = 3;
    state._bBound                      = SW_TRUE;
    LedgerTransferRequest mint         = LedgerTransferRequest::makeWithoutPolicy();
    mint._journalKey                   = "test/mint/blade";
    mint._reason                       = "test.mint";
    mint.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kBuyer ), blade, 1 );
    mint._listMintItem.push_back( LedgerItem{ blade, state } );
    LedgerTransferResult result;
    SW_REQUIRE_TRUE( LedgerStore::executeTransfer( fixture.database, mint, result ) == LedgerResult::Ok );

    EconomyWalletReply wallet;
    SW_REQUIRE_TRUE( EconomyStoreLogic::readWallet( fixture.database, kBuyer, EconomyWalletRequest{}, wallet ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), wallet._listItem.size() );
    SW_EXPECT_EQUAL( int32( 3 ), wallet._listItem[0]._state._enhanceLevel );

    EconomyStashReply reply;
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, blade.getText(), 1, true, 1, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, blade.getText() ), int64( 0 ) );
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, blade.getText(), 1, false, 2, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, blade.getText() ), int64( 1 ) );

    LedgerTransferRequest handOver = LedgerTransferRequest::makeWithoutPolicy();
    handOver._journalKey           = "test/hand/blade";
    handOver._reason               = "test.hand";
    handOver.addPosting( LedgerHolder::makeAccount( kBuyer ), LedgerHolder::makeAccount( kOtherAccount ), blade, 1 );
    SW_EXPECT_TRUE( LedgerStore::executeTransfer( fixture.database, handOver, result ) == LedgerResult::Invalid );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, blade.getText() ), int64( 1 ) );
}

/** @brief [EconomyPurchaseTest] 결함: 지갑 응답 하나에 다 실으려고 장비를 512 개로 막았다. 지갑은 쪽으로 나가고 장비 상태가 빠짐없이 실린다 */
SW_TEST_CASE( EconomyPurchaseTest, WalletPagesCarryEveryEquipment )
{
    constexpr int32 kBladeCount = 608; // 분개 하나의 다리 상한 16 의 배수
    Fixture         fixture;
    for ( int32 issued = 0; issued < kBladeCount; issued += LedgerConstant::kMaxPostingCount )
    {
        LedgerTransferRequest mint = LedgerTransferRequest::makeWithoutPolicy();
        mint._journalKey           = LedgerJournalKey::makeFromIdempotency( "test", 1, static_cast<uint64>( issued ) + 1 );
        mint._reason               = "test.mint";
        for ( int32 index = 0; index < LedgerConstant::kMaxPostingCount; ++index )
        {
            const LedgerAssetID blade = LedgerAssetID::makeItemInstance( "blade_rune", static_cast<uint64>( issued + index ) + 1 ).value();
            mint.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kBuyer ), blade, 1 );
            mint._listMintItem.push_back( LedgerItem{ blade, LedgerItemState{} } );
        }
        LedgerTransferResult result;
        SW_REQUIRE_TRUE( LedgerStore::executeTransfer( fixture.database, mint, result ) == LedgerResult::Ok );
    }
    size_t               itemCount = 0;
    int32                pageCount = 0;
    EconomyWalletRequest request;
    EconomyWalletReply   wallet;
    do
    {
        SW_REQUIRE_TRUE( EconomyStoreLogic::readWallet( fixture.database, kBuyer, request, wallet ) == EconomyResult::Ok );
        itemCount += wallet._listItem.size();
        request._afterAssetID = wallet._nextAssetID;
        ++pageCount;
    }
    while ( wallet._nextAssetID.isEmpty() == false && pageCount < 8 );
    SW_EXPECT_EQUAL( size_t( kBladeCount ), itemCount );
    SW_EXPECT_EQUAL( 2, pageCount );
}

/** @brief [EconomyPurchaseTest] 이전 횟수가 정해진 장비는 다른 계정에 들어갈 때만 줄고(창고 왕복은 안 센다), 0 이면 내보내지 못한다 */
SW_TEST_CASE( EconomyPurchaseTest, EquipmentTransferLimit )
{
    Fixture             fixture;
    const LedgerAssetID blade = LedgerAssetID::parseOrEmpty( "item.blade_rune-0000000000000003" );
    LedgerItemState     state;
    state._transferLeft        = 1;
    LedgerTransferRequest mint = LedgerTransferRequest::makeWithoutPolicy();
    mint._journalKey           = "test/mint/limited";
    mint._reason               = "test.mint";
    mint.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kBuyer ), blade, 1 );
    mint._listMintItem.push_back( LedgerItem{ blade, state } );
    LedgerTransferResult result;
    SW_REQUIRE_TRUE( LedgerStore::executeTransfer( fixture.database, mint, result ) == LedgerResult::Ok );

    EconomyStashReply reply;
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, blade.getText(), 1, true, 1, reply ) == EconomyResult::Ok );
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, blade.getText(), 1, false, 2, reply ) == EconomyResult::Ok );

    const auto handOver = [&fixture, &blade]( uint64 from, uint64 to, const utf8* pKey )
    {
        LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
        request._journalKey           = pKey;
        request._reason               = "test.hand";
        request.addPosting( LedgerHolder::makeAccount( from ), LedgerHolder::makeAccount( to ), blade, 1 );
        LedgerTransferResult moved;
        return LedgerStore::executeTransfer( fixture.database, request, moved );
    };
    SW_REQUIRE_TRUE( handOver( kBuyer, kOtherAccount, "test/hand/1" ) == LedgerResult::Ok );
    LedgerItemState stored;
    SW_REQUIRE_TRUE( LedgerStore::readItem( fixture.database, blade, stored ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int32( 0 ), stored._transferLeft );
    SW_EXPECT_TRUE( handOver( kOtherAccount, kBuyer, "test/hand/2" ) == LedgerResult::Invalid );
}

/**
 * @brief [EconomyPurchaseTest] 맡김으로 발행한 장비는 첫 주인에게 갈 때 이전 횟수를 쓰지 않는다 — 횟수 0 인 장비도 첫 주인은 받고, 그 주인은 넘기지 못한다
 * @details 변이: 첫 주인도 세면(예전) 횟수 1 인 장비가 0 으로 도착해 한 번도 넘기지 못하고, 횟수 0 인 장비는 맡김에서 꺼내지 못해 묶인다.
 */
SW_TEST_CASE( EconomyPurchaseTest, EscrowIssuedEquipmentReachesItsFirstOwnerUncounted )
{
    Fixture            fixture;
    const LedgerHolder escrow = LedgerHolder::makeEscrow( "mail", "first-owner" );
    const auto         move   = [&fixture]( const LedgerHolder& from, const LedgerHolder& to, const LedgerAssetID& assetID, const utf8* pKey, const LedgerItemState* pMintState )
    {
        LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
        request._journalKey           = pKey;
        request._reason               = "test.move";
        request.addPosting( from, to, assetID, 1 );
        if ( pMintState != nullptr )
            request._listMintItem.push_back( LedgerItem{ assetID, *pMintState } );
        LedgerTransferResult moved;
        return LedgerStore::executeTransfer( fixture.database, request, moved );
    };

    const LedgerAssetID once = LedgerAssetID::parseOrEmpty( "item.blade_rune-0000000000000005" );
    LedgerItemState     state;
    state._transferLeft = 1;
    SW_REQUIRE_TRUE( move( LedgerHolder::makeMint(), escrow, once, "test/escrow/mint/once", &state ) == LedgerResult::Ok );
    SW_REQUIRE_TRUE( move( escrow, LedgerHolder::makeAccount( kBuyer ), once, "test/escrow/claim/once", nullptr ) == LedgerResult::Ok );
    LedgerItemState stored;
    SW_REQUIRE_TRUE( LedgerStore::readItem( fixture.database, once, stored ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int32( 1 ), stored._transferLeft );
    SW_EXPECT_TRUE( move( LedgerHolder::makeAccount( kBuyer ), LedgerHolder::makeAccount( kOtherAccount ), once, "test/escrow/hand/once", nullptr ) == LedgerResult::Ok );
    SW_REQUIRE_TRUE( LedgerStore::readItem( fixture.database, once, stored ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int32( 0 ), stored._transferLeft );

    const LedgerAssetID never = LedgerAssetID::parseOrEmpty( "item.blade_rune-0000000000000006" );
    state._transferLeft       = 0;
    SW_REQUIRE_TRUE( move( LedgerHolder::makeMint(), escrow, never, "test/escrow/mint/never", &state ) == LedgerResult::Ok );
    SW_EXPECT_TRUE( move( escrow, LedgerHolder::makeAccount( kBuyer ), never, "test/escrow/claim/never", nullptr ) == LedgerResult::Ok );
    SW_EXPECT_TRUE( move( LedgerHolder::makeAccount( kBuyer ), LedgerHolder::makeAccount( kOtherAccount ), never, "test/escrow/hand/never", nullptr ) == LedgerResult::Invalid );
}

/** @brief [EconomyPurchaseTest] 다른 키트에 내놓는 정책으로는 장비를 수량으로 발행하지 못한다(우편 · GM 지급). 상태 없는 아이템은 그대로 받는다 */
SW_TEST_CASE( EconomyPurchaseTest, EquipmentIsNeverIssuedAsStack )
{
    Fixture     fixture;
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText(
        R"(<ItemCatalog><Item id="core" category="Armor" slot="Head" transferLimit="1"/><Item id="ore" category="Material" maxStack="99"/></ItemCatalog>)", "test" ) );
    const EconomyLedgerPolicy policy{ fixture.currencies.getLedgerPolicy(), &items };

    const auto grant = [&]( string_view assetID, uint64 sequence )
    {
        LedgerTransferRequest request{ policy };
        request._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 9, sequence );
        request._reason     = "test.grant";
        request.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( kBuyer ), LedgerAssetID::parseOrEmpty( assetID ), 1 );
        ServiceTransaction   transaction;
        LedgerTransferResult result;
        return LedgerStore::stageTransfer( fixture.database, request, transaction, result );
    };
    SW_EXPECT_TRUE( grant( "item.core", 1 ) == LedgerResult::Invalid );
    SW_EXPECT_TRUE( grant( "item.ore", 2 ) == LedgerResult::Ok );
}

/** @brief [EconomyPurchaseTest] 카탈로그에 없는 자산 id 를 물어도 그 글이 전역 이름 표에 남지 않는다(요청에서 온 글일 수 있다) */
SW_TEST_CASE( EconomyPurchaseTest, UnknownAssetIDIsNotInterned )
{
    Fixture     fixture;
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="core" category="Armor" slot="Head" transferLimit="1"/></ItemCatalog>)", "test" ) );
    const EconomyLedgerPolicy policy{ fixture.currencies.getLedgerPolicy(), &items };
    SW_EXPECT_TRUE( policy.needsInstance( "item.core" ) );
    SW_EXPECT_FALSE( policy.needsInstance( "item.forged_never_interned" ) );
    SW_EXPECT_TRUE( hashed_string::findInterned( "forged_never_interned" ).empty() );
}

/** @brief [EconomyPurchaseTest] 장비를 주는 상품은 서버가 개체를 발행한다 — 카탈로그의 상태를 싣고, 같은 멱등 키의 재시도는 둘째 개체를 만들지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, PurchaseIssuesEquipmentInstance )
{
    Fixture     fixture;
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText(
        R"(<ItemCatalog><Item id="core" category="Armor" slot="Head" options="1" transferLimit="2"><Option id="power" min="7" max="7"/></Item></ItemCatalog>)", "test" ) );
    OfferCatalog offers;
    SW_REQUIRE_TRUE( offers.loadFromDetachedText( R"(<OfferCatalog><Offer id="core"><Price asset="cur.gem_paid" amount="1"/><Grant asset="item.core" amount="1"/></Offer></OfferCatalog>)", "test" ) );

    EconomyStoreLogic::PurchaseInput input;
    input._offerID      = "core";
    input._journalKey   = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, 1 );
    input._accountID    = kBuyer;
    input._now          = kNow;
    input._pItemCatalog = &items;
    input._randomRoll   = 0x1234;
    input._bRandomReady = SW_TRUE;
    EconomyPurchaseReply reply;
    SW_REQUIRE_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, offers, input, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.core" ), int64( 0 ) ); // 수량이 아니라 개체로 들어간다
    const LedgerBalance* pInstance = nullptr;
    for ( const LedgerBalance& balance : reply._listBalance )
    {
        if ( balance._assetID.getType() == LedgerAssetType::ItemInstance )
            pInstance = &balance;
    }
    SW_REQUIRE_TRUE( pInstance != nullptr );
    LedgerItemState state;
    SW_REQUIRE_TRUE( LedgerStore::readItem( fixture.database, pInstance->_assetID, state ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int32( 2 ), state._transferLeft );
    SW_REQUIRE_EQUAL( size_t( 1 ), state._listRoll.size() );
    SW_EXPECT_EQUAL( int32( 7 ), state._listRoll[0]._value );

    const uint64 hashAfterFirst = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    input._randomRoll           = 0x5678; // 재시도는 새 난수를 뽑는다
    SW_EXPECT_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, offers, input, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashAfterFirst );
}

/** @brief [EconomyPurchaseTest] 장비 상품은 선물 · 환불 · 결제 상품이어도 기동 검사를 지난다. 한 번에 발행할 개체 수나 분개의 다리 수를 넘는 상품은 거절한다 */
SW_TEST_CASE( EconomyPurchaseTest, EquipmentOffersMustFitOneJournal )
{
    Fixture     fixture;
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="core" category="Armor" slot="Head" durability="40"/><Item id="ore" category="Material" maxStack="99"/></ItemCatalog>)", "test" ) );
    const auto isAccepted = [&fixture, &items]( const string& offerXML )
    {
        string catalogXML{ "<OfferCatalog>" };
        catalogXML.append( offerXML ).append( "</OfferCatalog>" );
        OfferCatalog offers;
        SW_EXPECT_TRUE( offers.loadFromDetachedText( catalogXML, "test" ) );
        return offers.findUndefinedAsset( fixture.currencies, &items ).has_value() == false;
    };
    SW_EXPECT_TRUE( isAccepted( R"(<Offer id="a" giftable="true" refundDays="7"><Price asset="cur.gold" amount="1"/><Grant asset="item.core" amount="8"/></Offer>)" ) );
    SW_EXPECT_TRUE( isAccepted( R"(<Offer id="a" payAmount="1200"><Product store="fake" id="p"/><Grant asset="item.core" amount="1"/></Offer>)" ) );
    SW_EXPECT_FALSE( isAccepted( R"(<Offer id="a"><Price asset="cur.gold" amount="1"/><Grant asset="item.core" amount="9"/></Offer>)" ) );

    // 가상 화폐 값은 재원마다 한 다리(둘)라 장비 8 + 값 2 에 다른 지급은 여섯까지 든다
    const auto makeOfferXML = []( int32 oreGrantCount )
    {
        string offerXML{ R"(<Offer id="a"><Price asset="cur.gem" amount="1"/><Grant asset="item.core" amount="8"/>)" };
        for ( int32 index = 0; index < oreGrantCount; ++index )
        {
            offerXML.append( R"(<Grant asset="item.ore" amount="1"/>)" );
        }
        offerXML.append( "</Offer>" );
        return offerXML;
    };
    SW_EXPECT_TRUE( isAccepted( makeOfferXML( 6 ) ) );
    SW_EXPECT_FALSE( isAccepted( makeOfferXML( 7 ) ) );
}

/** @brief [EconomyPurchaseTest] 칸은 자산 종류 수다. 가득 차면 새 종류를 거절하고, 확장은 값을 한 번만 치르며 상한에서 거절한다 */
SW_TEST_CASE( EconomyPurchaseTest, StashSlotsAndExpansion )
{
    Fixture fixture;
    grant( fixture.database, "cur.gold", 50 );
    grant( fixture.database, "item.hat", 1 );
    EconomyStashReply reply;
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, "cur.gold", 1, true, 1, reply ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( moveStash( fixture, kBuyer, "item.hat", 1, true, 2, reply ) == EconomyResult::StashFull );
    SW_EXPECT_TRUE( moveStash( fixture, kBuyer, "cur.gold", 1, true, 3, reply ) == EconomyResult::Ok ); // 이미 든 종류는 칸을 더 쓰지 않는다
    SW_EXPECT_TRUE( expandStash( fixture, 1, reply ).hasError( OnlineError::kInsufficientFunds ) );     // 골드 48

    grant( fixture.database, "cur.gold", 300 );
    SW_REQUIRE_TRUE( expandStash( fixture, 2, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( reply._slotCount, 2 );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gold" ), int64( 248 ) );
    const uint64 hashExpanded = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( expandStash( fixture, 2, reply ) == EconomyResult::Ok ); // 재시도
    SW_EXPECT_TRUE( expandStash( fixture, 3, reply ) == EconomyResult::ExpansionLimit );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashExpanded );
    SW_EXPECT_TRUE( moveStash( fixture, kBuyer, "item.hat", 1, true, 4, reply ) == EconomyResult::Ok );
}

/** @brief [EconomyPurchaseTest] 계정을 지우면 창고 레코드가 지워지고 담긴 자산은 소각된다 */
SW_TEST_CASE( EconomyPurchaseTest, AccountDeletionBurnsTheStash )
{
    Fixture fixture;
    grant( fixture.database, "cur.gold", 50 );
    EconomyStashReply reply;
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, "cur.gold", 50, true, 1, reply ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( 1, fixture.database.countRecords( EconomyStoreLogic::getStashTable() ) );

    SW_REQUIRE_TRUE( EconomyStoreLogic::deleteAccount( fixture.database, kBuyer, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture.database.countRecords( EconomyStoreLogic::getStashTable() ) );
    vector<LedgerBalance> listLeft;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture.database, EconomyStoreLogic::makeStashHolder( kBuyer ), listLeft ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listLeft.empty() );
}

/** @brief [EconomyPurchaseTest] 주기 한도(`period="Day"`)는 UTC 날짜가 바뀌면 다시 센다. 같은 날의 두 번째 구매는 LimitReached 다 */
SW_TEST_CASE( EconomyPurchaseTest, PeriodLimitResetsOnTheNextDay )
{
    Fixture      fixture;
    OfferCatalog offers;
    SW_REQUIRE_TRUE( offers.loadFromDetachedText( R"(<OfferCatalog><Offer id="daily" limit="1" period="Day"><Price asset="cur.gem_paid" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    auto buyAt = [&]( UnixMilliseconds now, uint64 idempotencyLow )
    {
        EconomyStoreLogic::PurchaseInput input;
        input._offerID    = "daily";
        input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, idempotencyLow );
        input._accountID  = kBuyer;
        input._now        = now;
        EconomyPurchaseReply reply;
        return EconomyStoreLogic::purchase( fixture.database, fixture.currencies, offers, input, reply );
    };
    SW_EXPECT_TRUE( buyAt( kNow, 1 ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( buyAt( kNow, 2 ) == EconomyResult::LimitReached );
    SW_EXPECT_TRUE( buyAt( UnixMilliseconds{ kNow.count() + 86400000ll }, 3 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 2 ) );
}

/** @brief [EconomyPurchaseTest] 확률 상품은 서버 굴림이 가리키는 항목 하나를 주고, 같은 멱등 키의 재시도는 다른 굴림이 와도 처음 결과다. 굴림이 없으면 아무것도 바뀌지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, RandomOfferRollsOnceAndDisclosesTheSameTable )
{
    Fixture      fixture;
    OfferCatalog offers;
    SW_REQUIRE_TRUE( offers.loadFromDetachedText( R"(<OfferCatalog><Offer id="box"><Price asset="cur.gem_paid" amount="1"/><Drop asset="item.common" amount="1" weight="9"/><Drop asset="item.rare" amount="1" weight="1"/></Offer></OfferCatalog>)", "test" ) );
    SW_EXPECT_EQUAL( string( "item.common x1 90.0%, item.rare x1 10.0%" ), offers.findOffer( "box" )->makeOddsText() );

    EconomyStoreLogic::PurchaseInput input;
    input._offerID    = "box";
    input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, 1 );
    input._accountID  = kBuyer;
    input._now        = kNow;
    EconomyPurchaseReply reply;
    const uint64         hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, offers, input, reply ) != EconomyResult::Ok );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBefore );

    input._randomRoll   = 9; // 가중치 누적 0..8 은 common, 9 는 rare
    input._bRandomReady = SW_TRUE;
    SW_REQUIRE_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, offers, input, reply ) == EconomyResult::Ok );
    input._randomRoll = 0;
    SW_EXPECT_TRUE( EconomyStoreLogic::purchase( fixture.database, fixture.currencies, offers, input, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.rare" ), int64( 1 ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.common" ), int64( 0 ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gem_paid" ), int64( 99 ) );
}

/** @brief [EconomyPurchaseTest] 확률 항목은 화폐 상품 · 한 번에 하나만이고, `period` 는 `limit` 이 있어야 한다 */
SW_TEST_CASE( EconomyPurchaseTest, BadRandomAndPeriodOffersAreRefused )
{
    SW_EXPECT_LOG( "OfferCatalog.OfferMalformedNeedsGrants" );
    OfferCatalog offers;
    SW_EXPECT_FALSE( offers.loadFromDetachedText( R"(<OfferCatalog><Offer id="box" maxCount="5"><Price asset="cur.gold" amount="1"/><Drop asset="item.hat" amount="1" weight="1"/></Offer></OfferCatalog>)", "test" ) );
    OfferCatalog store;
    SW_EXPECT_FALSE( store.loadFromDetachedText( R"(<OfferCatalog><Offer id="box" payAmount="1200"><Product store="apple" id="a"/><Drop asset="item.hat" amount="1" weight="1"/></Offer></OfferCatalog>)", "test" ) );
    OfferCatalog period;
    SW_EXPECT_FALSE( period.loadFromDetachedText( R"(<OfferCatalog><Offer id="daily" period="Day"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
}

/** @brief [EconomyPurchaseTest] 환불 기한 · 선물은 화폐를 주는 상품과 확률 상품에 붙지 못한다(선물이 현금 거래가 되고, 확률 결과를 되물린다) */
SW_TEST_CASE( EconomyPurchaseTest, ShopOnlyAttributesAreRefusedWhereTheyWouldBeAbused )
{
    SW_EXPECT_LOG( "OfferCatalog.OfferMalformedNeedsGrants" );
    OfferCatalog currencyGift;
    SW_EXPECT_FALSE( currencyGift.loadFromDetachedText( R"(<OfferCatalog><Offer id="a" giftable="true"><Price asset="cur.gem_paid" amount="1"/><Grant asset="cur.gold" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    OfferCatalog randomRefund;
    SW_EXPECT_FALSE( randomRefund.loadFromDetachedText( R"(<OfferCatalog><Offer id="b" refundDays="7"><Price asset="cur.gold" amount="1"/><Drop asset="item.hat" amount="1" weight="1"/></Offer></OfferCatalog>)", "test" ) );
}

/** @brief [EconomyPurchaseTest] 상점 구매는 기한 안에 한 번만 거꾸로 낸다. 기한이 지났거나 남의 구매이거나 환불 기한이 없는 상품이면 아무것도 바꾸지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, RefundReversesOnceWithinTheWindow )
{
    ShopFixture fixture;
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.shop, "hat", 1 ) == EconomyResult::Ok );
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, fixture.shop, "kept", 2 ) == EconomyResult::Ok );
    const string           hatKey   = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, 1 );
    const string           keptKey  = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 7, 2 );
    const uint64           hashSold = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    const UnixMilliseconds tooLate  = kNow + Duration::fromDays( 8 );
    SW_EXPECT_TRUE( refund( fixture, kBuyer, hatKey, tooLate ) == EconomyResult::RefundExpired );
    SW_EXPECT_TRUE( refund( fixture, kBuyer, keptKey, kNow ) == EconomyResult::NotRefundable );
    SW_EXPECT_TRUE( refund( fixture, kOtherAccount, hatKey, kNow ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashSold );

    SW_REQUIRE_TRUE( refund( fixture, kBuyer, hatKey, kNow ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gold" ), int64( 99 ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 0 ) );
    const uint64 hashRefunded = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( refund( fixture, kBuyer, hatKey, tooLate ) == EconomyResult::Ok ); // 재시도는 기한이 지나도 지난 결과다
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashRefunded );
}

/**
 * @brief [EconomyPurchaseTest] 산 장비는 손대지 않았을 때만 환불한다. 닳거나 창고에 있거나 남에게 넘긴 적이 있으면 ItemUsed 이고 아무것도 바뀌지 않는다
 * @details 변이: 손댄 표시를 보지 않으면 쓰던 검을 고쳐 되팔고, 넘겼다 돌려받은 장비도 환불된다.
 */
SW_TEST_CASE( EconomyPurchaseTest, OnlyUntouchedEquipmentIsRefunded )
{
    ShopFixture         fixture;
    const LedgerAssetID fresh = buyCore( fixture, 1 );
    SW_REQUIRE_EQUAL( int64( 1 ), getBalanceOf( fixture.database, fresh.getText() ) );
    SW_REQUIRE_TRUE( refund( fixture, kBuyer, makeKey( kBuyer, 1 ), kNow ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), getBalanceOf( fixture.database, fresh.getText() ) );
    SW_EXPECT_EQUAL( int64( 100 ), getBalanceOf( fixture.database, "cur.gold" ) );
    SW_EXPECT_TRUE( refund( fixture, kBuyer, makeKey( kBuyer, 1 ), kNow ) == EconomyResult::Ok ); // 재시도는 개체가 없어도 지난 결과다
    SW_EXPECT_EQUAL( int64( 100 ), getBalanceOf( fixture.database, "cur.gold" ) );

    const LedgerAssetID worn = buyCore( fixture, 2 );
    LedgerItemState     state;
    SW_REQUIRE_TRUE( LedgerStore::readItem( fixture.database, worn, state ) == ServiceStoreResult::Ok );
    ServiceTransaction wear;
    SW_REQUIRE_TRUE( LedgerStore::stageItemState( fixture.database, kBuyer, worn, state, wear ) == ServiceStoreResult::Ok ); // 닳은 뒤 새것처럼 고쳐도 쓴 것이다
    SW_REQUIRE_TRUE( fixture.database.commit( wear ) == ServiceStoreResult::Ok );

    const LedgerAssetID stored = buyCore( fixture, 3 );
    EconomyStashReply   stash;
    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, stored.getText(), 1, true, 1, stash ) == EconomyResult::Ok );

    const LedgerAssetID handed   = buyCore( fixture, 4 );
    const auto          handOver = [&fixture, &handed]( uint64 from, uint64 to, const utf8* pKey )
    {
        LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
        request._journalKey           = pKey;
        request._reason               = "test.hand";
        request.addPosting( LedgerHolder::makeAccount( from ), LedgerHolder::makeAccount( to ), handed, 1 );
        LedgerTransferResult moved;
        return LedgerStore::executeTransfer( fixture.database, request, moved );
    };
    SW_REQUIRE_TRUE( handOver( kBuyer, kOtherAccount, "test/hand/1" ) == LedgerResult::Ok );
    SW_REQUIRE_TRUE( handOver( kOtherAccount, kBuyer, "test/hand/2" ) == LedgerResult::Ok );

    const uint64 hashUsed = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    for ( uint64 idempotencyLow = 2; idempotencyLow <= 4; ++idempotencyLow )
    {
        SW_EXPECT_TRUE( refund( fixture, kBuyer, makeKey( kBuyer, idempotencyLow ), kNow ) == EconomyResult::ItemUsed );
    }
    SW_EXPECT_EQUAL( hashUsed, MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ) );

    SW_REQUIRE_TRUE( moveStash( fixture, kBuyer, stored.getText(), 1, false, 2, stash ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( refund( fixture, kBuyer, makeKey( kBuyer, 3 ), kNow ) == EconomyResult::Ok ); // 본인 창고 왕복은 쓴 것이 아니다
}

/** @brief [EconomyPurchaseTest] 이번 주기에 산 수는 한도 있는 상품만 싣고, 다음 주기에는 비어 있다 */
SW_TEST_CASE( EconomyPurchaseTest, PurchaseUseListsOnlyTheCurrentPeriod )
{
    ShopFixture fixture;
    OfferCatalog offers;
    SW_REQUIRE_TRUE( offers.loadFromDetachedText(
        R"(<OfferCatalog><Offer id="daily_hat" limit="3" period="Day"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer><Offer id="plain"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)",
        "test" ) );
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, offers, "daily_hat", 1 ) == EconomyResult::Ok );
    SW_REQUIRE_TRUE( buy( fixture.database, fixture.currencies, offers, "plain", 2 ) == EconomyResult::Ok ); // 한도 없는 상품은 세지 않는다

    vector<EconomyPurchaseUse> listUse;
    SW_REQUIRE_TRUE( EconomyStoreLogic::readPurchaseUse( fixture.database, offers, kBuyer, kNow, listUse ) );
    SW_REQUIRE_TRUE( listUse.size() == 1 );
    SW_EXPECT_EQUAL( listUse[0]._offerID, string( "daily_hat" ) );
    SW_EXPECT_EQUAL( listUse[0]._count, int64( 1 ) );
    SW_REQUIRE_TRUE( EconomyStoreLogic::readPurchaseUse( fixture.database, offers, kBuyer, kNow + Duration::fromDays( 1 ), listUse ) );
    SW_EXPECT_TRUE( listUse.empty() );
}

/** @brief [EconomyPurchaseTest] 선물은 값만 내고 자산은 우편으로 간다(산 쪽 지갑에 들지 않는다). 같은 키는 한 번만 보내고, 받는 이가 없거나 자신이거나 선물 불가 상품이면 바뀌지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, GiftPaysOnceAndRefusesBadRecipients )
{
    ShopFixture  fixture;
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( gift( fixture, "hat", 0, 1 ) == EconomyResult::RecipientNotFound );
    SW_EXPECT_TRUE( gift( fixture, "hat", kBuyer, 1 ) == EconomyResult::NotGiftable );
    SW_EXPECT_TRUE( gift( fixture, "kept", kOtherAccount, 1 ) == EconomyResult::NotGiftable );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBefore );

    SW_REQUIRE_TRUE( gift( fixture, "hat", kOtherAccount, 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gold" ), int64( 70 ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 0 ) );
    const uint64 hashSent = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( gift( fixture, "hat", kOtherAccount, 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashSent );
}

/**
 * @brief [EconomyPurchaseTest] 선물은 어느 쪽이 막았든 없는 이름과 같은 답이고 값도 우편도 움직이지 않는다. 차단을 읽지 못하면 kUnavailable 이고, 이미 보낸 선물의 재시도는 그 뒤에 막아도 Ok 다
 * @details 결함: 선물이 차단을 보지 않아 막힌 사람이 막은 사람의 우편함에 계속 우편을 넣을 수 있었다.
 */
SW_TEST_CASE( EconomyPurchaseTest, GiftHonorsTheBlockListWithoutRevealingIt )
{
    ShopFixture                fixture;
    test::FakeAccountBlockList blockList;
    const uint64               hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    for ( const pair<AccountID, AccountID>& blocked : { make_pair( AccountID{ kOtherAccount }, AccountID{ kBuyer } ), make_pair( AccountID{ kBuyer }, AccountID{ kOtherAccount } ) } )
    {
        blockList._listBlocked = { blocked };
        SW_EXPECT_TRUE( gift( fixture, "hat", kOtherAccount, 1, &blockList ) == EconomyResult::RecipientNotFound );
    }
    // 상품 판정이 먼저라 팔지 않는 상품으로 물어도 막힌 상대와 없는 이름의 답이 갈리지 않는다
    SW_EXPECT_TRUE( gift( fixture, "kept", kOtherAccount, 1, &blockList ) == EconomyResult::NotGiftable );
    SW_EXPECT_TRUE( gift( fixture, "kept", 0, 1, &blockList ) == EconomyResult::NotGiftable );
    blockList._listBlocked.clear();
    blockList._bReadFails = true;
    SW_EXPECT_TRUE( gift( fixture, "hat", kOtherAccount, 1, &blockList ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBefore );

    blockList._bReadFails = false;
    SW_REQUIRE_TRUE( gift( fixture, "hat", kOtherAccount, 1, &blockList ) == EconomyResult::Ok );
    const uint64 hashSent = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    blockList._listBlocked.push_back( make_pair( AccountID{ kOtherAccount }, AccountID{ kBuyer } ) );
    SW_EXPECT_TRUE( gift( fixture, "hat", kOtherAccount, 1, &blockList ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashSent );
}

/** @brief [EconomyPurchaseTest] 거래소: 올린 자산은 지갑에서 빠지고, 팔리면 수수료를 뺀 값이 판 사람에게 간다. 같은 키의 재시도는 한 번이고, 다른 사람의 두 번째 구매는 사라진 등록이다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketSellsOnceAndPaysTheSellerLessTheFee )
{
    ShopFixture                fixture;
    const EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 1 );
    grant( fixture.database, "cur.gem_free", 1000 );
    test::LedgerTestUtil::grant( fixture.database, test::OpenLedgerPolicy::get(), kOtherAccount, "cur.gold", 100, "test/other/gold" );
    SW_EXPECT_TRUE( sellHat( fixture, policy, "l0", 1001, 1 ) == EconomyResult::PriceOutOfRange );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 40, 2 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 0 ) );
    SW_EXPECT_TRUE( buyListing( fixture, policy, kBuyer, "l1", 1 ) == EconomyResult::OwnListing );
    SW_REQUIRE_TRUE( buyListing( fixture, policy, kOtherAccount, "l1", 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "cur.gold" ), int64( 138 ) ); // 100 + 40 - 2
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( fixture.database, kOtherAccount, "cur.gold" ), int64( 60 ) );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( fixture.database, kOtherAccount, "item.hat" ), int64( 1 ) );
    const uint64 hashBought = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( buyListing( fixture, policy, kOtherAccount, "l1", 1 ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( buyListing( fixture, policy, kOtherAccount, "l1", 2 ) == EconomyResult::ListingGone );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBought );
}

/**
 * @brief [EconomyPurchaseTest] 결함: 첫 재생 확인을 지난 뒤 같은 키의 앞 요청이 커밋하면, 재전송이 사라진 등록 · 찬 자리를 보고 거절로 답했다. 셋 다 앞 요청의 답을 재생한다
 * @details 이미 값을 냈는데 `ListingGone` 을 받은 클라이언트는 새 키로 다시 사거나 실패로 안다.
 */
SW_TEST_CASE( EconomyPurchaseTest, OverlappingMarketRetriesReplayTheFirstAnswer )
{
    ShopFixture                 fixture;
    const EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 2 );
    test::LedgerTestUtil::grant( fixture.database, test::OpenLedgerPolicy::get(), kOtherAccount, "cur.gold", 100, "test/other/gold" );

    ReadInterleavingConnection sellRetry( fixture.database, EconomyMarketLogic::getSellerTable(), [&]
    { SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 40, 1 ) == EconomyResult::Ok ); } );
    EconomyMarketLogic::Input sellInput = makeMarketInput( kBuyer, "l1", 1 );
    sellInput._assetID                  = LedgerAssetID::parseOrEmpty( "item.hat" );
    sellInput._amount                   = 1;
    sellInput._price                    = 40;
    EconomyPurchaseReply sold;
    SW_EXPECT_TRUE( EconomyMarketLogic::sell( sellRetry, fixture.currencies, policy, sellInput, sold ) == EconomyResult::Ok ); // 옛 코드는 ListingLimit
    SW_EXPECT_TRUE( sold._bReplayed == SW_TRUE );
    SW_EXPECT_EQUAL( countListings( fixture, policy, kOtherAccount ), size_t( 1 ) );

    ReadInterleavingConnection buyRetry( fixture.database, EconomyMarketLogic::getListingTable(), [&]
    { SW_REQUIRE_TRUE( buyListing( fixture, policy, kOtherAccount, "l1", 2 ) == EconomyResult::Ok ); } );
    EconomyPurchaseReply  bought;
    uint64                sellerID = 0;
    vector<LedgerBalance> listSellerChange;
    SW_EXPECT_TRUE( EconomyMarketLogic::buy( buyRetry, fixture.currencies, policy, makeMarketInput( kOtherAccount, "l1", 2 ), bought, sellerID, listSellerChange ) == EconomyResult::Ok ); // 옛 코드는 ListingGone
    SW_EXPECT_TRUE( bought._bReplayed == SW_TRUE );
    SW_EXPECT_FALSE( bought._listBalance.empty() );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( fixture.database, kOtherAccount, "cur.gold" ), int64( 60 ) ); // 한 번만 냈다

    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l2", 40, 3 ) == EconomyResult::Ok );
    EconomyPurchaseReply       rivalReply;
    ReadInterleavingConnection cancelRetry( fixture.database, EconomyMarketLogic::getListingTable(), [&]
    { SW_REQUIRE_TRUE( EconomyMarketLogic::cancel( fixture.database, fixture.currencies, policy, makeMarketInput( kBuyer, "l2", 4 ), rivalReply ) == EconomyResult::Ok ); } );
    EconomyPurchaseReply cancelled;
    SW_EXPECT_TRUE( EconomyMarketLogic::cancel( cancelRetry, fixture.currencies, policy, makeMarketInput( kBuyer, "l2", 4 ), cancelled ) == EconomyResult::Ok ); // 옛 코드는 ListingGone
    SW_EXPECT_TRUE( cancelled._bReplayed == SW_TRUE );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 1 ) );
}

/** @brief [EconomyPurchaseTest] 결함: 거래소가 제재를 보지 않았다. 거래 제한이 걸린 계정은 올리지도 사지도 못하지만 맡긴 것은 거두고, 기한이 지나면 다시 된다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketRefusesTradeBannedAccounts )
{
    ShopFixture                 fixture;
    const EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 1 );
    test::LedgerTestUtil::grant( fixture.database, test::OpenLedgerPolicy::get(), kOtherAccount, "cur.gold", 100, "test/other/gold" );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 40, 1 ) == EconomyResult::Ok );

    ServiceSanctionState banned;
    banned._arrUntilByType[ServiceSanctionType::TradeBan] = kNow + Duration::fromHours( 1 );
    ServiceTransaction sanction;
    ServiceSanctionStore::stageWrite( sanction, kBuyer, banned );
    ServiceSanctionStore::stageWrite( sanction, kOtherAccount, banned );
    SW_REQUIRE_TRUE( fixture.database.commit( sanction ) == ServiceStoreResult::Ok );

    SW_EXPECT_TRUE( buyListing( fixture, policy, kOtherAccount, "l1", 2 ).hasError( OnlineError::kForbidden ) );
    EconomyPurchaseReply reply;
    SW_REQUIRE_TRUE( EconomyMarketLogic::cancel( fixture.database, fixture.currencies, policy, makeMarketInput( kBuyer, "l1", 3 ), reply ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( sellHat( fixture, policy, "l2", 40, 4 ).hasError( OnlineError::kForbidden ) );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 1 ) );

    EconomyMarketLogic::Input later = makeMarketInput( kBuyer, "l3", 5 );
    later._assetID                  = LedgerAssetID::parseOrEmpty( "item.hat" );
    later._amount                   = 1;
    later._price                    = 40;
    later._now                      = kNow + Duration::fromHours( 1 );
    SW_EXPECT_TRUE( EconomyMarketLogic::sell( fixture.database, fixture.currencies, policy, later, reply ) == EconomyResult::Ok );
}

/** @brief [EconomyPurchaseTest] 판매처 범위(채널 · 서버 · 통합)가 다르면 등록이 보이지도 사지지도 않는다. 통합 범위는 월드 이름과 무관하다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketScopesAreSeparate )
{
    ShopFixture fixture;
    grant( fixture.database, "item.hat", 1 );
    const EconomyMarketSettings channelOne = makeMarketPolicy( EconomyMarketScope::Channel, "alpha", "1" );
    const EconomyMarketSettings channelTwo = makeMarketPolicy( EconomyMarketScope::Channel, "alpha", "2" );
    const EconomyMarketSettings server     = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    const EconomyMarketSettings global     = makeMarketPolicy( EconomyMarketScope::Global, "beta", "" );
    SW_REQUIRE_TRUE( sellHat( fixture, channelOne, "l1", 10, 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( countListings( fixture, channelOne, kOtherAccount ), size_t( 1 ) );
    SW_EXPECT_EQUAL( countListings( fixture, channelTwo, kOtherAccount ), size_t( 0 ) );
    SW_EXPECT_EQUAL( countListings( fixture, server, kOtherAccount ), size_t( 0 ) );
    SW_EXPECT_EQUAL( countListings( fixture, global, kOtherAccount ), size_t( 0 ) );
    SW_EXPECT_TRUE( buyListing( fixture, channelTwo, kOtherAccount, "l1", 1 ) == EconomyResult::ListingGone );
    SW_EXPECT_FALSE( makeMarketPolicy( EconomyMarketScope::Channel, "alpha", "" ).makeScopeKey().has_value() );

    // 서버 범위는 채널을 가리지 않고, 통합 범위는 서버(월드)도 가리지 않는다
    ShopFixture serverFixture;
    grant( serverFixture.database, "item.hat", 1 );
    SW_REQUIRE_TRUE( sellHat( serverFixture, makeMarketPolicy( EconomyMarketScope::Server, "alpha", "1" ), "s1", 10, 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( countListings( serverFixture, makeMarketPolicy( EconomyMarketScope::Server, "alpha", "2" ), kOtherAccount ), size_t( 1 ) );
    SW_EXPECT_EQUAL( countListings( serverFixture, makeMarketPolicy( EconomyMarketScope::Server, "beta", "1" ), kOtherAccount ), size_t( 0 ) );

    ShopFixture globalFixture;
    grant( globalFixture.database, "item.hat", 1 );
    SW_REQUIRE_TRUE( sellHat( globalFixture, makeMarketPolicy( EconomyMarketScope::Global, "alpha", "1" ), "g1", 10, 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( countListings( globalFixture, global, kOtherAccount ), size_t( 1 ) );
}

/** @brief [EconomyPurchaseTest] 거두면 자산이 돌아오고 등록 상한이 풀린다. 남의 등록은 거두지 못하고, 탈퇴하면 등록이 지워지고 맡긴 자산은 소각된다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketCancelReturnsAndDeletionBurns )
{
    ShopFixture                fixture;
    const EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 2 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( sellHat( fixture, policy, "l2", 10, 2 ) == EconomyResult::ListingLimit );

    EconomyPurchaseReply reply;
    SW_EXPECT_TRUE( EconomyMarketLogic::cancel( fixture.database, fixture.currencies, policy, makeMarketInput( kOtherAccount, "l1", 3 ), reply ) == EconomyResult::ListingGone );
    SW_REQUIRE_TRUE( EconomyMarketLogic::cancel( fixture.database, fixture.currencies, policy, makeMarketInput( kBuyer, "l1", 4 ), reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 2 ) );

    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l3", 10, 5 ) == EconomyResult::Ok );
    SW_REQUIRE_TRUE( EconomyMarketLogic::deleteAccount( fixture.database, kBuyer, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( countListings( fixture, policy, kOtherAccount ), size_t( 0 ) );
    vector<LedgerBalance> listLeft;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture.database, EconomyMarketLogic::makeEscrowHolder( "l3" ), listLeft ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listLeft.empty() );
}

/** @brief [EconomyPurchaseTest] 판 사람 레코드의 등록 키가 깨졌으면 탈퇴 정리는 실패를 돌려주고 레코드를 남긴다. 다른 이름의 맡긴 자산도 소각하지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketDeletionKeepsMalformedListingKey )
{
    SW_EXPECT_LOG( "EconomyMarketLogic.ListingKeyMalformed" );
    ShopFixture         fixture;
    EconomySellerRecord seller;
    seller._listKey.push_back( "l1" );
    ServiceTransaction broken;
    broken.put( EconomyMarketLogic::getSellerTable(), ServiceKeyUtil::makeHex64( kBuyer ), seller, ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( fixture.database.commit( broken ) == ServiceStoreResult::Ok );
    const uint64 hashBroken = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_TRUE( EconomyMarketLogic::deleteAccount( fixture.database, kBuyer, kNow ) == ServiceStoreResult::Corrupt );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashBroken );
}

/** @brief [EconomyPurchaseTest] 기간이 끝난 등록은 정리가 판 사람에게 한 번만 돌려주고 등록 상한을 푼다. 끝나기 전에는 건드리지 않고, 다시 돌려도 바뀌지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketExpiryReturnsTheAssetOnce )
{
    ShopFixture                 fixture;
    const EconomyMarketSettings policy  = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    const UnixMilliseconds      expires = kNow + policy._listingDuration;
    grant( fixture.database, "item.hat", 1 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    const uint64 hashListed = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_EQUAL( sweepListings( fixture, expires - Duration::fromMilliseconds( 1 ) )._returnedCount, 0 );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashListed );

    const EconomyMarketSweepStats stats = sweepListings( fixture, expires );
    SW_EXPECT_EQUAL( stats._returnedCount, 1 );
    SW_EXPECT_EQUAL( stats._pass._failedCount, 0 );
    SW_REQUIRE_EQUAL( stats._listChange.size(), size_t( 1 ) );
    SW_EXPECT_EQUAL( stats._listChange[0]._accountID, kBuyer );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 1 ) );
    SW_EXPECT_EQUAL( countListings( fixture, policy, kOtherAccount ), size_t( 0 ) );
    SW_EXPECT_EQUAL( countExpiryRows( fixture ), 0 );
    const uint64 hashReturned = MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database );
    SW_EXPECT_EQUAL( sweepListings( fixture, expires )._returnedCount, 0 );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( fixture.database ), hashReturned );
    SW_EXPECT_TRUE( sellHat( fixture, policy, "l2", 10, 2 ) == EconomyResult::Ok ); // 등록 상한(1)이 풀렸다
}

/** @brief [EconomyPurchaseTest] 팔리거나 거두거나 탈퇴로 지운 등록은 만료 색인도 함께 지운다. 색인만 남은 등록(이미 사라졌다)은 정리가 색인만 지우고 아무것도 돌려주지 않는다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketRemovalsClearTheExpiryIndex )
{
    ShopFixture                 fixture;
    const EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 3 );
    test::LedgerTestUtil::grant( fixture.database, test::OpenLedgerPolicy::get(), kOtherAccount, "cur.gold", 100, "test/other/gold" );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( countExpiryRows( fixture ), 1 );
    SW_REQUIRE_TRUE( buyListing( fixture, policy, kOtherAccount, "l1", 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( countExpiryRows( fixture ), 0 );

    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l2", 10, 2 ) == EconomyResult::Ok );
    EconomyPurchaseReply reply;
    SW_REQUIRE_TRUE( EconomyMarketLogic::cancel( fixture.database, fixture.currencies, policy, makeMarketInput( kBuyer, "l2", 3 ), reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( countExpiryRows( fixture ), 0 );

    ServiceTransaction stale;
    stale.put( EconomyMarketLogic::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( kNow, "s-alpha/l2" ), ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( fixture.database.commit( stale ) == ServiceStoreResult::Ok );
    const EconomyMarketSweepStats stats = sweepListings( fixture, kNow );
    SW_EXPECT_EQUAL( stats._returnedCount, 0 );
    SW_EXPECT_EQUAL( stats._pass._failedCount, 0 );
    SW_EXPECT_EQUAL( countExpiryRows( fixture ), 0 );

    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l3", 10, 4 ) == EconomyResult::Ok );
    SW_REQUIRE_TRUE( EconomyMarketLogic::deleteAccount( fixture.database, kBuyer, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( countExpiryRows( fixture ), 0 );
}

/** @brief [EconomyPurchaseTest] 정리는 상한만큼만 돌려주고 남았다고 알린다. 다음 정리가 나머지를 돌려준다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketExpiryStopsAtTheBatchLimit )
{
    ShopFixture           fixture;
    EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    policy._maxListingCount      = 3;
    grant( fixture.database, "item.hat", 3 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l2", 10, 2 ) == EconomyResult::Ok );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l3", 10, 3 ) == EconomyResult::Ok );
    const UnixMilliseconds        expires = kNow + policy._listingDuration;
    const EconomyMarketSweepStats first   = sweepListings( fixture, expires, 2 );
    SW_EXPECT_EQUAL( first._returnedCount, 2 );
    SW_EXPECT_TRUE( first._pass.hasMore() );
    const EconomyMarketSweepStats second = sweepListings( fixture, expires, 2, first._pass );
    SW_EXPECT_EQUAL( second._returnedCount, 1 );
    SW_EXPECT_FALSE( second._pass.hasMore() );
    SW_EXPECT_EQUAL( getBalanceOf( fixture.database, "item.hat" ), int64( 3 ) );
}

/**
 * @brief [EconomyPurchaseTest] 같은 등록 id 로 다시 올린 등록도 만료되면 한 번 돌려받는다. 앞 등록의 반환 분개를 재생해 돌려준 것으로 세지 않는다
 * @details 변이: 만료 분개 키를 등록 id 로만 만들면(옛 코드) 두 번째 반환이 재생이 되어 돌려준 수만 오르고 모자는 맡김에 남는다.
 */
SW_TEST_CASE( EconomyPurchaseTest, MarketExpiryReturnsARelistedID )
{
    ShopFixture           fixture;
    EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 1 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( 1, sweepListings( fixture, kNow + policy._listingDuration )._returnedCount );

    policy._listingDuration = Duration::fromHours( 3 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 2 ) == EconomyResult::Ok );
    ServiceTransaction stale; // 다시 올린 등록보다 이른 색인 줄이 남아 있어도 파는 중인 등록을 거두지 않는다
    stale.put( EconomyMarketLogic::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( kNow, "s-alpha/l1" ), ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( fixture.database.commit( stale ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, sweepListings( fixture, kNow + Duration::fromHours( 2 ) )._returnedCount );
    SW_EXPECT_EQUAL( 1, countExpiryRows( fixture ) );
    SW_EXPECT_EQUAL( int64( 0 ), getBalanceOf( fixture.database, "item.hat" ) );

    const EconomyMarketSweepStats stats = sweepListings( fixture, kNow + policy._listingDuration );
    SW_EXPECT_EQUAL( 1, stats._returnedCount );
    SW_EXPECT_EQUAL( 0, stats._pass._failedCount );
    SW_EXPECT_EQUAL( int64( 1 ), getBalanceOf( fixture.database, "item.hat" ) );
    SW_EXPECT_EQUAL( 0, countExpiryRows( fixture ) );
}

/**
 * @brief [EconomyPurchaseTest] 반환 분개가 이미 있는데 등록이 남아 있으면 돌려준 것으로 세지 않고 남긴다. 옛 분개의 절대 잔액도 알리지 않는다
 * @details 변이: 재생을 성공으로 받으면(옛 코드) 등록 · 색인은 그대로인데 `_returnedCount` 와 `_listChange` 가 오른다.
 */
SW_TEST_CASE( EconomyPurchaseTest, MarketExpiryDoesNotCountAReplay )
{
    SW_EXPECT_LOG( "ServiceStore.ConflictRetriesExhausted" );
    ShopFixture                 fixture;
    const EconomyMarketSettings policy  = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    const UnixMilliseconds      expires = kNow + policy._listingDuration;
    grant( fixture.database, "item.hat", 1 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( 1, sweepListings( fixture, expires )._returnedCount );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 2 ) == EconomyResult::Ok ); // 만료 시각까지 같은 등록이라 분개 키가 같다

    const EconomyMarketSweepStats stats = sweepListings( fixture, expires );
    SW_EXPECT_EQUAL( 0, stats._returnedCount );
    SW_EXPECT_TRUE( stats._listChange.empty() );
    SW_EXPECT_EQUAL( 1, stats._pass._failedCount );
    SW_EXPECT_EQUAL( 1, countExpiryRows( fixture ) );
}

/** @brief [EconomyPurchaseTest] 판 사람이 탈퇴로 지워진 등록의 만료는 소각하고 색인을 지운다 — 돌려주기가 AccountDeleted 로 져 만료 줄이 영영 남지 않는다. 키 형식이 틀린 줄도 지운다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketExpiryBurnsForADeletedSeller )
{
    ShopFixture                 fixture;
    const EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 1 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    ServiceTransaction deletion;
    LedgerStore::stageAccountDeletion( kBuyer, kNow.count(), deletion );
    deletion.put( EconomyMarketLogic::getExpiryTable(), "-malformed" );
    SW_REQUIRE_TRUE( fixture.database.commit( deletion ) == ServiceStoreResult::Ok );

    const EconomyMarketSweepStats stats = sweepListings( fixture, kNow + policy._listingDuration );
    SW_EXPECT_EQUAL( 0, stats._pass._failedCount );
    SW_EXPECT_EQUAL( 0, stats._returnedCount );
    SW_EXPECT_TRUE( stats._listChange.empty() );
    SW_EXPECT_EQUAL( 0, countExpiryRows( fixture ) );
    vector<LedgerBalance> listLeft;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture.database, EconomyMarketLogic::makeEscrowHolder( "l1" ), listLeft ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listLeft.empty() );
}

/** @brief [EconomyPurchaseTest] 내 등록 하나라도 읽지 못하면 그 등록을 빼고 Ok 로 답하지 않는다. 맡긴 자산이 사라진 것으로 보인다 */
SW_TEST_CASE( EconomyPurchaseTest, MarketMineFailsWhenAListingCannotBeRead )
{
    ShopFixture                 fixture;
    const EconomyMarketSettings policy = makeMarketPolicy( EconomyMarketScope::Server, "alpha", "" );
    grant( fixture.database, "item.hat", 1 );
    SW_REQUIRE_TRUE( sellHat( fixture, policy, "l1", 10, 1 ) == EconomyResult::Ok );
    EconomyMarketRequest request;
    request._bMineOnly = SW_TRUE;
    EconomyMarketReply reply;
    SW_REQUIRE_TRUE( EconomyMarketLogic::browse( fixture.database, policy, kBuyer, request, kNow, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( reply._listListing.size(), size_t( 1 ) );
    MemoryServiceDatabaseTestAccess::armFault( fixture.database, ServiceStoreFault::RejectRead, 1 ); // 판 사람 레코드는 읽고 등록에서 진다
    SW_EXPECT_TRUE( EconomyMarketLogic::browse( fixture.database, policy, kBuyer, request, kNow, reply ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( reply._listListing.empty() );
}

SW_TEST_FILE_END()
