// EconomyClientTest · EconomyClientStateTest · StorePurchaseFlowTest · EconomyProtocolTest — 경제 클라이언트(잔액 캐시 · 멱등 키 · 알림), 원장 → 지갑 · 인벤토리 거울, 스토어 결제 흐름(토큰 싣기 · 지급 뒤 마치기 · 재시도), 분개 범위.
// 서버 쪽은 같은 프로토콜 항목의 가짜(`OnlineHostTestUtil` 루프백), 스토어 쪽은 가짜 다리다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyBalanceSyncUtil.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/ReceiptBuyerToken.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/StorePurchaseFlow.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestEconomyClient )

using namespace sw;

namespace
{
    /** @struct StorePurchaseFlowTestAccess @brief `StorePurchaseFlow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StorePurchaseFlowTestAccess
    {
        static constexpr const utf8* kIsWithinMonthlyLimit = "isWithinMonthlyLimit";

        static bool isWithinMonthlyLimit( const optional<int64> monthPaid, int64 payAmount, const optional<int32> limit ) { return test::ReflectedMethod<bool( optional<int64>, int64, optional<int32> )>::callStatic<StorePurchaseFlow>( kIsWithinMonthlyLimit, monthPaid, payAmount, limit ); }
    };

    /** @struct EconomyClientTestAccess @brief `EconomyClient` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EconomyClientTestAccess
    {
        static constexpr const utf8* kApplyBalances = "applyBalances";

        static void applyBalances( EconomyClient& self, const vector<LedgerBalance>& listBalance, EconomyBalanceUpdate update ) { test::ReflectedMethod<void( const vector<LedgerBalance>&, EconomyBalanceUpdate )>::call( self, kApplyBalances, listBalance, update ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr uint64           kAccount = 0x0123456789ABCDEFull;

    /** @brief 가짜 서버가 낼 답입니다. 메서드마다 그 응답 형식으로 옮겨 보낸다(`FakeEconomyService::respond`). */
    struct EconomyTestReply
    {
        vector<LedgerBalance> _listBalance{};
        vector<LedgerItem>    _listItem{};
        float32               _maxWearPerReport{ 0.0f };
        EconomyResult         _result{ EconomyResult::Ok };
        uint16                _wearErrorCode{ OnlineError::kOk }; ///< kOk 가 아니면 마모 보고가 이 공통 오류로 끝난다
    };

    /** @brief 서버 쪽 가짜 — 정해 둔 답으로 응답하고 받은 것을 기록합니다. */
    class FakeEconomyService final : public IOnlineServerService
    {
    public:
        vector<EconomyRedeemRequest>   _listRedeem{};
        vector<EconomyWorkshopRequest> _listWear{};
        vector<NetIdempotencyKey>      _listKey{};
        vector<uint16>                 _listMethod{};
        EconomyTestReply               _reply{};

        const OnlineProtocolEntry& getProtocol() const override { return EconomyProtocol::kOnlineEntry; }
        bool                       isAnonymousMethod( uint16 method ) const override
        {
            (void)method;
            return true;
        }

        void onServiceRequest( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body ) override
        {
            _listMethod.push_back( context._method );
            // 지갑 읽기는 키가 없고, 결제 흐름이 지급 뒤에 스스로 보낸다 — 키 목록은 바꾸는 요청만
            if ( context._method != EconomyProtocol::Table::getIDOf<EconomyGetWalletMethod>() )
                _listKey.push_back( context._idempotencyKey );
            if ( context._method == EconomyProtocol::Table::getIDOf<EconomyRedeemReceiptMethod>() )
            {
                EconomyRedeemRequest request;
                SW_EXPECT_TRUE( EconomyProtocol::MessageTypes::read( body, request ) == LayoutReadResult::Ok );
                _listRedeem.push_back( request );
            }
            if ( context._method == EconomyProtocol::Table::getIDOf<EconomyUseWorkshopMethod>() )
                respondWear( host, context, body );
            else if ( context._method == EconomyProtocol::Table::getIDOf<EconomyGetWalletMethod>() )
                respondWallet( host, context, body );
            else
                respond( host, context );
        }

    private:
        /** @brief 마모 보고를 기록하고, 받아들이면 그 개체의 내구도를 깎아 돌려줍니다. */
        void respondWear( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body )
        {
            EconomyWorkshopRequest request;
            SW_EXPECT_TRUE( EconomyProtocol::MessageTypes::read( body, request ) == LayoutReadResult::Ok );
            _listWear.push_back( request );
            if ( _reply._wearErrorCode != OnlineError::kOk )
            {
                (void)host.respondError( context._token, _reply._wearErrorCode );
                return;
            }
            EconomyWorkshopReply reply;
            reply._result = _reply._result;
            for ( LedgerItem& item : _reply._listItem )
            {
                const bool bWorn = item._assetID == request._assetID && reply._result == EconomyResult::Ok;
                if ( bWorn == false )
                    continue;
                item._state._durability -= request._wear;
                reply._item = item;
            }
            (void)host.respondReply<EconomyProtocol::MessageTypes>( context._token, reply );
        }

        /** @brief 지갑을 진짜 서비스처럼 쪽으로 나눠 답합니다. 장비 상태는 첫 쪽에 모두 싣는다. */
        void respondWallet( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body ) const
        {
            EconomyWalletRequest request;
            SW_EXPECT_TRUE( EconomyProtocol::MessageTypes::read( body, request ) == LayoutReadResult::Ok );
            const vector<LedgerBalance>& listBalance = _reply._listBalance;
            size_t                       begin       = 0;
            for ( size_t index = 0; index < listBalance.size(); ++index )
            {
                if ( listBalance[index]._assetID == request._afterAssetID )
                    begin = index + 1;
            }
            const size_t       end = MathUtil::min( begin + static_cast<size_t>( EconomyWalletRequest::kMaxPageCount ), listBalance.size() );
            EconomyWalletReply reply;
            reply._listBalance.assign( listBalance.begin() + static_cast<std::ptrdiff_t>( begin ), listBalance.begin() + static_cast<std::ptrdiff_t>( end ) );
            if ( end < listBalance.size() )
                reply._nextAssetID = listBalance[end - 1]._assetID;
            if ( begin == 0 )
                reply._listItem = _reply._listItem;
            reply._maxWearPerReport = _reply._maxWearPerReport;
            (void)host.respondReply<EconomyProtocol::MessageTypes>( context._token, reply );
        }

