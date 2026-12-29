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
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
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

    /** @brief 호스트와 클라이언트 둘까지 실제로 도는 묶음입니다. 영수증 제공자가 없어 한도 안의 지급은 `ReceiptInvalid` 다. 선언 순서가 수명이다(서비스가 망보다 오래 산다). */
    struct EconomyWireFixture
    {
        MetricRegistry          _metricRegistry{};
        CurrencyCatalog         _currencies{};
        OfferCatalog            _offers{};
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
</OfferCatalog>)",
                                                          "test" ) );
            _scheduler.initialize( _rig._server._store, 1 );
            EconomyServiceDesc settings;
            settings._policy           = makePolicy();
            settings._pScheduler       = &_scheduler;
            settings._pCurrencyCatalog = &_currencies;
            settings._pOfferCatalog    = SharedAssetRefTestAccess::borrow( &_offers );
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

        OnlineResult<EconomyRedeemReply> redeem( EconomyClient& client )
        {
            using Method = EconomyMethod::RedeemReceipt;
            EconomyRedeemRequest request;
            request._storeName = "fake";
            request._payload   = "receipt";
            OnlineResult<EconomyRedeemReply> result;
            bool                             bReplied = false;
            (void)client.call<Method>( request, OnlineReplyDelegate<Method>{ [&result, &bReplied]( const OnlineResult<EconomyRedeemReply>& reply )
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

SW_TEST_FILE_END()
