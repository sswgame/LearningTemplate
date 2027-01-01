// EconomyServiceTest — 경제 서비스의 끝단(클라이언트 · 호스트 · 서비스 · 메모리 저장소 · 메모리 캐시): 영수증 지급 한도의 거절이 기다릴 시간을 응답 몸에 싣는다.
// 지급 · 환불 규칙은 EconomyReceiptsTest, 실제 영수증 제공자의 조립은 ReceiptKitAssemblyTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyService.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestEconomyService )

using namespace sw;

namespace
{
    constexpr AccountID        kBuyer = 42;
    constexpr AccountID        kOther = 43;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr Duration         kRedeemSpan = Duration::fromMilliseconds( 45000 );

    EconomySettings makePolicy()
    {
        EconomySettings policy;
        policy._withdrawalSpan              = Duration::fromMilliseconds( 604800000 );
        policy._refundCursorRetry           = Duration::fromMilliseconds( 30000 );
        policy._deliveryScanInterval        = Duration::fromMilliseconds( 300000 );
        policy._deliveryAlarmMargin         = Duration::fromMilliseconds( 86400000 );
        policy._deliveryScanMaxCount        = 200;
        policy._auditMinuteOfDay            = 270;
        policy._receiptRedeemLimit          = 1;
        policy._receiptRedeemSpan           = kRedeemSpan;
        policy._maxPendingReceiptPerAccount = 4;
        policy._maxPendingReceiptCount      = 256;
        return policy;
    }

    /** @brief 이름 "other"(`kOther`)만 아는 이름 색인입니다. */
    class OtherNameIndex final : public IAccountNameIndex
    {
    public:
        ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& /*connection*/, string_view displayName, AccountIdentity& outIdentity ) const override
        {
            if ( displayName != "other" )
                return ServiceStoreResult::NotFound;
            outIdentity._accountID = kOther;
            return ServiceStoreResult::Ok;
        }
        ServiceStoreResult readIdentity( IServiceStoreConnection& /*connection*/, AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            outIdentity._accountID = accountID;
            return ServiceStoreResult::Ok;
        }
    };

    /** @brief 호스트와 클라이언트 둘까지 실제로 도는 묶음입니다. 영수증 제공자가 없어 한도 안의 지급은 `ReceiptInvalid` 다. 선언 순서가 수명이다(서비스가 망보다 오래 산다). */
    struct EconomyWireFixture
    {
        MetricRegistry          _metricRegistry{};
        CurrencyCatalog         _currencies{};
        OfferCatalog            _offers{};
        ItemCatalog             _items{};
        OtherNameIndex          _nameIndex{};
        ServiceScheduler        _scheduler{};
        EconomyService          _service{ _metricRegistry };
        test::OnlineTestFixture _rig{ false };
        EconomyClient           _buyerClient{};
        EconomyClient           _otherClient{};

        EconomyWireFixture()
        {
            SW_EXPECT_TRUE( _currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gold"/></CurrencyCatalog>)", "test" ) );
            SW_EXPECT_TRUE( _offers.loadFromDetachedText( R"(<OfferCatalog>
  <Offer id="gold_5" payAmount="500">
    <Product store="fake" id="com.x.gold5"/>
    <Grant asset="cur.gold" amount="5"/>
  </Offer>
  <Offer id="hat" giftable="true"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer>
</OfferCatalog>)",
                                                          "test" ) );
            SW_EXPECT_TRUE( _items.loadFromDetachedText( R"(<ItemCatalog><Item id="hat"/></ItemCatalog>)", "test" ) );
            _scheduler.initialize( _rig._server._store, 1 );
            EconomyService::Desc settings;
            settings._policy           = makePolicy();
            settings._pScheduler       = &_scheduler;
            settings._pCurrencyCatalog = &_currencies;
            settings._pOfferCatalog    = SharedAssetRefTestAccess::borrow( &_offers );
            settings._pItemCatalog     = &_items;
            settings._pNameIndex       = &_nameIndex;
            settings._refundRecovery   = EconomyRefundRecoveryMode::Debt;
            SW_EXPECT_TRUE( _service.initialize( _rig._server._store, settings ) );
            SW_EXPECT_TRUE( _rig._server._host.registerServerService( &_service ) );
            _rig._server.start();
            _service.attachCache( _rig._server._host.getCacheRouter() ); // 호스트가 선 뒤에야 라우터가 돈다
            const int32 buyerIndex = _rig._clients.connect( _rig._server._port, { &_buyerClient } );
            const int32 otherIndex = _rig._clients.connect( _rig._server._port, { &_otherClient } );
            _buyerClient.initialize( &_rig._clients.getClient( buyerIndex ) );
            _otherClient.initialize( &_rig._clients.getClient( otherIndex ) );
            update();
            _rig._clients.login( buyerIndex, kBuyer );
            _rig._clients.login( otherIndex, kOther );
            update();
        }

        ~EconomyWireFixture()
        {
            _service.shutdown();
            _scheduler.shutdown();
        }

        void update() { test::OnlineTestUtil::updateAll( { &_rig._server }, _rig._clients, test::OnlineTestClock{ kNow } ); }

        /** @brief `kBuyer` 가 이름 @p recipientName 에게 모자를 선물합니다. 지갑이 비어 있어 막히지 않은 선물은 `kInsufficientFunds` 까지 간다. */
        OnlineResult<EconomyPurchaseReply> giftHat( string_view recipientName )
        {
            EconomyGiftRequest request;
            request._offerID       = "hat";
            request._recipientName = string( recipientName );
            return send<EconomyGiftPurchaseMethod, EconomyPurchaseReply>( _buyerClient, request );
        }

        OnlineResult<EconomyRedeemReply> redeem( EconomyClient& client, const string& payload = "receipt" )
        {
            EconomyRedeemRequest request;
            request._storeName = "fake";
            request._payload   = payload;
            return send<EconomyRedeemReceiptMethod, EconomyRedeemReply>( client, request );
        }

        /** @brief 요청 하나를 보내고 답이 올 때까지 돌립니다. */
        template <typename TMethod, typename TReply, typename TRequest>
        OnlineResult<TReply> send( EconomyClient& client, const TRequest& request )
        {
            OnlineResult<TReply> result;
            bool                 bReplied = false;
            (void)client.call<TMethod>( request, OnlineReplyDelegate<TReply>{ [&result, &bReplied]( const OnlineResult<TReply>& reply )
            {
                result   = reply;
                bReplied = true;
            } } );
            update();
            if ( bReplied == false )
                update(); // 창 셈(캐시)을 거치는 호출은 왕복이 더 든다
            SW_EXPECT_TRUE( bReplied );
            return result;
        }
    };
} // namespace