        /** @brief 메서드의 응답 형식으로 답합니다. 진짜 서비스와 같은 규칙(`respondReply` — 스토어 대기는 기억하지 않는다)이다. */
        void respond( OnlineServiceHost& host, const OnlineCallContext& context ) const
        {
            if ( context._method == EconomyProtocol::Table::getIDOf<EconomyPurchaseMethod>() )
            {
                EconomyPurchaseReply reply;
                reply._listBalance = _reply._listBalance;
                reply._result      = _reply._result;
                (void)host.respondReply<EconomyProtocol::MessageTypes>( context._token, reply );
            }
            else if ( context._method == EconomyProtocol::Table::getIDOf<EconomyRedeemReceiptMethod>() )
            {
                EconomyRedeemReply reply;
                reply._listBalance = _reply._listBalance;
                reply._result      = _reply._result;
                (void)host.respondReply<EconomyProtocol::MessageTypes>( context._token, reply );
            }
            else if ( context._method == EconomyProtocol::Table::getIDOf<EconomyWithdrawPurchaseMethod>() )
            {
                EconomyWithdrawReply reply;
                reply._listBalance = _reply._listBalance;
                reply._result      = _reply._result;
                (void)host.respondReply<EconomyProtocol::MessageTypes>( context._token, reply );
            }
            else
            {
                (void)host.respondReply<EconomyProtocol::MessageTypes>( context._token, EconomyHistoryReply{} );
            }
        }
    };

    /** @brief 가짜 서버 + 연결 하나의 경제 클라이언트입니다. 선언 순서가 수명이다. */
    struct EconomyClientFixture
    {
        FakeEconomyService      _service{};
        EconomyClient           _economy{};
        test::OnlineTestFixture _rig{ false };
        int32                   _clientIndex{ -1 };

        EconomyClientFixture()
        {
            SW_EXPECT_TRUE( _rig._server._host.registerServerService( &_service ) );
            _rig._server.start();
            _clientIndex = _rig._clients.connect( _rig._server._port, { &_economy } );
            _economy.initialize( &_rig._clients.getClient( _clientIndex ) );
            poll();
            SW_EXPECT_TRUE( _rig._clients.getClient( _clientIndex ).isReady() );
        }

        void poll() { test::OnlineTestUtil::updateAll( { &_rig._server }, _rig._clients, test::OnlineTestClock{ kNow } ); }
    };

    /** @brief 받은 답 하나입니다. 메서드마다 응답 형식이 달라 공통 칸만 옮겨 적는다. */
    struct EconomyRecordedReply
    {
        NetIdempotencyKey _idempotencyKey{};
        uint64            _requestID{ 0 };
        uint16            _errorCode{ OnlineError::kOk };
        uint8             _bConnectionLost{ SW_FALSE };
        EconomyResult     _result{ EconomyResult::Ok }; ///< 결과 칸이 없는 응답(지갑 · 내역)은 Ok 이다
    };

    /** @brief 경제 클라이언트의 답을 받습니다. */
    struct EconomyReplyRecorder
    {
        vector<EconomyRecordedReply> _listReply{};

        template <typename TReply>
        void onReply( const OnlineResult<TReply>& reply )
        {
            EconomyRecordedReply& recorded = _listReply.emplace_back();
            recorded._idempotencyKey       = reply._idempotencyKey;
            recorded._requestID            = reply._requestID;
            recorded._errorCode            = reply._errorCode;
            recorded._bConnectionLost      = reply._bConnectionLost;
            if constexpr ( OnlineReplyHasResult<TReply>::value )
                recorded._result = reply._reply._result;
        }

        template <typename TKey>
        OnlineReplyDelegate<typename EconomyClient::MethodOf<TKey>::Reply> makeDelegate()
        {
            return SW_DELEGATE_METHOD( OnlineReplyDelegate<typename EconomyClient::MethodOf<TKey>::Reply>, &EconomyReplyRecorder::onReply<typename EconomyClient::MethodOf<TKey>::Reply>, this );
        }
    };

    /** @brief 가짜 결제 다리입니다. 받은 요청과 마친 영수증을 기록하고, 낼 결과는 테스트가 넣습니다. */
    class FakeBillingBridge final : public StorePurchaseFlow::IBillingBridge
    {
    public:
        vector<StorePurchaseFlow::IBillingBridge::Request> _listRequest{};
        vector<StorePurchaseFlow::IBillingBridge::Result>  _listResult{};
        vector<string>                                     _listFinished{};
        uint8                                              _bAvailable{ SW_TRUE };

        const utf8* getStoreName() const override { return "google"; }
        bool        beginPurchase( const StorePurchaseFlow::IBillingBridge::Request& request ) override
        {
            _listRequest.push_back( request );
            return _bAvailable == SW_TRUE;
        }
        void pollResults( vector<StorePurchaseFlow::IBillingBridge::Result>& outListResult ) override
        {
            outListResult.insert( outListResult.end(), _listResult.begin(), _listResult.end() );
            _listResult.clear();
        }
        void finishPurchase( string_view receiptPayload ) override { _listFinished.emplace_back( receiptPayload ); }

        void pushPurchased( string_view payload )
        {
            StorePurchaseFlow::IBillingBridge::Result& result = _listResult.emplace_back();
            result._status                                    = StoreBillingStatus::Purchased;
            result._receiptPayload                            = string( payload );
        }
    };

    /** @brief 흐름 + 가짜 서버 + 가짜 다리입니다. */
    struct PurchaseFlowFixture
    {
        EconomyClientFixture              _client{};
        FakeBillingBridge                 _bridge{};
        vector<StorePurchaseFlow::Report> _listReport{};
        OfferCatalog                      _offers{};
        StorePurchaseFlow                 _flow;

