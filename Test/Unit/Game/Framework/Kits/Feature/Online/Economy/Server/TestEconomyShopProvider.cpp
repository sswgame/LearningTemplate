// EconomyShopProviderTest — 온라인 상점 공급자의 서버 답 판정: 성공 답의 값 · 지급 대조, 무관한 자산 · 어긋난 차이 · 범위 밖은 Unverified, 업무 결과 · 공통 오류의 상태,
// 화면에 실을 상품 고르기(결제 상품 · 값 둘 제외). 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyShopPurchaseProvider.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEconomyShopProvider )

using namespace sw;

namespace
{
    /** @struct EconomyShopPurchaseProviderTestAccess @brief `EconomyShopPurchaseProvider` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EconomyShopPurchaseProviderTestAccess
    {
        static constexpr const utf8* kTryMakeOffer = "tryMakeOffer";
        static constexpr const utf8* kEvaluateReply = "evaluateReply";

        static bool               tryMakeOffer( const OfferDef& def, ShopOffer& outOffer ) { return test::ReflectedMethod<bool( const OfferDef&, ShopOffer& )>::callStatic<EconomyShopPurchaseProvider>( kTryMakeOffer, def, outOffer ); }
        static ShopPurchaseStatus evaluateReply( const OfferDef& def, int32 count, const vector<LedgerBalance>& listBefore, const OnlineResult<EconomyPurchaseReply>& result ) { return test::ReflectedMethod<ShopPurchaseStatus( const OfferDef&, int32, const vector<LedgerBalance>&, const OnlineResult<EconomyPurchaseReply>& )>::callStatic<EconomyShopPurchaseProvider>( kEvaluateReply, def, count, listBefore, result ); }
    };

    /** @brief 금화 100 으로 보석 1 을 사는 상품입니다. */
    OfferDef makeGemOffer()
    {
        OfferDef def{};
        def._id = "gem_from_gold";
        def._listPrice.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 100 } );
        def._listGrant.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( "cur.gem" ), 1 } );
        def._maxCountPerPurchase = 5;
        return def;
    }

    LedgerBalance makeBalance( const utf8* pAssetID, int64 amount )
    {
        LedgerBalance balance{};
        balance._assetID = LedgerAssetID::parseOrEmpty( pAssetID );
        balance._amount  = amount;
        return balance;
    }

    /** @brief 금화 250 · 보석 0 에서 산 사본의 잔액입니다. */
    vector<LedgerBalance> makeBefore()
    {
        return vector<LedgerBalance>{ makeBalance( "cur.gold", 250 ), makeBalance( "cur.gem", 0 ) };
    }

    OnlineResult<EconomyPurchaseReply> makeReply( vector<LedgerBalance> listBalance, EconomyResult result = EconomyResult::Ok )
    {
        OnlineResult<EconomyPurchaseReply> reply{};
        reply._reply._listBalance = std::move( listBalance );
        reply._reply._result      = result;
        return reply;
    }
} // namespace

/** @brief [EconomyShopProviderTest] 확률 상품은 공시한 항목 중 하나가 는 답만 Succeeded 이고, 줄에 확률 글이 실린다 */
SW_TEST_CASE( EconomyShopProviderTest, RandomOfferAcceptsOnlyADisclosedDrop )
{
    OfferDef def = makeGemOffer();
    def._listGrant.clear();
    def._maxCountPerPurchase = 1;
    OfferDrop drop{};
    drop._assetID = LedgerAssetID::parseOrEmpty( "cur.gem" );
    drop._amount  = 1;
    drop._weight  = 1;
    def._listDrop.push_back( drop );
    drop._assetID = LedgerAssetID::parseOrEmpty( "item.hat" );
    def._listDrop.push_back( drop );

    ShopOffer row{};
    SW_REQUIRE_TRUE( EconomyShopPurchaseProviderTestAccess::tryMakeOffer( def, row ) );
    SW_EXPECT_EQUAL( string( "cur.gem x1 50.0%, item.hat x1 50.0%" ), row._oddsText );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( { makeBalance( "cur.gold", 150 ), makeBalance( "cur.gem", 1 ) } ) ) == ShopPurchaseStatus::Succeeded );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( { makeBalance( "cur.gold", 150 ), makeBalance( "cur.wood", 1 ) } ) ) == ShopPurchaseStatus::Unverified );
}