/** @brief [EconomyServiceTest] 영수증 지급 한도를 넘은 요청은 설정이 준 창(`_receiptRedeemSpan`)만큼 기다리라는 몸과 함께 kRateLimited 다. 다른 계정의 창은 따로 센다 */
SW_TEST_CASE( EconomyServiceTest, RedeemLimitCarriesTheRetryTime )
{
    EconomyWireFixture                     fixture;
    const OnlineResult<EconomyRedeemReply> accepted = fixture.redeem( fixture._buyerClient );
    SW_EXPECT_EQUAL( OnlineError::kOk, accepted._errorCode );
    SW_EXPECT_TRUE( accepted._reply._result == EconomyResult::ReceiptInvalid );

    const OnlineResult<EconomyRedeemReply> limited = fixture.redeem( fixture._buyerClient );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, limited._errorCode );
    SW_EXPECT_TRUE( OnlineError::readRetryAfter( limited._errorDetail.data(), static_cast<int32>( limited._errorDetail.size() ) ) == kRedeemSpan );

    SW_EXPECT_EQUAL( OnlineError::kOk, fixture.redeem( fixture._otherClient )._errorCode );
}

/** @brief [EconomyServiceTest] 서버 설정의 영수증 상한(`_maxReceiptBytes`)을 넘는 영수증은 지급 창을 쓰지 않고 kInvalidRequest 이고, 상한까지는 받는다 */
SW_TEST_CASE( EconomyServiceTest, ReceiptOverTheServerLimitIsRefused )
{
    EconomyWireFixture fixture;
    const size_t       maxBytes = static_cast<size_t>( OnlineLimitSettings{}._maxReceiptBytes );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.redeem( fixture._buyerClient, string( maxBytes + 1, 'r' ) )._errorCode );
    SW_EXPECT_EQUAL( OnlineError::kOk, fixture.redeem( fixture._buyerClient, string( maxBytes, 'r' ) )._errorCode ); // 창은 하나뿐이라 앞 요청이 썼다면 kRateLimited 다
}

/** @brief [EconomyServiceTest] 서비스에 건 차단 목록(`setBlockList`)이 선물까지 간다. 막힌 상대의 답은 없는 이름의 답과 같고, 막지 않은 상대는 값을 치르는 단계까지 간다 */
SW_TEST_CASE( EconomyServiceTest, GiftToABlockerAnswersLikeAnUnknownName )
{
    test::FakeAccountBlockList blockList; // 서비스보다 오래 산다
    blockList._listBlocked.push_back( make_pair( kOther, kBuyer ) );
    EconomyWireFixture fixture;
    fixture._service.setBlockList( &blockList );
    const OnlineResult<EconomyPurchaseReply> unknownName = fixture.giftHat( "nobody" );
    const OnlineResult<EconomyPurchaseReply> blocked     = fixture.giftHat( "other" );
    SW_EXPECT_EQUAL( OnlineError::kOk, blocked._errorCode );
    SW_EXPECT_TRUE( blocked._reply._result == EconomyResult::RecipientNotFound );
    SW_EXPECT_EQUAL( unknownName._errorCode, blocked._errorCode );
    SW_EXPECT_TRUE( unknownName._reply._result == blocked._reply._result );

    blockList._listBlocked.clear();
    SW_EXPECT_EQUAL( OnlineError::kInsufficientFunds, fixture.giftHat( "other" )._errorCode );
}

SW_TEST_FILE_END()