        PurchaseFlowFixture()
            : _flow{ _bridge, _client._economy, _offers, SW_DELEGATE_METHOD( StorePurchaseFlow::ReportDelegate, &PurchaseFlowFixture::onReport, this ) }
        {
            SW_EXPECT_TRUE( _offers.loadFromDetachedText(
                R"(<OfferCatalog><Offer id="gem100" payAmount="1200"><Product store="google" id="gem100"/><Grant asset="cur.gem_paid" amount="100"/></Offer></OfferCatalog>)", "test" ) );
        }

        void onReport( const StorePurchaseFlow::Report& report ) { _listReport.push_back( report ); }

        void poll()
        {
            _flow.update();
            _client.poll();
        }
    };

    /** @brief 내구도 40 인 서버 장비 하나를 가진 계정과 그 가방입니다. 서버는 마모를 한 번에 10 까지 받는다. */
    struct WearReportFixture
    {
        static constexpr uint64 kInstanceID = 0xab;

        EconomyClientFixture _client{};
        ItemCatalog          _catalog{};
        Inventory            _bag{ _catalog, 2 };

        WearReportFixture()
        {
            SW_EXPECT_TRUE( _catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="core" category="Armor" slot="Head" durability="40"/></ItemCatalog>)", "WearReportFixture" ) );
            LedgerItem core;
            core._assetID           = LedgerAssetID::parseOrEmpty( "item.core-00000000000000ab" );
            core._state._durability = 40.0f;
            EconomyTestReply& reply = _client._service._reply;
            reply._listBalance.push_back( LedgerBalance{ core._assetID, 1 } );
            reply._listItem.push_back( core );
            reply._maxWearPerReport = 10.0f;
            (void)_client._economy.call<EconomyGetWalletMethod>( OnlineReplyDelegate<EconomyWalletReply>{} );
            _client.poll();
        }

        /** @brief 서버 장비를 가방에 비춘 뒤 보이는 내구도입니다. */
        float32 readShownDurability()
        {
            SW_EXPECT_EQUAL( 0, _client._economy.applyLedgerEquipment( _bag, nullptr ) );
            const optional<int32> held = _bag.findFirstSlot( hashed_string( "core" ) );
            SW_EXPECT_TRUE( held.has_value() );
            return held.has_value() ? _bag.getSlot( *held )._durability : -1.0f;
        }
    };
} // namespace

/** @brief [EconomyClientTest] 지갑 응답은 캐시를 통째로 바꾸고, 구매 응답은 바뀐 것만 덮는다. 고칠 때마다 판이 오른다 */
SW_TEST_CASE( EconomyClientTest, RepliesUpdateTheCache )
{
    EconomyClientFixture fixture;
    EconomyReplyRecorder recorder;
    fixture._service._reply._listBalance = {
        LedgerBalance{LedgerAssetID::parseOrEmpty( "cur.gold" ), 10},
        LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gem" ),  5}
    };
    (void)fixture._economy.call<EconomyGetWalletMethod>( recorder.makeDelegate<EconomyGetWalletMethod>() );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), recorder._listReply.size() );
    SW_EXPECT_EQUAL( int64( 10 ), fixture._economy.getBalance( "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 5 ), fixture._economy.getBalance( "cur.gem" ) );
    const uint32 revision = fixture._economy.getRevision();

    fixture._service._reply._listBalance = {
        LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 3 }
    };
    EconomyPurchaseRequest purchase;
    purchase._offerID = "offer";
    (void)fixture._economy.call<EconomyPurchaseMethod>( purchase, recorder.makeDelegate<EconomyPurchaseMethod>(), NetIdempotencyKey{} );
    fixture.poll();
    SW_EXPECT_EQUAL( int64( 3 ), fixture._economy.getBalance( "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 5 ), fixture._economy.getBalance( "cur.gem" ) ); // 답에 없는 자산은 그대로다
    SW_EXPECT_NOT_EQUAL( revision, fixture._economy.getRevision() );

    fixture._service._reply._listBalance = {
        LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 1 }
    };
    (void)fixture._economy.call<EconomyGetWalletMethod>( recorder.makeDelegate<EconomyGetWalletMethod>() );
    fixture.poll();
    SW_EXPECT_EQUAL( int64( 0 ), fixture._economy.getBalance( "cur.gem" ) ); // 스냅샷에 없으면 없다
}

/** @brief [EconomyClientTest] 결함: 지갑 응답 하나에 잔액 1024 개까지만 실려 그보다 많이 가진 계정은 지갑을 읽지 못했다. 쪽을 이어 받아 전부 캐시에 든다 */
SW_TEST_CASE( EconomyClientTest, WalletPastTheOldCapArrivesInPages )
{
    constexpr int32      kBalanceCount = 1500;
    EconomyClientFixture fixture;
    for ( int32 index = 0; index < kBalanceCount; ++index )
    {
        StringBuilder<constant::buffer::kMax64> assetID;
        assetID.appendFormat( "item.part%#", index );
        fixture._service._reply._listBalance.push_back( LedgerBalance{ LedgerAssetID::parseOrEmpty( assetID.toString() ), index + 1 } );
    }
    (void)fixture._economy.call<EconomyGetWalletMethod>( OnlineReplyDelegate<EconomyWalletReply>{} );
    for ( int32 page = 0; page < 6; ++page )
    {
        fixture.poll();
    }
    SW_EXPECT_EQUAL( size_t( kBalanceCount ), fixture._economy.getBalances().size() );
    SW_EXPECT_EQUAL( int64( kBalanceCount ), fixture._economy.getBalance( "item.part1499" ) );
}

/** @brief [EconomyProtocolTest] 결함: 창고 · 잔액 목록 1024 개, 장비의 칸 · 부옵션 · 앞 형태 8 개에서 막혔다. 수는 콘텐츠가 정하고 응답 본문을 왕복한다 */
SW_TEST_CASE( EconomyProtocolTest, ListsPastTheOldCapsRoundTrip )
{
    const LedgerAssetID wood = LedgerAssetID::parseOrEmpty( "item.wood" );
    EconomyStashReply   stash;
    stash._listStash.assign( 1500, LedgerBalance{ wood, 3 } );
    stash._listBalance.assign( 1500, LedgerBalance{ wood, 4 } );
    test::NetBodyTestUtil::expectPayloadRoundTrips( stash );

    EconomyWalletReply wallet;
    LedgerItem&        blade = wallet._listItem.emplace_back();
    blade._assetID           = LedgerAssetID::parseOrEmpty( "item.blade-00000000000000ab" );
    blade._state._listSocketed.assign( 20, wood );
    blade._state._listRoll.assign( 20, LedgerItemOption{ "attack", 7 } );
    blade._state._listPastForm.assign( 20, wood );
    SW_EXPECT_TRUE( blade._state.isValid() );
    test::NetBodyTestUtil::expectPayloadRoundTrips( wallet );
}

/** @brief [EconomyClientTest] 지갑 쪽을 모으는 동안 온 잔액 알림이 먼저 읽은 쪽의 옛 값에 덮이지 않고, 끝 쪽까지는 캐시를 바꾸지 않는다 */
SW_TEST_CASE( EconomyClientTest, ChangeDuringWalletPagesSurvives )
{
    const LedgerAssetID  gold = LedgerAssetID::parseOrEmpty( "cur.gold" );
    const LedgerAssetID  wood = LedgerAssetID::parseOrEmpty( "item.wood" );
    EconomyClientFixture fixture; // 답을 받지 않는다(poll 안 함). 쪽은 테스트가 넣는다
    EconomyClient&       client = fixture._economy;
    EconomyWalletReply   first;
    first._listBalance = { LedgerBalance{ gold, 10 } };
    first._nextAssetID = gold;
    client.onCallSucceeded( NetMessageKey<EconomyGetWalletMethod>{}, EconomyWalletRequest{}, first );
    SW_EXPECT_EQUAL( int64( 0 ), client.getBalance( "cur.gold" ) );

    EconomyBalanceChanged changed;
    changed._listBalance = { LedgerBalance{ gold, 7 } };
    client.onPush( NetMessageKey<EconomyBalanceChangedPush>{}, changed );
    EconomyWalletReply last;
    last._listBalance = { LedgerBalance{ wood, 2 } };
    client.onCallSucceeded( NetMessageKey<EconomyGetWalletMethod>{}, EconomyWalletRequest{ gold }, last );
    SW_EXPECT_EQUAL( int64( 7 ), client.getBalance( "cur.gold" ) );
    SW_EXPECT_EQUAL( int64( 2 ), client.getBalance( "item.wood" ) );

    client.onCallSucceeded( NetMessageKey<EconomyGetWalletMethod>{}, EconomyWalletRequest{ gold }, last ); // 이미 다 모은 지갑의 늦은 쪽
    SW_EXPECT_EQUAL( int64( 7 ), client.getBalance( "cur.gold" ) );
}

/** @brief [EconomyClientTest] 실패한 답은 캐시를 바꾸지 않고 결과를 그대로 넘긴다 */
SW_TEST_CASE( EconomyClientTest, FailedReplyChangesNothing )
{
    EconomyClientFixture fixture;
    EconomyReplyRecorder recorder;
    fixture._service._reply._result      = EconomyResult::LimitReached;
    fixture._service._reply._listBalance = {
        LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 99 }
    };
    EconomyPurchaseRequest purchase;
    purchase._offerID = "offer";
    (void)fixture._economy.call<EconomyPurchaseMethod>( purchase, recorder.makeDelegate<EconomyPurchaseMethod>(), NetIdempotencyKey{} );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), recorder._listReply.size() );
    SW_EXPECT_TRUE( recorder._listReply[0]._result == EconomyResult::LimitReached );
    SW_EXPECT_EQUAL( int64( 0 ), fixture._economy.getBalance( "cur.gold" ) );
}