/** @brief [EconomyShopProviderTest] 값 × 수만큼 줄고 지급 × 수만큼 는 성공 답만 Succeeded 다 */
SW_TEST_CASE( EconomyShopProviderTest, SucceededOnlyWhenTheReplyMatchesTheOffer )
{
    const OfferDef def = makeGemOffer();
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 2, makeBefore(), makeReply( { makeBalance( "cur.gold", 50 ), makeBalance( "cur.gem", 2 ) } ) ) ==
                    ShopPurchaseStatus::Succeeded );
    // 값이 덜 빠졌다 · 지급이 더 왔다 · 무관한 자산이 섞였다 · 값 화폐가 답에 없다 · 범위 밖 — 모두 대조 실패
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 2, makeBefore(), makeReply( { makeBalance( "cur.gold", 150 ), makeBalance( "cur.gem", 2 ) } ) ) ==
                    ShopPurchaseStatus::Unverified );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( { makeBalance( "cur.gold", 150 ), makeBalance( "cur.gem", 9 ) } ) ) ==
                    ShopPurchaseStatus::Unverified );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( { makeBalance( "cur.gold", 150 ), makeBalance( "cur.vip", 1 ) } ) ) ==
                    ShopPurchaseStatus::Unverified );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( { makeBalance( "cur.gem", 1 ) } ) ) == ShopPurchaseStatus::Unverified );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( { makeBalance( "cur.gold", LedgerConstant::kMaxAmount + 1 ) } ) ) ==
                    ShopPurchaseStatus::Unverified );
}

/** @brief [EconomyShopProviderTest] 장비를 주는 상품은 지급이 개체로 온 답도 Succeeded 이고, 개체 수가 다르거나 상품이 주지 않는 정의면 Unverified 다 */
SW_TEST_CASE( EconomyShopProviderTest, IssuedEquipmentInstancesMatchTheGrant )
{
    OfferDef def = makeGemOffer();
    def._listGrant.clear();
    def._listGrant.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( "item.hat" ), 1 } );
    const LedgerBalance gold = makeBalance( "cur.gold", 50 );
    const LedgerBalance hat  = makeBalance( "item.hat-00000000000000ab", 1 );
    const LedgerBalance next = makeBalance( "item.hat-00000000000000ac", 1 );
    const LedgerBalance cape = makeBalance( "item.cape-00000000000000ad", 1 );

    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 2, makeBefore(), makeReply( { gold, hat, next } ) ) == ShopPurchaseStatus::Succeeded );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 2, makeBefore(), makeReply( { gold, hat } ) ) == ShopPurchaseStatus::Unverified );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 2, makeBefore(), makeReply( { gold, hat, cape } ) ) == ShopPurchaseStatus::Unverified );
}

/** @brief [EconomyShopProviderTest] 업무 결과와 공통 오류는 상태로 옮기고, 클라이언트는 재화를 되돌리지 않는다(답만 옮긴다) */
SW_TEST_CASE( EconomyShopProviderTest, BusinessResultsAndErrorsMapToStatus )
{
    const OfferDef def = makeGemOffer();
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( {}, EconomyResult::LimitReached ) ) == ShopPurchaseStatus::LimitReached );
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), makeReply( {}, EconomyResult::NotOnSale ) ) == ShopPurchaseStatus::Rejected );
    OnlineResult<EconomyPurchaseReply> insufficient = makeReply( {} );
    insufficient._errorCode                         = OnlineError::kInsufficientFunds;
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), insufficient ) == ShopPurchaseStatus::NotEnoughMoney );
    OnlineResult<EconomyPurchaseReply> overCap = makeReply( {} );
    overCap._errorCode                         = OnlineError::kCapExceeded;
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), overCap ) == ShopPurchaseStatus::Rejected );
    OnlineResult<EconomyPurchaseReply> unavailable = makeReply( {} );
    unavailable._errorCode                         = OnlineError::kUnavailable;
    SW_EXPECT_TRUE( EconomyShopPurchaseProviderTestAccess::evaluateReply( def, 1, makeBefore(), unavailable ) == ShopPurchaseStatus::ServerError );
}

/** @brief [EconomyShopProviderTest] 화면에는 값 하나인 가상 화폐 상품만 싣는다 — 결제 상품 · 값 둘 · 지급 없음은 뺀다 */
SW_TEST_CASE( EconomyShopProviderTest, OnlyOneVirtualPriceOffersAreShown )
{
    ShopOffer offer{};
    SW_REQUIRE_TRUE( EconomyShopPurchaseProviderTestAccess::tryMakeOffer( makeGemOffer(), offer ) );
    SW_EXPECT_EQUAL( string( "gem_from_gold" ), offer._offerID );
    SW_EXPECT_EQUAL( int64( 100 ), offer._unitPrice );
    SW_EXPECT_EQUAL( 5, offer._maxCount );
    SW_EXPECT_TRUE( offer._currency == hashed_string( "cur.gold" ) );

    OfferDef realMoney = makeGemOffer();
    realMoney._listPrice.clear();
    OfferProduct product{};
    product._storeName = "apple";
    product._productID = "com.x.gem";
    realMoney._listProduct.push_back( product );
    SW_EXPECT_FALSE( EconomyShopPurchaseProviderTestAccess::tryMakeOffer( realMoney, offer ) );

    OfferDef twoPrices = makeGemOffer();
    twoPrices._listPrice.push_back( twoPrices._listPrice[0] );
    SW_EXPECT_FALSE( EconomyShopPurchaseProviderTestAccess::tryMakeOffer( twoPrices, offer ) );
}

SW_TEST_FILE_END()