/** @brief [EconomyClientTest] 구매 · 지급의 멱등 키: 비어 있으면 새로 만들고 답이 돌려주며, 그 키를 넘기면 서버가 같은 키로 알아 기억한 답을 준다(서비스는 다시 불리지 않는다). 키는 호출마다 다르다 */
SW_TEST_CASE( EconomyClientTest, IdempotencyKeyIsKeptForRetries )
{
    EconomyClientFixture fixture;
    EconomyReplyRecorder recorder;
    EconomyRedeemRequest redeem;
    redeem._storeName = "google";
    redeem._payload   = "p|t";
    (void)fixture._economy.call<EconomyRedeemReceiptMethod>( redeem, recorder.makeDelegate<EconomyRedeemReceiptMethod>(), NetIdempotencyKey{} );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), recorder._listReply.size() );
    const NetIdempotencyKey first = recorder._listReply[0]._idempotencyKey;
    SW_EXPECT_TRUE( first.isValid() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._service._listKey.size() );
    SW_EXPECT_TRUE( fixture._service._listKey[0] == first );

    (void)fixture._economy.call<EconomyRedeemReceiptMethod>( redeem, recorder.makeDelegate<EconomyRedeemReceiptMethod>(), first );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 2 ), recorder._listReply.size() );
    SW_EXPECT_TRUE( recorder._listReply[1]._idempotencyKey == first );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._service._listKey.size() ); // 다른 키를 보냈다면 서비스가 다시 불렸다

    (void)fixture._economy.call<EconomyRedeemReceiptMethod>( redeem, recorder.makeDelegate<EconomyRedeemReceiptMethod>(), NetIdempotencyKey{} );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._service._listKey.size() );
    SW_EXPECT_FALSE( fixture._service._listKey[1] == first );
}

/** @brief [EconomyClientTest] 연결 전 요청은 보내지 않고 요청 함수 안에서 공통 범주 `kUnavailable` 로 끝난다 */
SW_TEST_CASE( EconomyClientTest, RequestBeforeInitializeFailsAtOnce )
{
    EconomyClient        client;
    EconomyReplyRecorder recorder;
    const uint64         requestID = client.call<EconomyGetWalletMethod>( recorder.makeDelegate<EconomyGetWalletMethod>() );
    SW_REQUIRE_EQUAL( size_t( 1 ), recorder._listReply.size() );
    SW_EXPECT_EQUAL( requestID, recorder._listReply[0]._requestID );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, recorder._listReply[0]._errorCode );
    SW_EXPECT_EQUAL( SW_FALSE, recorder._listReply[0]._bConnectionLost );
}

/** @brief [EconomyClientTest] 답을 기다리던 요청이 연결과 함께 끊기면(로그아웃) 저장소 장애와 같은 코드라도 끊김이었음을 안다. 구분이 없으면 정상 로그아웃이 화면마다 경고를 남긴다 */
SW_TEST_CASE( EconomyClientTest, RequestLostWithTheConnectionSaysSo )
{
    EconomyClientFixture fixture;
    EconomyReplyRecorder recorder;
    (void)fixture._economy.call<EconomyGetWalletMethod>( recorder.makeDelegate<EconomyGetWalletMethod>() );
    fixture._rig._clients.drop( fixture._clientIndex );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), recorder._listReply.size() );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, recorder._listReply[0]._errorCode );
    SW_EXPECT_EQUAL( SW_TRUE, recorder._listReply[0]._bConnectionLost );
}

/** @brief [EconomyClientTest] 잔액 변경 알림은 캐시를 덮고, 다른 알림은 무시한다. 캐시는 지갑으로 비친다 */
SW_TEST_CASE( EconomyClientTest, BalancePushOverwritesTheCache )
{
    EconomyClient client;
    EconomyClientTestAccess::applyBalances( client, {
                                                        LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 10 }
    },
                                            EconomyBalanceUpdate::Snapshot );

    EconomyBalanceChanged changed;
    changed._listBalance = {
        LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gold" ), -5 }
    };
    BitWriter writer;
    SW_REQUIRE_TRUE( EconomyProtocol::MessageTypes::write( writer, changed ) );
    {
        BitReader reader( writer.getBytes().data(), writer.getByteCount() );
        client.onServicePush( static_cast<uint16>( EconomyProtocol::Table::getPushTypeOf<EconomyBalanceChangedPush>() + 1 ), reader );
    }
    SW_EXPECT_EQUAL( int64( 10 ), client.getBalance( "cur.gold" ) );
    {
        BitReader reader( writer.getBytes().data(), writer.getByteCount() );
        client.onServicePush( EconomyProtocol::Table::getPushTypeOf<EconomyBalanceChangedPush>(), reader );
    }
    SW_EXPECT_EQUAL( int64( -5 ), client.getBalance( "cur.gold" ) );

    Wallet wallet;
    client.applyLedgerBalances( wallet );
    SW_EXPECT_EQUAL( int64( -5 ), wallet.getBalance( hashed_string{ "gold" } ) );
}

/** @brief [EconomyClientStateTest] 지갑: `cur.` 자산만 차이만큼 맞추고(빚 포함) 다른 접두어는 건너뛴다. 스냅샷이 아니면 목록에 없는 통화를 건드리지 않는다 */
SW_TEST_CASE( EconomyClientStateTest, WalletFollowsTheLedger )
{
    Wallet wallet;
    wallet.add( hashed_string{ "gold" }, 50 );
    wallet.add( hashed_string{ "gem" }, 7 );
    EconomyBalanceSyncUtil::applyToWallet( {
                                               LedgerBalance{    LedgerAssetID::parseOrEmpty( "cur.gold" ), 80},
                                               LedgerBalance{  LedgerAssetID::parseOrEmpty( "item.stone" ),  3},
                                               LedgerBalance{LedgerAssetID::parseOrEmpty( "custom.thing" ),  9},
                                               LedgerBalance{        LedgerAssetID::parseOrEmpty( "cur." ),  1}
    },
                                           false, wallet );
    SW_EXPECT_EQUAL( int64( 80 ), wallet.getBalance( hashed_string{ "gold" } ) );
    SW_EXPECT_EQUAL( int64( 7 ), wallet.getBalance( hashed_string{ "gem" } ) );
    SW_EXPECT_EQUAL( size_t( 2 ), wallet.getBalances().size() );

    EconomyBalanceSyncUtil::applyToWallet( {
                                               LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gold" ), -20 }
    },
                                           false, wallet );
    SW_EXPECT_EQUAL( int64( -20 ), wallet.getBalance( hashed_string{ "gold" } ) );

    EconomyBalanceSyncUtil::applyToWallet( {
                                               LedgerBalance{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 1 }
    },
                                           true, wallet );
    SW_EXPECT_EQUAL( int64( 1 ), wallet.getBalance( hashed_string{ "gold" } ) );
    SW_EXPECT_EQUAL( int64( 0 ), wallet.getBalance( hashed_string{ "gem" } ) ); // 스냅샷에 없으면 0 이다
}

/** @brief [EconomyClientStateTest] 장비 개체는 서버 id 를 든 슬롯이 된다 — 두 번 맞춰도 하나고, 로컬 수량에 세지 않으며, 로컬 강화 대상이 아니다. 낀 것은 가방에 또 넣지 않고 잃으면 빠진다 */
SW_TEST_CASE( EconomyClientStateTest, EquipmentInstanceMirrorsOnce )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="core" category="Armor" slot="Head"/></ItemCatalog>)", "EconomyClientStateTest" ) );
    Inventory           bag{ catalog, 2 };
    Equipment           equipment{ catalog, "Head", nullptr, nullptr };
    const hashed_string core{ "core" };
    const LedgerAssetID asset = LedgerAssetID::parseOrEmpty( "item.core-00000000000000ab" );
    LedgerItemState     state;
    state._enhanceLevel = 3;
    const vector<LedgerBalance> listOwned{
        LedgerBalance{ asset, 1 }
    };
    const vector<LedgerItem> listItem{
        LedgerItem{ asset, state }
    };

    SW_EXPECT_EQUAL( 0, EconomyBalanceSyncUtil::applyItemsToInventory( listOwned, listItem, true, bag, &equipment ) );
    SW_EXPECT_EQUAL( 0, EconomyBalanceSyncUtil::applyItemsToInventory( listOwned, listItem, true, bag, &equipment ) );
    SW_EXPECT_EQUAL( 1, bag.countEmptySlots() ); // 두 번 맞춰도 칸 하나다
    SW_EXPECT_EQUAL( 0, bag.getItemCount( core ) );
    SW_EXPECT_FALSE( bag.consumeItem( core, 1 ) ); // 로컬에서 써 없애면 다음 반영이 되살린다(복제)
    const optional<int32> held = bag.findFirstSlot( core );
    SW_REQUIRE_TRUE( held.has_value() );
    SW_EXPECT_EQUAL( uint64( 0xab ), bag.getSlot( *held )._instanceID );
    SW_EXPECT_EQUAL( int32( 3 ), bag.getSlot( *held )._enhanceLevel );
    SW_EXPECT_TRUE( ItemWorkshop::findTarget( bag, equipment, hashed_string{}, *held ) == nullptr );

    SW_REQUIRE_TRUE( equipment.equipFromInventory( bag, *held, hashed_string{} ) == EquipResult::Ok );
    SW_EXPECT_EQUAL( 0, EconomyBalanceSyncUtil::applyItemsToInventory( listOwned, listItem, true, bag, &equipment ) );
    SW_EXPECT_FALSE( bag.findFirstSlot( core ).has_value() ); // 낀 개체를 가방에 또 넣지 않는다

    SW_EXPECT_EQUAL( 0, EconomyBalanceSyncUtil::applyItemsToInventory( {}, listItem, true, bag, &equipment ) );
    SW_EXPECT_TRUE( equipment.findEquipped( hashed_string( "Head" ) ) == nullptr );
    SW_EXPECT_FALSE( bag.findFirstSlot( core ).has_value() );
}

/** @brief [EconomyClientStateTest] 장비 칸이 없는 게임의 가방에도 비친다. 그 게임의 카탈로그에 없는 장비는 넣지 않고 못 넣은 수로 센다(정의 없는 칸이 자리를 막지 않는다) */
SW_TEST_CASE( EconomyClientStateTest, BagWithoutEquipmentSkipsUnknownDefinitions )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="core" category="Armor" slot="Head" durability="40"/></ItemCatalog>)", "EconomyClientStateTest" ) );
    Inventory                   bag{ catalog, 4 };
    const LedgerAssetID         known   = LedgerAssetID::parseOrEmpty( "item.core-0000000000000001" );
    const LedgerAssetID         unknown = LedgerAssetID::parseOrEmpty( "item.helm-0000000000000002" );
    const vector<LedgerBalance> listOwned{
        LedgerBalance{unknown, 1},
        LedgerBalance{  known, 1}
    };
    const vector<LedgerItem> listItem{
        LedgerItem{unknown, {}},
        LedgerItem{  known, {}}
    };
    SW_EXPECT_EQUAL( 1, EconomyBalanceSyncUtil::applyItemsToInventory( listOwned, listItem, true, bag, nullptr ) );
    SW_EXPECT_EQUAL( 3, bag.countEmptySlots() );
    const optional<int32> held = bag.findFirstSlot( hashed_string( "core" ) );
    SW_REQUIRE_TRUE( held.has_value() );
    SW_EXPECT_NEAR( 0.0f, bag.getSlot( *held )._durability, 1.0e-6f ); // 서버가 다 닳았다고 적은 장비를 새것으로 채우지 않는다

    SW_EXPECT_EQUAL( 0, EconomyBalanceSyncUtil::applyItemsToInventory( {}, listItem, true, bag, nullptr ) );
    SW_EXPECT_EQUAL( 4, bag.countEmptySlots() );
}

/** @brief [EconomyClientTest] 마모 보고가 일시 오류로 끝나면 같은 키 · 같은 본문으로 다시 보내고, 그사이 닳은 것은 새 키로 따로 간다. 원장에 적히기 전에도 보이는 내구도가 되돌아가지 않는다 */
SW_TEST_CASE( EconomyClientTest, WearReportRetriesWithTheSameKey )
{
    WearReportFixture   fixture;
    FakeEconomyService& service = fixture._client._service;
    EconomyClient&      economy = fixture._client._economy;
    economy.reportWear( WearReportFixture::kInstanceID, 3.0f );
    SW_EXPECT_NEAR( 37.0f, fixture.readShownDurability(), 1.0e-4f );

    service._reply._wearErrorCode = OnlineError::kUnavailable;
    SW_EXPECT_TRUE( economy.flushWear() );
    SW_EXPECT_FALSE( economy.flushWear() ); // 응답을 기다린다
    fixture._client.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), service._listWear.size() );
    economy.reportWear( WearReportFixture::kInstanceID, 2.0f );
    SW_EXPECT_NEAR( 35.0f, fixture.readShownDurability(), 1.0e-4f );

    service._reply._wearErrorCode = OnlineError::kOk;
    SW_EXPECT_TRUE( economy.flushWear() );
    fixture._client.poll();
    fixture._client.poll(); // 남은 것은 응답을 받은 뒤 이어 나간다
    SW_REQUIRE_EQUAL( size_t( 3 ), service._listWear.size() );
    SW_EXPECT_NEAR( 3.0f, service._listWear[1]._wear, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, service._listWear[2]._wear, 1.0e-4f );
    SW_REQUIRE_EQUAL( size_t( 3 ), service._listKey.size() );
    SW_EXPECT_TRUE( service._listKey[0] == service._listKey[1] );
    SW_EXPECT_FALSE( service._listKey[1] == service._listKey[2] );
    SW_EXPECT_NEAR( 35.0f, fixture.readShownDurability(), 1.0e-4f );
    SW_EXPECT_FALSE( economy.flushWear() );
}

/** @brief [EconomyClientTest] 서버 상한을 넘는 마모는 나눠 보낸다. 거절된 보고는 버려 원장의 내구도로 돌아가고, 갖지 않은 개체의 마모는 쌓지 않는다 */
SW_TEST_CASE( EconomyClientTest, WearReportSplitsAndDropsRefused )
{
    WearReportFixture   fixture;
    FakeEconomyService& service = fixture._client._service;
    EconomyClient&      economy = fixture._client._economy;
    economy.reportWear( 0xcd, 5.0f );
    SW_EXPECT_FALSE( economy.flushWear() );

    economy.reportWear( WearReportFixture::kInstanceID, 25.0f );
    SW_EXPECT_TRUE( economy.flushWear() );
    for ( int32 round = 0; round < 3; ++round )
    {
        fixture._client.poll();
    }
    SW_REQUIRE_EQUAL( size_t( 3 ), service._listWear.size() );
    SW_EXPECT_NEAR( 10.0f, service._listWear[0]._wear, 1.0e-4f );
    SW_EXPECT_NEAR( 10.0f, service._listWear[1]._wear, 1.0e-4f );
    SW_EXPECT_NEAR( 5.0f, service._listWear[2]._wear, 1.0e-4f );
    SW_EXPECT_NEAR( 15.0f, fixture.readShownDurability(), 1.0e-4f );

    service._reply._result = EconomyResult::LimitReached;
    economy.reportWear( WearReportFixture::kInstanceID, 14.0f );
    SW_EXPECT_TRUE( economy.flushWear() );
    fixture._client.poll();
    fixture._client.poll();
    SW_EXPECT_EQUAL( size_t( 4 ), service._listWear.size() ); // 남은 4 도 버린다
    SW_EXPECT_FALSE( economy.flushWear() );
    SW_EXPECT_NEAR( 15.0f, fixture.readShownDurability(), 1.0e-4f );
}

/** @brief [StorePurchaseFlowTest] 월 결제 한도: 딱 한도까지는 열고 1 원이라도 넘으면 막는다. 이번 달 금액을 모르면 막고, 한도가 없으면 언제나 연다 */
SW_TEST_CASE( StorePurchaseFlowTest, MonthlyLimitBoundary )
{
    const optional<int32> limit{ 70000 };
    SW_EXPECT_TRUE( StorePurchaseFlowTestAccess::isWithinMonthlyLimit( optional<int64>{ 68800 }, 1200, limit ) );
    SW_EXPECT_FALSE( StorePurchaseFlowTestAccess::isWithinMonthlyLimit( optional<int64>{ 68801 }, 1200, limit ) );
    SW_EXPECT_FALSE( StorePurchaseFlowTestAccess::isWithinMonthlyLimit( optional<int64>{}, 1200, limit ) );
    SW_EXPECT_TRUE( StorePurchaseFlowTestAccess::isWithinMonthlyLimit( optional<int64>{}, 1200, optional<int32>{} ) );
}

/** @brief [StorePurchaseFlowTest] 앞 결제가 끝나기 전에는 새 결제를 열지 않고, 카탈로그에 없는 상품은 열지 않는다 */
SW_TEST_CASE( StorePurchaseFlowTest, OneOpenPurchaseAtATime )
{
    SW_EXPECT_LOG( "StorePurchaseFlow.PurchaseOpen" );
    SW_EXPECT_LOG( "StorePurchaseFlow.UnknownProduct" );
    PurchaseFlowFixture fixture;
    SW_EXPECT_FALSE( fixture._flow.begin( kAccount, "gem999" ) );
    SW_EXPECT_TRUE( fixture._flow.begin( kAccount, "gem100" ) );
    SW_EXPECT_FALSE( fixture._flow.begin( kAccount, "gem100" ) );
    fixture._bridge._listResult.emplace_back()._status = StoreBillingStatus::Cancelled;
    fixture.poll();
    SW_EXPECT_TRUE( fixture._flow.begin( kAccount, "gem100" ) );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._bridge._listRequest.size() );
}

/** @brief [StorePurchaseFlowTest] 구매 요청에 그 계정의 토큰이 실린다 — UUID 모양(애플)이고 64 자 이하(구글)다. 로그인 전 · 빈 상품은 스토어를 열지 않는다 */
SW_TEST_CASE( StorePurchaseFlowTest, BeginCarriesTheBuyerToken )
{
    SW_EXPECT_LOG( "StorePurchaseFlow.CannotBegin" );
    PurchaseFlowFixture fixture;
    SW_EXPECT_TRUE( fixture._flow.begin( kAccount, "gem100" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._bridge._listRequest.size() );
    SW_EXPECT_EQUAL( string( "gem100" ), fixture._bridge._listRequest[0]._productID );
    SW_EXPECT_EQUAL( string( "01234567-89ab-4000-8000-00000000cdef" ), fixture._bridge._listRequest[0]._buyerToken );
    SW_EXPECT_EQUAL( ReceiptBuyerToken::make( kAccount ), fixture._bridge._listRequest[0]._buyerToken );

    SW_EXPECT_FALSE( fixture._flow.begin( 0, "gem100" ) );
    SW_EXPECT_FALSE( fixture._flow.begin( kAccount, "" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._bridge._listRequest.size() );

    fixture._bridge._listResult.emplace_back()._status = StoreBillingStatus::Cancelled; // 앞 결제를 끝낸다
    fixture.poll();
    fixture._bridge._bAvailable = SW_FALSE;
    SW_EXPECT_FALSE( fixture._flow.begin( kAccount, "gem100" ) ); // 스토어를 쓸 수 없다
}

/** @brief [StorePurchaseFlowTest] 결제된 영수증을 스토어 이름과 함께 서버에 내고, 지급되면 거래를 마친 뒤 알린다 */
SW_TEST_CASE( StorePurchaseFlowTest, PurchasedIsRedeemedThenFinished )
{
    PurchaseFlowFixture fixture;
    fixture._bridge.pushPurchased( "gem100|TOKEN" );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._client._service._listRedeem.size() );
    SW_EXPECT_EQUAL( string( "google" ), fixture._client._service._listRedeem[0]._storeName );
    SW_EXPECT_EQUAL( string( "gem100|TOKEN" ), fixture._client._service._listRedeem[0]._payload );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listReport.size() );
    SW_EXPECT_TRUE( fixture._listReport[0]._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture._listReport[0]._bRetryable == SW_FALSE );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._bridge._listFinished.size() );
    SW_EXPECT_EQUAL( string( "gem100|TOKEN" ), fixture._bridge._listFinished[0] );
}

/** @brief [StorePurchaseFlowTest] 스토어에 닿지 못한 서버 답은 거래를 마치지 않고 다시 낼 수 있다. 다시 내면 같은 멱등 키이고, 지급되면 마친다 */
SW_TEST_CASE( StorePurchaseFlowTest, PendingRedeemRetriesWithTheSameKey )
{
    PurchaseFlowFixture fixture;
    fixture._client._service._reply._result = EconomyResult::ReceiptPending;
    fixture._bridge.pushPurchased( "gem100|TOKEN" );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listReport.size() );
    SW_EXPECT_TRUE( fixture._listReport[0]._bRetryable == SW_TRUE );
    SW_EXPECT_TRUE( fixture._bridge._listFinished.empty() );

    fixture._client._service._reply._result = EconomyResult::Ok;
    const StorePurchaseFlow::Report pending = fixture._listReport[0];
    fixture._flow.retryRedeem( pending );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._client._service._listKey.size() );
    SW_EXPECT_TRUE( fixture._client._service._listKey[0] == fixture._client._service._listKey[1] );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._bridge._listFinished.size() );

    fixture._flow.retryRedeem( fixture._listReport[1] ); // 끝난 결과는 다시 내지 않는다
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._client._service._listKey.size() );
}

/** @brief [StorePurchaseFlowTest] 거절된 영수증은 마치지 않는다 — 다음 기동에 스토어가 다시 내 맞는 계정이 받을 수 있다. 토큰이 빠졌으면 원인을 로그로 말한다. 환불된 거래는 마친다 */
SW_TEST_CASE( StorePurchaseFlowTest, RefusedPurchaseStaysOpen )
{
    SW_EXPECT_LOG( "StorePurchaseFlow.BuyerTokenMissing" );
    PurchaseFlowFixture fixture;
    for ( EconomyResult result : { EconomyResult::NotPurchaser, EconomyResult::BuyerTokenMissing, EconomyResult::ReceiptInvalid } )
    {
        fixture._client._service._reply._result = result;
        fixture._bridge.pushPurchased( "gem100|TOKEN" );
        fixture.poll();
        SW_EXPECT_TRUE( fixture._bridge._listFinished.empty() );
        SW_EXPECT_TRUE( fixture._listReport.back()._result == result );
        SW_EXPECT_TRUE( fixture._listReport.back()._bRetryable == SW_FALSE );
    }
    fixture._client._service._reply._result = EconomyResult::ReceiptRefunded;
    fixture._bridge.pushPurchased( "gem100|TOKEN" );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._bridge._listFinished.size() );
}

/**
 * @brief [StorePurchaseFlowTest] 이미 지급된 거래(AlreadyRedeemed)는 마친다 — 지급 전 부분 환불 뒤 응답을 잃은 재전송 · 분개 보존 정리 뒤 재전송이 이 답을 받는다
 * @details 변이: 마치는 조건에서 AlreadyRedeemed 를 빼면 마친 거래가 0 개라 진다(스토어가 기동마다 다시 내고, 구글 소비형은 다시 살 수 없다).
 */
SW_TEST_CASE( StorePurchaseFlowTest, AlreadyRedeemedPurchaseIsFinished )
{
    PurchaseFlowFixture fixture;
    fixture._client._service._reply._result = EconomyResult::AlreadyRedeemed;
    fixture._bridge.pushPurchased( "gem100|TOKEN" );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listReport.size() );
    SW_EXPECT_TRUE( fixture._listReport[0]._result == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_TRUE( fixture._listReport[0]._bRetryable == SW_FALSE );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._bridge._listFinished.size() );
    SW_EXPECT_EQUAL( string( "gem100|TOKEN" ), fixture._bridge._listFinished[0] );
}

/** @brief [StorePurchaseFlowTest] 취소 · 실패 · 보류는 서버에 내지 않고 그대로 알린다 */
SW_TEST_CASE( StorePurchaseFlowTest, UnpaidResultsNeverReachTheServer )
{
    PurchaseFlowFixture fixture;
    for ( StoreBillingStatus status : { StoreBillingStatus::Cancelled, StoreBillingStatus::Failed, StoreBillingStatus::Pending } )
    {
        StorePurchaseFlow::IBillingBridge::Result& result = fixture._bridge._listResult.emplace_back();
        result._status                                    = status;
        result._failureText                               = "text";
    }
    fixture.poll();
    SW_EXPECT_TRUE( fixture._client._service._listMethod.empty() );
    SW_REQUIRE_EQUAL( size_t( 3 ), fixture._listReport.size() );
    SW_EXPECT_TRUE( fixture._listReport[0]._billing == StoreBillingStatus::Cancelled );
    SW_EXPECT_EQUAL( string( "text" ), fixture._listReport[1]._failureText );
    SW_EXPECT_TRUE( fixture._listReport[2]._billing == StoreBillingStatus::Pending );
    SW_EXPECT_TRUE( fixture._bridge._listFinished.empty() );
}

/**
 * @brief [EconomyProtocolTest] 지급 · 환불 · 청약철회 분개 범위는 접두 표 하나로 만들고, 스토어 이름 검사는 세 범위가 모두 원장 규칙 안인지 본다
 * @details 변이: 이름 검사가 지급 범위만 보면 `kMaxStoreNameSize + 1` 자 이름이 등록을 지나 환불 · 청약철회 키에서 거절된다.
 */
SW_TEST_CASE( EconomyProtocolTest, JournalScopesShareOnePrefixTable )
{
    SW_EXPECT_EQUAL( string( "rcpt.google" ), EconomyProtocol::makeJournalScope( kEconomyJournalScopes._receipt, "google" ).value_or( string() ) );
    SW_EXPECT_EQUAL( string( "refund.google" ), EconomyProtocol::makeJournalScope( kEconomyJournalScopes._refund, "google" ).value_or( string() ) );
    SW_EXPECT_EQUAL( string( "withdraw.google" ), EconomyProtocol::makeJournalScope( kEconomyJournalScopes._withdraw, "google" ).value_or( string() ) );
    SW_EXPECT_FALSE( EconomyProtocol::makeJournalScope( kEconomyJournalScopes._receipt, "goo.gle" ).has_value() );
    SW_EXPECT_FALSE( EconomyProtocol::makeJournalScope( kEconomyJournalScopes._receipt, "" ).has_value() );

    const string longest( static_cast<size_t>( EconomyProtocol::kMaxStoreNameSize ), 's' );
    const string tooLong( static_cast<size_t>( EconomyProtocol::kMaxStoreNameSize + 1 ), 's' );
    SW_EXPECT_TRUE( EconomyProtocol::isValidStoreName( longest ) );
    SW_EXPECT_TRUE( EconomyProtocol::makeJournalScope( kEconomyJournalScopes._receipt, tooLong ).has_value() ); // 지급 범위만 보면 지나간다
    SW_EXPECT_FALSE( EconomyProtocol::isValidStoreName( tooLong ) );
}

SW_TEST_FILE_END()
