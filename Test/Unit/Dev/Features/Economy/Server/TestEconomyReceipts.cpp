// EconomyReceiptsTest — 결제 저장 규칙과 서비스(메모리 저장소 + 가짜 스토어): 영수증 지급은 거래당 한 번(다른 계정이면 AlreadyRedeemed), 샌드박스 · 모르는 상품 거절, 환불 회수는 빚을 허용하고 한 번만,
// 지급 전에 온 환불이 지급을 막음(읽기와 커밋 사이에 끼어든 환불 · 지급도 — 같은 영수증 상태 레코드를 다툰다), 회수 정책 Debt · Unspent, 구매자 대조(외부 로그인 연동 · 계정 토큰 · 묶지 않음), 청약철회는 쓰지 않은 만큼 · 기한 안 · 구매자만 · 환불과 겹치지 않음, 지갑 · 내역, 서비스의 멱등 키 요구 · 원장 보존 검사.
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Time/TimePointFwd.h"

#include "Dev/Features/Economy/Server/FakeReceiptValidator.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/ReceiptBuyerToken.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDeliveryRecord.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyMarketLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyService.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/SteamReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/LedgerAuditReport.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Features/Economy/Server/EconomyServiceTestAccess.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceAuditTestCount.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestEconomyReceipts )

using namespace sw;

namespace
{
    /** @struct EconomyStoreLogicTestAccess @brief `EconomyStoreLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EconomyStoreLogicTestAccess
    {
        static constexpr const utf8* kGetRefundCursorTable = "getRefundCursorTable";

        static const ServiceRecordTable<EconomyRefundCursorRecord>& getRefundCursorTable() { return test::ReflectedMethod<const ServiceRecordTable<EconomyRefundCursorRecord>&()>::callStatic<EconomyStoreLogic>( kGetRefundCursorTable ); }
    };

    /** @struct FakeReceiptValidatorTestAccess @brief `FakeReceiptValidator` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FakeReceiptValidatorTestAccess
    {
        static constexpr const utf8* kRefundBufferField = "_refundBuffer";

        static void pushRefund( FakeReceiptValidator& self, string_view transactionID, UnixMilliseconds refunded )
        {
            test::ReflectedFieldRead::edit<EventBuffer<ReceiptRefundNotification>>( self, kRefundBufferField ).push( ReceiptRefundNotification::makeWholeOrder( self.getStoreName(), transactionID, refunded ) );
        }
    };

    /** @brief 테스트의 경제 운영 값입니다(키트 설정 `_policy` — 코드 기본값이 없다). */
    EconomySettings makeEconomyPolicy()
    {
        EconomySettings policy;
        policy._withdrawalSpan              = Duration::fromMilliseconds( 604800000 );
        policy._refundCursorRetry           = Duration::fromMilliseconds( 30000 );
        policy._deliveryScanInterval        = Duration::fromMilliseconds( 300000 );
        policy._deliveryAlarmMargin         = Duration::fromMilliseconds( 86400000 );
        policy._deliveryScanMaxCount        = 200;
        policy._auditMinuteOfDay            = 270;
        policy._receiptRedeemLimit          = 1000; // 한 픽스처가 같은 계정으로 여러 번 지급한다. 창 한도는 `RedeemWindowIsPerAccount` 가 좁혀 본다
        policy._receiptRedeemSpan           = Duration::fromMilliseconds( 60000 );
        policy._maxPendingReceiptPerAccount = 4;
        policy._maxPendingReceiptCount      = 256;
        return policy;
    }

    /** @brief 값 1..100, 계정당 1 건, 1 시간 동안 파는 거래소입니다. */
    EconomyMarketSettings makeMarketSettings()
    {
        EconomyMarketSettings market;
        market._worldName           = "alpha";
        market._priceCurrency       = "cur.gold";
        market._minPrice            = 1;
        market._maxPrice            = 100;
        market._maxListingCount     = 1;
        market._listingDuration     = Duration::fromHours( 1 );
        market._expirySweepInterval = Duration::fromSeconds( 60 );
        market._expirySweepMaxCount = 64;
        market._requestSpan         = Duration::fromSeconds( 60 );
        market._requestLimit        = 30;
        return market;
    }

    constexpr AccountID        kBuyer = 42;
    constexpr AccountID        kOther = 43;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr Duration         kWindow = Duration::fromSeconds( 1 );

    constexpr UnixMilliseconds kFarDeadline = kNow + Duration::fromMilliseconds( 100000000 ); ///< 지급 알림의 기한 — 기한 경고를 보는 케이스만 가깝게 둔다

    const utf8* const kCurrencyXML = R"(<CurrencyCatalog>
  <Currency id="cur.gold"/>
  <Currency id="cur.gem_paid" paid="true"/>
</CurrencyCatalog>)";

    const utf8* const kOfferXML = R"(<OfferCatalog>
  <Offer id="gem_100" payAmount="1200">
    <Product store="fake" id="com.x.gem100"/>
    <Grant asset="cur.gem_paid" amount="100"/>
    <Grant asset="cur.gold" amount="10"/>
  </Offer>
  <Offer id="gold_5" payAmount="500">
    <Product store="fake" id="com.x.gold5"/>
    <Grant asset="cur.gold" amount="5"/>
  </Offer>
  <Offer id="blade" payAmount="1200">
    <Product store="fake" id="com.x.blade"/>
    <Grant asset="item.blade" amount="1"/>
  </Offer>
</OfferCatalog>)";

    /** @brief 계정 @p _linkedAccount 만 제공자 "steam" 의 주체 "S1" 에 연동된 가짜 연동 조회입니다. */
    class FakeExternalLinks final : public IAccountExternalLinks
    {
    public:
        AccountID          _linkedAccount{ kBuyer };
        ServiceStoreResult _read{ ServiceStoreResult::Ok };

        ServiceStoreResult readIsLinked( IServiceStoreConnection& connection, AccountID accountID, string_view provider, string_view subject, bool& outbLinked ) const override
        {
            (void)connection;
            outbLinked = accountID == _linkedAccount && provider == "steam" && subject == "S1";
            return _read;
        }
    };

    /** @brief 저장 규칙을 바로 부르는 묶음입니다. */
    struct ReceiptFixture
    {
        MemoryServiceDatabase _database;
        CurrencyCatalog       _currencies;
        OfferCatalog          _offers;
        ItemCatalog           _items;               ///< 상품 `blade` 가 주는 장비의 정의. 서비스는 이것과 대조해 상품 카탈로그를 받는다
        EconomyServiceResult  _lastServiceResult{}; ///< 마지막 `redeem` · `withdraw` 의 결과이다. 공통 범주면 응답은 뜻이 없다

        ReceiptFixture()
            : _database{}
            , _currencies{}
            , _offers{}
            , _items{}
            , _lastServiceResult{}
        {
            SW_EXPECT_TRUE( _currencies.loadFromDetachedText( kCurrencyXML, "test" ) );
            SW_EXPECT_TRUE( _offers.loadFromDetachedText( kOfferXML, "test" ) );
            SW_EXPECT_TRUE( _items.loadFromDetachedText( R"(<ItemCatalog><Item id="blade" category="Weapon" slot="MainHand" durability="40"/></ItemCatalog>)", "test" ) );
        }

        EconomyRedeemReply redeem( AccountID accountID, string_view transactionID = "tx1", ReceiptStatus status = ReceiptStatus::Valid, string_view productID = "com.x.gem100", bool bSandbox = false, bool bAcceptSandbox = false )
        {
            return redeemVia( _database, accountID, transactionID, status, productID, bSandbox, bAcceptSandbox );
        }

        /** @brief @p connection 으로 지급합니다(읽기와 커밋 사이에 다른 일을 끼우는 연결을 넘길 때). */
        EconomyRedeemReply redeemVia( IServiceStoreConnection& connection, AccountID accountID, string_view transactionID = "tx1", ReceiptStatus status = ReceiptStatus::Valid,
                                      string_view productID = "com.x.gem100", bool bSandbox = false, bool bAcceptSandbox = false )
        {
            EconomyStoreLogic::RedeemInput input;
            input._receipt._storeName     = "fake";
            input._receipt._transactionID = string( transactionID );
            input._receipt._status        = status;
            input._receipt._bSandbox      = bSandbox ? SW_TRUE : SW_FALSE;
            input._accountID              = accountID;
            input._now                    = kNow;
            input._bAcceptSandbox         = bAcceptSandbox ? SW_TRUE : SW_FALSE;
            input._receipt._listItem.push_back( ReceiptLineItem{ string( productID ), 1 } );
            return redeemInput( connection, input );
        }

        /** @brief 줄 @p listItem 을 산 주문을 지급합니다. */
        EconomyRedeemReply redeemItems( AccountID accountID, vector<ReceiptLineItem> listItem )
        {
            EconomyStoreLogic::RedeemInput input;
            input._receipt._storeName     = "fake";
            input._receipt._transactionID = "tx1";
            input._receipt._listItem      = std::move( listItem );
            input._receipt._status        = ReceiptStatus::Valid;
            input._accountID              = accountID;
            input._now                    = kNow;
            return redeemInput( _database, input );
        }

        EconomyRedeemReply redeemInput( IServiceStoreConnection& connection, const EconomyStoreLogic::RedeemInput& input )
        {
            EconomyRedeemReply reply;
            // 서비스와 같은 저장소 입구로 돈다 — 읽은 상태 레코드가 커밋 조건이 된다(저장 함수는 손으로 조건을 걸지 않는다)
            ServiceStoreEntryTestUtil::run( connection, [&]( IServiceStoreConnection& entry )
            { _lastServiceResult = EconomyStoreLogic::redeemReceipt( entry, _currencies, _offers, input, reply ); } );
            return reply;
        }

        /** @brief 규칙 @p binding 과 답의 구매자 @p storeBuyerID 로 지급합니다. */
        EconomyServiceResult redeemBound( AccountID accountID, ReceiptBuyerBinding binding, string_view storeBuyerID, const IAccountExternalLinks* pLinks, string_view transactionID = "tx1" )
        {
            EconomyStoreLogic::RedeemInput input;
            input._receipt._storeName                = "fake";
            input._receipt._transactionID            = string( transactionID );
            input._receipt._status                   = ReceiptStatus::Valid;
            input._receipt._storeBuyerID             = string( storeBuyerID );
            input._receipt._buyerRule._binding       = binding;
            input._receipt._buyerRule._loginProvider = "steam";
            input._pExternalLinks                    = pLinks;
            input._accountID                         = accountID;
            input._now                               = kNow;
            input._receipt._listItem.push_back( ReceiptLineItem{ "com.x.gem100", 1 } );
            EconomyRedeemReply reply;
            return EconomyStoreLogic::redeemReceipt( _database, _currencies, _offers, input, reply );
        }

        EconomyServiceResult refund( string_view transactionID = "tx1", vector<LedgerBalanceChange>* pOutListChange = nullptr )
        {
            return refundVia( _database, EconomyRefundRecoveryMode::Debt, transactionID, pOutListChange );
        }

        /** @brief @p connection 으로 회수 정책 @p recovery 의 환불을 처리합니다. */
        EconomyServiceResult refundVia( IServiceStoreConnection& connection, EconomyRefundRecoveryMode recovery, string_view transactionID = "tx1", vector<LedgerBalanceChange>* pOutListChange = nullptr ) const
        {
            ReceiptRefundNotification notification;
            notification._storeName     = "fake";
            notification._transactionID = string( transactionID );
            vector<LedgerBalanceChange> listChange;
            EconomyServiceResult        result = EconomyServiceResult::fail( OnlineError::kUnavailable );
            ServiceStoreEntryTestUtil::run( connection, [&]( IServiceStoreConnection& entry )
            { result = EconomyStoreLogic::revokeRefund( entry, _currencies, notification, recovery, kNow, listChange ); } );
            if ( pOutListChange != nullptr )
                *pOutListChange = listChange;
            return result;
        }

        /** @brief 상품 @p productID 를 @p quantity 개 돌려준 부분 환불(id @p refundID)을 Debt 정책으로 처리합니다. 상품이 비면 주문의 유일한 상품이다. */
        EconomyServiceResult refundUnits( string_view refundID, string_view productID, int64 quantity )
        {
            const ReceiptRefundNotification notification = ReceiptRefundNotification::makeUnits( "fake", "tx1", refundID, productID, quantity, kNow );
            vector<LedgerBalanceChange>     listChange;
            EconomyServiceResult            result = EconomyServiceResult::fail( OnlineError::kUnavailable );
            ServiceStoreEntryTestUtil::run( _database, [&]( IServiceStoreConnection& entry )
            { result = EconomyStoreLogic::revokeRefund( entry, _currencies, notification, EconomyRefundRecoveryMode::Debt, kNow, listChange ); } );
            return result;
        }

        EconomyWithdrawReply withdraw( AccountID accountID, UnixMilliseconds now = kNow, string_view transactionID = "tx1" )
        {
            EconomyStoreLogic::WithdrawInput input;
            input._storeName     = "fake";
            input._transactionID = string( transactionID );
            input._accountID     = accountID;
            input._now           = now;
            input._window        = kWindow;
            EconomyWithdrawReply reply;
            _lastServiceResult = EconomyStoreLogic::withdrawPurchase( _database, _currencies, input, reply );
            return reply;
        }

        int64 getBalanceOf( AccountID accountID, string_view assetID = "cur.gem_paid" ) { return test::LedgerTestUtil::readAccountBalance( _database, accountID, assetID ); }

        /** @brief 계정의 재화를 태웁니다(게임에서 쓴 것). */
        void spend( AccountID accountID, int64 amount, string_view assetID = "cur.gem_paid" )
        {
            StringBuilder<constant::buffer::kMax128> journalKey;
            journalKey.appendFormat( "test/spend/%#/%#", accountID, amount );
            test::LedgerTestUtil::spend( _database, accountID, assetID, amount, journalKey.view() );
        }

        /** @brief 401 일 뒤 운영과 같은 분개 쓸기 규칙을 돌려 분개(감사 내역)를 모두 지웁니다. 공급 합은 이월로 남는다. */
        void sweepJournal()
        {
            constexpr Duration          kRetention = Duration::fromSeconds( 401 * constant::time::kSecondsPerDay );
            ServiceTTLRule              rule       = LedgerStore::makeJournalTTLRule( kRetention );
            ServiceTTLRule::SweepReport sweepReport;
            SW_REQUIRE_TRUE( ServiceTTLRule::sweep( _database, rule, kNow + kRetention, 1000, 1000, sweepReport ) == ServiceStoreResult::Ok );
            SW_REQUIRE_TRUE( sweepReport._deletedCount > 0 );
            vector<ServiceRecord> listJournal;
            SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( _database, LedgerStore::getJournalTable(), { "", "", 1000 }, listJournal ) == ServiceStoreResult::Ok );
            SW_REQUIRE_TRUE( listJournal.empty() );
        }

        /** @brief 계정 @p accountID 를 탈퇴 정리와 같은 원장 길(묘비 · 소각 대기, 그 뒤 소각)로 지웁니다. */
        void deleteAccount( AccountID accountID )
        {
            ServiceTransaction deletion;
            LedgerStore::stageAccountDeletion( accountID, ( kNow + Duration::fromMilliseconds( 1 ) ).count(), deletion );
            SW_REQUIRE_TRUE( _database.commit( deletion ) == ServiceStoreResult::Ok );
            int32 burnedCount = 0;
            SW_REQUIRE_TRUE( LedgerStore::burnDeletedAccounts( _database, ( kNow + Duration::fromMilliseconds( 2 ) ).count(), 8, burnedCount ) == ServiceStoreResult::Ok );
            SW_EXPECT_EQUAL( 1, burnedCount );
        }
    };

    /**
     * @brief 첫 커밋 바로 앞에 같은 데이터베이스로 다른 일(지급 또는 환불)을 한 번 끼워 넣는 연결입니다.
     * @details 메모리 저장소는 호출마다 직렬이라 "읽기와 커밋 사이" 의 경쟁(감사 O-1)이 저절로 나지 않는다. 이 연결이 그 틈을 만든다.
     */
    class InterleavingConnection final : public IServiceStoreConnection
    {
    public:
        EconomyServiceResult _cutResult{}; ///< 끼워 넣은 일의 결과

        enum class Cut : uint8
        {
            Redeem = 0, ///< 끼우는 일은 kBuyer 의 tx1 지급이다
            Refund      ///< 끼우는 일은 tx1 환불(Debt)이다
        };

        InterleavingConnection( ReceiptFixture& fixture, Cut cut )
            : _rig{ fixture }
            , _cut{ cut }
        {
        }

        ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override { return _rig._database.readRecord( table, key, outRecord ); }

    protected:
        ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override
        {
            return ServiceStoreTestAccess::listRecords( _rig._database, table, query, outListRecord );
        }
        ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override
        {
            if ( _bCutDone == SW_FALSE )
            {
                _bCutDone = SW_TRUE;
                if ( _cut == Cut::Redeem )
                {
                    (void)_rig.redeem( kBuyer );
                    _cutResult = _rig._lastServiceResult;
                }
                else
                {
                    _cutResult = _rig.refund();
                }
            }
            return ServiceCommitRunner::commitOnce( _rig._database, transaction, pOutInfo );
        }

    private:
        ReceiptFixture& _rig;
        Cut             _cut;
        uint8           _bCutDone{ SW_FALSE };
    };

    /** @brief 환불 조회 기준 시각을 쓰는 가짜 제공자입니다. 서비스와 주고받은 것을 기록하고, 판단은 `StoreReceiptValidator` 쪽 테스트가 본다. */
    class CursorRecordingValidator final : public IReceiptValidator
    {
    public:
        vector<UnixMilliseconds> _listRestored{};
        ReceiptBuyerRule         _buyerRule{};
        UnixMilliseconds         _moved{}; ///< 유닉스 시각 0 이 아니면 다음 `takeRefundCursor` 가 내준다

        const utf8*             getStoreName() const override { return "cursor"; }
        const ReceiptBuyerRule& getBuyerRule() const override { return _buyerRule; }
        void                    submitValidation( const ReceiptValidationRequest& request, UnixMilliseconds now ) override
        {
            (void)request;
            (void)now;
        }
        void update( UnixMilliseconds now ) override { (void)now; }
        void pollCompletions( vector<ReceiptValidationResult>& outListResult ) override { (void)outListResult; }
        void pollRefunds( vector<ReceiptRefundNotification>& outListNotification ) override { (void)outListNotification; }
        bool usesRefundCursor() const override { return true; }
        void restoreRefundCursor( UnixMilliseconds lastRead ) override { _listRestored.push_back( lastRead ); }
        bool takeRefundCursor( UnixMilliseconds& outLastRead ) override
        {
            if ( _moved == UnixMilliseconds{} )
                return false;
            outLastRead = _moved;
            _moved      = UnixMilliseconds{};
            return true;
        }
    };

    /** @brief 영수증마다 "지급 뒤에 알려라" 고 답하는 가짜 스토어입니다. 스토어 이름은 카탈로그에 있는 "fake" 이고, 지급 알림은 기록만 하고 결과는 테스트가 냅니다. */
    class DeliveryRecordingValidator final : public IReceiptValidator
    {
    public:
        vector<ReceiptDeliveryTask>     _listAsked{};
        vector<ReceiptDeliveryResult>   _listServiceResult{};
        vector<ReceiptValidationResult> _listResult{};
        ReceiptBuyerRule                _buyerRule{};
        string                          _storeBuyerID{};
        UnixMilliseconds                _deadline{ kFarDeadline };

        const utf8*             getStoreName() const override { return "fake"; }
        const ReceiptBuyerRule& getBuyerRule() const override { return _buyerRule; }
        void                    submitValidation( const ReceiptValidationRequest& request, UnixMilliseconds now ) override
        {
            (void)now;
            ReceiptValidationResult& result = _listResult.emplace_back();
            result._storeName               = "fake";
            result._transactionID           = request._payload;
            result._listItem.push_back( ReceiptLineItem{ "com.x.gem100", 1 } );
            StringBuilder<constant::buffer::kMax256> deliveryKey;
            deliveryKey.appendFormat( "key.%#", request._payload );
            result._deliveryKey      = deliveryKey.toString();
            result._deliveryDeadline = _deadline;
            result._storeBuyerID     = _storeBuyerID;
            result._buyerRule        = _buyerRule;
            result._ticket           = request._ticket;
            result._status           = ReceiptStatus::Valid;
        }
        void update( UnixMilliseconds now ) override { (void)now; }
        void pollCompletions( vector<ReceiptValidationResult>& outListResult ) override
        {
            outListResult.insert( outListResult.end(), _listResult.begin(), _listResult.end() );
            _listResult.clear();
        }
        void pollRefunds( vector<ReceiptRefundNotification>& outListNotification ) override { (void)outListNotification; }
        bool usesDeliveryConfirmation() const override { return true; }
        void confirmDelivery( const ReceiptDeliveryTask& task, UnixMilliseconds now ) override
        {
            (void)now;
            _listAsked.push_back( task );
        }
        void pollDeliveryResults( vector<ReceiptDeliveryResult>& outListServiceResult ) override
        {
            outListServiceResult.insert( outListServiceResult.end(), _listServiceResult.begin(), _listServiceResult.end() );
            _listServiceResult.clear();
        }

        /** @brief 맡은 알림 @p index 의 결과를 다음 회수에 냅니다. */
        void answer( size_t index, ReceiptDeliveryStatus status ) { _listServiceResult.push_back( ReceiptDeliveryResult{ "fake", _listAsked[index]._recordKey, status } ); }
    };

    /** @brief 서비스 답을 받습니다. 원격 클라이언트와 같은 모양이다(공통 범주는 `_errorCode`). */
    struct EconomyReplySink
    {
        vector<OnlineResult<EconomyService::CallReply>> _listReply{};

        void onReply( const OnlineResult<EconomyService::CallReply>& reply ) { _listReply.push_back( reply ); }

        /** @brief 받은 답의 결과입니다. 공통 범주면 그 오류입니다. */
        static EconomyServiceResult toResult( const OnlineResult<EconomyService::CallReply>& reply )
        {
            return reply._errorCode != OnlineError::kOk ? EconomyServiceResult::fail( reply._errorCode ) : EconomyServiceResult{ reply._reply._result };
        }
    };

    /** @brief 서비스 + 가짜 스토어입니다. */
    struct EconomyServiceFixture
    {
        ReceiptFixture           _data;
        MemoryServiceStore       _store;
        ServiceScheduler         _scheduler; ///< 보존 검사의 예약 테이블이다(이 테스트는 갱신하지 않는다)
        FakeReceiptValidator     _validator;
        ReceiptValidatorRegistry _registry;
        MetricRegistry           _metricRegistry;
        test::MemoryCacheFixture _cache; ///< 영수증 지급 요청 창을 센다(`attachCache`)
        EconomyService           _service;
        EconomyReplySink         _sink;
        EconomyServiceResult     _lastServiceResult; ///< 마지막 `call` 의 결과이다
        Duration                 _lastRetryAfter;    ///< 마지막 `call` 의 답이 실은 기다릴 시간이다. 없으면 0

        explicit EconomyServiceFixture( bool bAcceptSandbox = false, int32 redeemLimit = makeEconomyPolicy()._receiptRedeemLimit, const EconomyStashSettings& stash = EconomyStashSettings{},
                                        const EconomyMarketSettings& market = EconomyMarketSettings{} )
            : _data{}
            , _store{ &_data._database }
            , _scheduler{}
            , _validator{}
            , _registry{}
            , _metricRegistry{}
            , _cache{}
            , _service{ _metricRegistry }
            , _sink{}
            , _lastServiceResult{}
            , _lastRetryAfter{}
        {
            SW_EXPECT_TRUE( _registry.registerValidator( &_validator ) );
            _scheduler.initialize( _store, 1 );
            EconomyService::Desc settings;
            settings._policy                     = makeEconomyPolicy();
            settings._pScheduler                 = &_scheduler;
            settings._pCurrencyCatalog           = &_data._currencies;
            settings._pOfferCatalog              = SharedAssetRefTestAccess::borrow( &_data._offers );
            settings._pItemCatalog               = &_data._items;
            settings._pReceiptRegistry           = &_registry;
            settings._bAcceptSandboxReceipts     = bAcceptSandbox;
            settings._refundRecovery             = EconomyRefundRecoveryMode::Debt;
            settings._policy._receiptRedeemLimit = redeemLimit;
            settings._stash                      = stash;
            settings._market                     = market;
            SW_EXPECT_TRUE( _service.initialize( _store, settings ) );
            _service.attachCache( _cache._router );
        }

        ~EconomyServiceFixture() { _service.shutdown(); } // 서비스 종료가 레지스트리를 먼저 내린다

        void poll()
        {
            for ( int32 round = 0; round < 4; ++round )
            {
                _cache.pollUntilIdle(); // 지급 요청은 창 셈의 답을 받은 뒤에 레지스트리로 간다
                EconomyServiceTestAccess::update( _service, kNow );
                while ( _store.pollCompletions() > 0 )
                {
                }
            }
        }

        /** @brief 같은 프로세스 호출 하나를 끝까지 돌립니다. 결과는 `_sink` 에 남는다(공통 범주면 응답은 빈 값이다). */
        EconomyService::CallReply call( uint16 method, AccountID accountID, const EconomyService::Call* pCall = nullptr )
        {
            EconomyService::Call call = pCall != nullptr ? *pCall : EconomyService::Call{ kNow };
            call._method              = method;
            call._accountID           = accountID;
            _service.submitCall( call, SW_DELEGATE_METHOD( EconomyService::ReplyDelegate, &EconomyReplySink::onReply, &_sink ) );
            poll();
            SW_EXPECT_EQUAL( size_t( 1 ), _sink._listReply.size() );
            const OnlineResult<EconomyService::CallReply> result = _sink._listReply.empty() ? OnlineResult<EconomyService::CallReply>{} : _sink._listReply.back();
            _sink._listReply.clear();
            _lastServiceResult = EconomyReplySink::toResult( result );
            _lastRetryAfter    = OnlineError::readRetryAfter( result._errorDetail.data(), static_cast<int32>( result._errorDetail.size() ) );
            return result._reply;
        }

        EconomyService::CallReply redeem( AccountID accountID, string_view payload )
        {
            EconomyService::Call call{ kNow };
            call._redeem._storeName = "fake";
            call._redeem._payload   = string( payload );
            return this->call( EconomyProtocol::Table::getIDOf<EconomyRedeemReceiptMethod>(), accountID, &call );
        }
    };

    /** @brief 지급 뒤 알림을 쓰는 서비스 하나입니다. 저장소를 넘겨받아 재시작을 흉내 냅니다. */
    struct DeliveryServiceFixture
    {
        DeliveryRecordingValidator _validator;
        ReceiptValidatorRegistry   _registry;
        MetricRegistry             _metricRegistry;
        test::MemoryCacheFixture   _cache;
        ServiceScheduler           _scheduler; ///< 보존 검사의 예약 테이블이다(이 테스트는 갱신하지 않는다)
        EconomyService             _service;
        EconomyReplySink           _sink;
        MemoryServiceStore&        _store;
        UnixMilliseconds           _now;

        DeliveryServiceFixture( ReceiptFixture& data, MemoryServiceStore& store, UnixMilliseconds now = kNow, int32 scanMaxCount = 200 )
            : _validator{}
            , _registry{}
            , _metricRegistry{}
            , _cache{}
            , _scheduler{}
            , _service{ _metricRegistry }
            , _sink{}
            , _store{ store }
            , _now{ now }
        {
            SW_EXPECT_TRUE( _registry.registerValidator( &_validator ) );
            _scheduler.initialize( store, 1 );
            EconomyService::Desc settings;
            settings._policy                       = makeEconomyPolicy();
            settings._pScheduler                   = &_scheduler;
            settings._pCurrencyCatalog             = &data._currencies;
            settings._pOfferCatalog                = SharedAssetRefTestAccess::borrow( &data._offers );
            settings._pItemCatalog                 = &data._items;
            settings._pReceiptRegistry             = &_registry;
            settings._policy._deliveryScanInterval = Duration::fromMilliseconds( 1000 );
            settings._policy._deliveryAlarmMargin  = Duration::fromMilliseconds( 100 );
            settings._policy._deliveryScanMaxCount = scanMaxCount;
            settings._refundRecovery               = EconomyRefundRecoveryMode::Debt;
            SW_EXPECT_TRUE( _service.initialize( store, settings ) );
            _service.attachCache( _cache._router );
        }

        ~DeliveryServiceFixture() { _service.shutdown(); } // 서비스 종료가 레지스트리를 먼저 내린다

        void poll()
        {
            for ( int32 round = 0; round < 4; ++round )
            {
                _cache.pollUntilIdle();
                EconomyServiceTestAccess::update( _service, _now );
                while ( _store.pollCompletions() > 0 )
                {
                }
            }
        }

        EconomyServiceResult redeem( AccountID accountID, string_view payload )
        {
            EconomyService::Call call{ _now };
            call._method            = EconomyProtocol::Table::getIDOf<EconomyRedeemReceiptMethod>();
            call._accountID         = accountID;
            call._redeem._storeName = "fake";
            call._redeem._payload   = string( payload );
            _service.submitCall( call, SW_DELEGATE_METHOD( EconomyService::ReplyDelegate, &EconomyReplySink::onReply, &_sink ) );
            poll();
            SW_EXPECT_EQUAL( size_t( 1 ), _sink._listReply.size() );
            const EconomyServiceResult result = _sink._listReply.empty() ? EconomyServiceResult::fail( OnlineError::kUnavailable ) : EconomyReplySink::toResult( _sink._listReply.back() );
            _sink._listReply.clear();
            return result;
        }
    };

    struct DeliveryTestUtil
    {
        static size_t countRecords( ReceiptFixture& data ) { return static_cast<size_t>( data._database.countRecords( EconomyStoreLogic::getDeliveryTable() ) ); }

        /** @brief 지급 알림 레코드 하나를 바로 씁니다. 키 차례를 테스트가 정할 때 씁니다. */
        static void putRecord( ReceiptFixture& data, string_view key, string_view storeName )
        {
            EconomyDeliveryRecord record;
            record._storeName   = string( storeName );
            record._deliveryKey = string( key );
            record._deadline    = kFarDeadline;
            ServiceTransaction transaction;
            transaction.put( EconomyStoreLogic::getDeliveryTable(), key, record );
            SW_EXPECT_TRUE( data._database.commit( transaction ) == ServiceStoreResult::Ok );
        }
    };

    /** @brief 현금으로 산 장비 `blade` 를 다루는 묶음입니다. */
    struct EquipmentReceiptFixture : ReceiptFixture
    {
        EconomyRedeemReply redeemBlade( int64 quantity, uint64 randomRoll )
        {
            EconomyStoreLogic::RedeemInput input;
            input._receipt._storeName     = "fake";
            input._receipt._transactionID = "tx1";
            input._receipt._status        = ReceiptStatus::Valid;
            input._accountID              = kBuyer;
            input._now                    = kNow;
            input._pItemCatalog           = &_items;
            input._randomRoll             = randomRoll;
            input._bRandomReady           = SW_TRUE;
            input._receipt._listItem.push_back( ReceiptLineItem{ "com.x.blade", quantity } );
            return redeemInput( _database, input );
        }

        /** @brief @p holder 가 지금 가진 장비 개체입니다. */
        vector<LedgerAssetID> listOwnedItems( const LedgerHolder& holder )
        {
            vector<LedgerBalance> listBalance;
            SW_EXPECT_TRUE( LedgerStore::listBalances( _database, holder, listBalance ) == ServiceStoreResult::Ok );
            vector<LedgerAssetID> listBlade;
            for ( const LedgerBalance& balance : listBalance )
            {
                if ( balance._assetID.getType() == LedgerAssetType::ItemInstance && balance._amount == 1 )
                    listBlade.push_back( balance._assetID );
            }
            return listBlade;
        }

        /** @brief 구매자의 개체 @p assetID 를 @p to 로 옮깁니다. 창고로 보낼 때만 @p bOwnerStorage 를 켠다(귀속 장비). */
        LedgerResult moveBlade( const LedgerAssetID& assetID, const LedgerHolder& to, string_view journalKey, bool bOwnerStorage )
        {
            LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy();
            request._journalKey           = string( journalKey );
            request._reason               = "test.move";
            request._bOwnerStorage        = bOwnerStorage ? SW_TRUE : SW_FALSE;
            request.addPosting( LedgerHolder::makeAccount( kBuyer ), to, assetID, 1 );
            LedgerTransferResult moved;
            return LedgerStore::executeTransfer( _database, request, moved );
        }
    };

    /** @brief 답을 미루는 스토어입니다. `answerAll` 전까지 결과를 내지 않습니다(스토어 서버가 느린 자리). */
    class HoldingReceiptValidator final : public IReceiptValidator
    {
    public:
        const utf8*             getStoreName() const override { return "hold"; }
        const ReceiptBuyerRule& getBuyerRule() const override { return _buyerRule; }
        void                    submitValidation( const ReceiptValidationRequest& request, UnixMilliseconds ) override { _listHeld.push_back( request ); }
        void                    update( UnixMilliseconds ) override {}
        void                    pollCompletions( vector<ReceiptValidationResult>& outListResult ) override
        {
            for ( const ReceiptValidationRequest& request : _listAnswered )
            {
                ReceiptValidationResult& result = outListResult.emplace_back();
                result._ticket                  = request._ticket;
                result._accountID               = request._accountID;
                result._status                  = ReceiptStatus::Retry;
            }
            _listAnswered.clear();
        }
        void pollRefunds( vector<ReceiptRefundNotification>& ) override {}
        void shutdown() override { answerAll(); } // 실제 제공자(`StoreReceiptValidator::shutdown`)처럼 날아가던 검증을 Retry 로 끝낸다
        void answerAll()
        {
            _listAnswered.insert( _listAnswered.end(), _listHeld.begin(), _listHeld.end() );
            _listHeld.clear();
        }

    private:
        ReceiptBuyerRule                 _buyerRule{};
        vector<ReceiptValidationRequest> _listHeld{};
        vector<ReceiptValidationRequest> _listAnswered{};
    };

    /** @brief 계정 @p accountID 의 영수증 지급 거절 감사 줄(`economy.redeem.denied`) 수입니다. */
    int32 countRedeemDeniedOf( MemoryServiceDatabase& database, AccountID accountID )
    {
        return test::ServiceAuditTestCount::countAction( database, ServiceAuditLog::makeAccountInstigator( accountID ), "economy.redeem.denied" );
    }
} // namespace

/** @brief [EconomyReceiptsTest] 지급: 카탈로그의 지급대로 받고, 같은 거래를 다시 내면 재생으로 한 번만 받으며, 다른 계정은 AlreadyRedeemed 다 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemGrantsOncePerTransaction )
{
    ReceiptFixture           fixture;
    const EconomyRedeemReply first = fixture.redeem( kBuyer );
    SW_EXPECT_TRUE( first._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( first._bReplayed == SW_FALSE );
    SW_EXPECT_EQUAL( string( "com.x.gem100" ), first._productID );
    SW_EXPECT_EQUAL( size_t( 2 ), first._listBalance.size() );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );

    const EconomyRedeemReply again = fixture.redeem( kBuyer );
    SW_EXPECT_TRUE( again._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( again._bReplayed == SW_TRUE );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );

    SW_EXPECT_TRUE( fixture.redeem( kOther )._result == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kOther ) );
}

/** @brief [EconomyReceiptsTest] 여러 개 · 여러 상품 주문은 산 수대로 한 번 지급하고, 다시 보내기는 항목 순서가 달라도 재생이며, 환불은 지급한 만큼 거둔다(결함: 첫 상품 하나만 지급했다) */
SW_TEST_CASE( EconomyReceiptsTest, RedeemGrantsEveryItemTimesItsQuantity )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeemItems( kBuyer, {
                                                     ReceiptLineItem{ "com.x.gold5", 4},
                                                     ReceiptLineItem{"com.x.gem100", 3}
    } )
                        ._result == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 300 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 50 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) ); // 3 x 10 + 4 x 5

    const EconomyRedeemReply again = fixture.redeemItems( kBuyer, {
                                                                      ReceiptLineItem{"com.x.gem100", 3},
                                                                      ReceiptLineItem{ "com.x.gold5", 4}
    } );
    SW_EXPECT_TRUE( again._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( again._bReplayed == SW_TRUE );
    SW_EXPECT_TRUE( fixture.redeemItems( kBuyer, {
                                                     ReceiptLineItem{ "com.x.gem100", 9 }
    } )
                        ._result == EconomyResult::AlreadyRedeemed ); // 같은 거래의 다른 내용은 더 지급하지 않는다
    // 결함: 한 분개의 한도를 넘는 다시 보내기가 이미 준 주문을 "환불하라" 는 오류로 남겼다(기대하지 않은 오류 로그는 케이스가 진다).
    SW_EXPECT_TRUE( fixture.redeemItems( kBuyer, {
                                                     ReceiptLineItem{ "com.x.gem100", LedgerConstant::kMaxAmount }
    } )
                        ._result == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_EQUAL( int64( 300 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 50 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );

    fixture.spend( kBuyer, 30, "cur.gold" );
    SW_EXPECT_TRUE( fixture.refundVia( fixture._database, EconomyRefundRecoveryMode::Unspent ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
}

/** @brief [EconomyReceiptsTest] 한 줄이라도 지급할 수 없는 주문(모르는 상품, 수가 없거나 틀림, 원장 상한 넘음)은 아무것도 지급하지 않고 거래도 쓰지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, OrderWithABadItemGrantsNothing )
{
    SW_EXPECT_LOG( "EconomyStoreLogic.ReceiptGrantTooLarge" );
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeemItems( kBuyer, {} )._result == EconomyResult::ReceiptInvalid );
    SW_EXPECT_TRUE( fixture.redeemItems( kBuyer, {
                                                     ReceiptLineItem{"com.x.gem100", 1},
                                                     ReceiptLineItem{  "com.x.none", 1}
    } )
                        ._result == EconomyResult::UnknownProduct );
    for ( const int64 quantity : { int64( 0 ), int64( -2 ) } )
    {
        SW_EXPECT_TRUE( fixture.redeemItems( kBuyer, {
                                                         ReceiptLineItem{ "com.x.gold5",        1},
                                                         ReceiptLineItem{"com.x.gem100", quantity}
        } )
                            ._result == EconomyResult::ReceiptInvalid );
    }
    for ( const int64 quantity : { LedgerConstant::kMaxAmount, std::numeric_limits<int64>::max() } )
    {
        (void)fixture.redeemItems( kBuyer, {
                                               ReceiptLineItem{ "com.x.gem100", quantity }
        } );
        SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kInvalidRequest ) );
    }
    (void)fixture.redeemItems( kBuyer, {
                                           ReceiptLineItem{ "com.x.gold5", LedgerConstant::kMaxAmount / 5},
                                           ReceiptLineItem{"com.x.gem100",                              1}
    } ); // 줄마다는 들어가도 합이 넘는다
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok ); // 거래를 쓰지 않았으므로 고친 뒤 지급된다
}

/**
 * @brief [EconomyReceiptsTest] 분개 보존 정리 뒤 같은 영수증을 다시 내도 다시 지급하지 않는다(감사 P0-7)
 * @details 중복 방지가 분개 키 하나였을 때는 보존 정리(401 일)가 분개를 지우면 스토어는 Valid, 분개는 NotFound 라 다시 지급됐다. 쓴 영수증 표(`econ_receipt`)는 지우지 않는다.
 *          변이: 쓴 영수증 확인을 빼면 다시 낸 지급이 Ok 이고 잔액이 두 배라 진다.
 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemStaysSpentAfterTheJournalIsSwept )
{
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );

    fixture.sweepJournal();
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
    LedgerAuditReport audit;
    SW_REQUIRE_TRUE( LedgerAuditReport::computeReport( fixture._database, audit ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( audit.isBalanced() );
}

/** @brief [EconomyReceiptsTest] 분개가 지워진 뒤 다시 낸 영수증은 잔액이 상한에 차 새 지급이면 거절될 때도 AlreadyRedeemed 다(결함: 원장이 새 지급으로 보고 낸 상한 오류가 나갔다) */
SW_TEST_CASE( EconomyReceiptsTest, SweptReceiptAtTheBalanceCapIsAlreadyRedeemed )
{
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture._currencies.loadFromDetachedText( R"(<CurrencyCatalog><Currency id="cur.gold"/><Currency id="cur.gem_paid" paid="true" cap="100"/></CurrencyCatalog>)", "test" ) );
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    fixture.sweepJournal();
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 지급한 뒤 상품이 카탈로그에서 빠져도 다시 낸 영수증은 AlreadyRedeemed 다(결함: UnknownProduct 라 클라이언트가 거래를 마치지 못했다). 지급한 적 없는 거래는 그대로 UnknownProduct 다 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemedReceiptOfARemovedProductIsAlreadyRedeemed )
{
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    SW_REQUIRE_TRUE( fixture._offers.loadFromDetachedText( R"(<OfferCatalog><Offer id="hat"><Price asset="cur.gold" amount="1"/><Grant asset="item.hat" amount="1"/></Offer></OfferCatalog>)", "test" ) );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx_never_granted" )._result == EconomyResult::UnknownProduct );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
}

/**
 * @brief [EconomyReceiptsTest] 구매 → 계정 삭제 → 감사 균형이 맞고 영수증에 계정 id 가 없다. 뒤에 온 환불은 회수 없이 상태만 바꾼다(감사 P0-7)
 * @details 계정 삭제는 탈퇴 정리(`LoginStoreLogic::deleteAccount`)와 같은 원장 길이다 — 계정 지우기 트랜잭션의 묘비 · 소각 대기, 그 뒤 소각.
 *          변이: 소각을 빼면 지운 계정의 잔액 레코드가 남고, 영수증에 계정을 다시 담으면 값이 상태만 든 레코드의 바이트와 달라지고,
 *          환불의 AccountDeleted 처리를 빼면 환불이 InvalidRequest 로 져 영수증이 환불로 바뀌지 않는다.
 */
SW_TEST_CASE( EconomyReceiptsTest, AccountDeletionKeepsAuditBalancedAndReceiptAnonymous )
{
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );

    fixture.deleteAccount( kBuyer );
    vector<LedgerBalance> listBalance;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture._database, LedgerHolder::makeAccount( kBuyer ), listBalance ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listBalance.empty() );
    LedgerAuditReport audit;
    SW_REQUIRE_TRUE( LedgerAuditReport::computeReport( fixture._database, audit ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( audit.isBalanced() );

    // 영수증은 남지만(다시 내면 AlreadyRedeemed) 계정과 이어지는 값은 없다. 상태와 줄(상품 · 수 · 한 개마다 준 것)만 든 레코드를 인코딩한 바이트와 같다
    vector<ServiceRecord> listMark;
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( fixture._database, EconomyStoreLogic::getReceiptTable(), { "", "", 10 }, listMark ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMark.size() );
    EconomyReceiptRecord mark;
    SW_REQUIRE_TRUE( EconomyStoreLogic::getReceiptTable().decode( listMark[0], mark ) );
    SW_EXPECT_TRUE( mark._state == EconomyReceiptState::Redeemed );
    EconomyReceiptRecord expectedRecord;
    expectedRecord._state    = EconomyReceiptState::Redeemed;
    EconomyReceiptLine& line = expectedRecord._listLine.emplace_back();
    line._productID          = "com.x.gem100";
    line._quantity           = 1;
    line._listGrant.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( "cur.gem_paid" ), 100 } );
    line._listGrant.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( "cur.gold" ), 10 } );
    SecretBytes expected;
    SW_REQUIRE_TRUE( EconomyStoreLogic::getReceiptTable().encode( expectedRecord, expected ) );
    SW_EXPECT_TRUE( ServiceStoreTestAccess::getBytes( listMark[0] ) == expected.reveal() );
    SW_EXPECT_TRUE( fixture.redeem( kOther )._result == EconomyResult::AlreadyRedeemed );

    // 지운 계정의 환불: 거둘 이가 없어 회수하지 않고 영수증만 환불로 바꾼다 — 지운 계정에 빚 레코드가 생기지 않는다
    vector<LedgerBalanceChange> listChange;
    SW_EXPECT_TRUE( fixture.refund( "tx1", &listChange ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( listChange.empty() );
    listBalance.clear();
    SW_REQUIRE_TRUE( LedgerStore::listBalances( fixture._database, LedgerHolder::makeAccount( kBuyer ), listBalance ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listBalance.empty() );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded );
    SW_REQUIRE_TRUE( LedgerAuditReport::computeReport( fixture._database, audit ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( audit.isBalanced() );
}

/** @brief [EconomyReceiptsTest] 외부 로그인 묶기: 답의 스토어 신원이 그 계정에 연동된 주체여야 받는다 — 남의 주문 번호를 먼저 낸 계정이 받던 결함이다. 진 뒤에도 진짜 구매자는 받는다 */
SW_TEST_CASE( EconomyReceiptsTest, LinkedLoginBuyerMustMatchTheAccount )
{
    ReceiptFixture    fixture;
    FakeExternalLinks links;
    SW_EXPECT_TRUE( fixture.redeemBound( kOther, ReceiptBuyerBinding::LinkedLogin, "S1", &links ) == EconomyResult::NotPurchaser );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kOther ) );
    SW_EXPECT_TRUE( fixture.redeemBound( kBuyer, ReceiptBuyerBinding::LinkedLogin, "S2", &links ) == EconomyResult::NotPurchaser );
    SW_EXPECT_TRUE( fixture.redeemBound( kBuyer, ReceiptBuyerBinding::LinkedLogin, "", &links ) == EconomyResult::NotPurchaser ); // 답이 구매자를 말하지 않으면 통과시키지 않는다
    SW_EXPECT_TRUE( fixture.redeemBound( kBuyer, ReceiptBuyerBinding::LinkedLogin, "S1", nullptr ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );

    links._read = ServiceStoreResult::Unavailable;
    SW_EXPECT_TRUE( fixture.redeemBound( kBuyer, ReceiptBuyerBinding::LinkedLogin, "S1", &links ).hasError( OnlineError::kUnavailable ) );
    links._read = ServiceStoreResult::Ok;
    SW_EXPECT_TRUE( fixture.redeemBound( kBuyer, ReceiptBuyerBinding::LinkedLogin, "S1", &links ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 계정 토큰 묶기: 답의 토큰이 그 계정의 것이어야 받는다(대소문자 무시). 토큰이 없으면 까닭을 말하며 거절한다. 묶지 않는 규칙은 먼저 낸 계정이 받는다 */
SW_TEST_CASE( EconomyReceiptsTest, AccountTokenBuyerMustMatchTheAccount )
{
    SW_EXPECT_LOG( "EconomyStoreLogic.BuyerTokenMissing" );
    ReceiptFixture fixture;
    const string   token = ReceiptBuyerToken::make( kBuyer );
    SW_EXPECT_TRUE( fixture.redeemBound( kOther, ReceiptBuyerBinding::AccountToken, token, nullptr ) == EconomyResult::NotPurchaser );
    SW_EXPECT_TRUE( fixture.redeemBound( kBuyer, ReceiptBuyerBinding::AccountToken, "", nullptr ) == EconomyResult::BuyerTokenMissing );
    string upper = token;
    for ( utf8& character : upper )
    {
        character = CharUtil::toUpper( character );
    }
    SW_EXPECT_TRUE( fixture.redeemBound( kBuyer, ReceiptBuyerBinding::AccountToken, upper, nullptr ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );

    SW_EXPECT_TRUE( fixture.redeemBound( kOther, ReceiptBuyerBinding::None, "", nullptr, "tx2" ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kOther ) );
}

/** @brief [EconomyReceiptsTest] 계정 토큰: 애플이 받는 UUID 모양(36 자)이고 구글 상한(64 자) 안이며 계정의 모든 자리가 값을 바꾼다 */
SW_TEST_CASE( EconomyReceiptsTest, BuyerTokenIsAUUIDPerAccount )
{
    const string token = ReceiptBuyerToken::make( 0x0123456789ABCDEFull );
    SW_EXPECT_EQUAL( string( "01234567-89ab-4000-8000-00000000cdef" ), token );
    SW_EXPECT_EQUAL( size_t( 36 ), ReceiptBuyerToken::make( 1 ).size() );
    for ( int32 shift = 0; shift < 64; shift += 4 )
    {
        SW_EXPECT_NOT_EQUAL( ReceiptBuyerToken::make( 0 ), ReceiptBuyerToken::make( uint64( 1 ) << shift ) );
    }
}

/** @brief [EconomyReceiptsTest] 구매자를 외부 로그인으로 묶는 제공자가 있는데 연동 포트가 없으면 서비스가 기동을 거절한다 — 묶지 않은 채로 뜨지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, ServiceRefusesLinkedBindingWithoutThePort )
{
    SW_EXPECT_LOG( "EconomyService.EconomyServiceNeedsExternalLinks" );
    ReceiptFixture                  data;
    MemoryServiceStore              store{ &data._database };
    SteamReceiptValidator::Settings steam;
    steam._buyerRule._binding       = ReceiptBuyerBinding::LinkedLogin;
    steam._buyerRule._loginProvider = "steam";
    SteamReceiptValidator    validator( steam, nullptr ); // 묻지 않으므로 클라이언트를 쓰지 않는다
    ReceiptValidatorRegistry registry;
    SW_EXPECT_TRUE( registry.registerValidator( &validator ) );
    SW_EXPECT_TRUE( registry.needsExternalLinks() );

    ServiceScheduler scheduler;
    scheduler.initialize( store, 1 );
    EconomyService::Desc settings;
    settings._policy           = makeEconomyPolicy();
    settings._pScheduler       = &scheduler;
    settings._pCurrencyCatalog = &data._currencies;
    settings._pOfferCatalog    = SharedAssetRefTestAccess::borrow( &data._offers );
    settings._pItemCatalog     = &data._items;
    settings._pReceiptRegistry = &registry;
    settings._refundRecovery   = EconomyRefundRecoveryMode::Debt;
    MetricRegistry metricRegistry;
    EconomyService refused{ metricRegistry };
    SW_EXPECT_FALSE( refused.initialize( store, settings ) );

    FakeExternalLinks links;
    settings._pExternalLinks = &links;
    EconomyService accepted{ metricRegistry };
    SW_EXPECT_TRUE( accepted.initialize( store, settings ) );
    accepted.shutdown();
}

/** @brief [EconomyReceiptsTest] 지급 거절: 검증 결과 · 샌드박스 · 모르는 상품 · 계정 0 은 아무것도 주지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemRefusalsGrantNothing )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1", ReceiptStatus::Invalid )._result == EconomyResult::ReceiptInvalid );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1", ReceiptStatus::Refunded )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1", ReceiptStatus::Retry )._result == EconomyResult::ReceiptPending );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1", ReceiptStatus::Count )._result == EconomyResult::ReceiptInvalid );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1", ReceiptStatus::Valid, "com.x.unknown" )._result == EconomyResult::UnknownProduct );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1", ReceiptStatus::Valid, "com.x.gem100", true, false )._result == EconomyResult::ReceiptInvalid );
    (void)fixture.redeem( kInvalidAccountID );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );

    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1", ReceiptStatus::Valid, "com.x.gem100", true, true )._result == EconomyResult::Ok ); // 개발 서버는 샌드박스를 받는다
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 지급 응답을 잃어도 같은 거래를 다시 내면 한 번만 받는다 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemSurvivesLostCommitReply )
{
    ReceiptFixture fixture;
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::LoseCommitReply );
    (void)fixture.redeem( kBuyer );
    const EconomyRedeemReply retried = fixture.redeem( kBuyer );
    SW_EXPECT_TRUE( retried._result == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 환불: 지급한 만큼 회수하고 이미 쓴 부분은 빚이 된다. 두 번 와도 한 번만 회수하고, 환불된 거래는 다시 받을 수 없다 */
SW_TEST_CASE( EconomyReceiptsTest, RefundRevokesOnceIntoDebt )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    fixture.spend( kBuyer, 70 );

    vector<LedgerBalanceChange> listChange;
    SW_EXPECT_TRUE( fixture.refund( "tx1", &listChange ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), listChange.size() );
    SW_EXPECT_EQUAL( kBuyer, listChange[0]._accountID );
    SW_EXPECT_EQUAL( int64( -70 ), fixture.getBalanceOf( kBuyer ) );

    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded );
    SW_EXPECT_EQUAL( int64( -70 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_EQUAL( int64( -70 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 지급보다 먼저 온 환불은 표시만 남기고, 뒤에 온 지급을 막는다 */
SW_TEST_CASE( EconomyReceiptsTest, RefundBeforeRedeemBlocksIt )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
}

/**
 * @brief [EconomyReceiptsTest] 지급이 상태를 읽은 뒤 커밋 전에 환불이 끼어들면 지급이 진다 — 환불 표시와 지급이 같은 영수증 레코드를 커밋 조건으로 다툰다(감사 O-1)
 * @details 변이: 지급 커밋의 "없어야 함" 조건을 빼면 끼어든 환불 표시 위로 지급이 커밋되어 잔액이 100 이고 진다.
 */
SW_TEST_CASE( EconomyReceiptsTest, RefundBetweenReadAndCommitRefusesTheGrant )
{
    ReceiptFixture         fixture;
    InterleavingConnection cut( fixture, InterleavingConnection::Cut::Refund );
    SW_EXPECT_TRUE( fixture.redeemVia( cut, kBuyer )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_TRUE( cut._cutResult == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded ); // 같은 환불을 다시 보내도 멱등이다
}

/**
 * @brief [EconomyReceiptsTest] 환불이 "지급 전" 으로 읽은 뒤 커밋 전에 지급이 끼어들면 환불은 다시 읽어 지급을 회수하고 표시한다(감사 O-1)
 * @details 변이: 지급 전 환불의 "없어야 함" 조건을 빼면 표시만 덮어쓰고 회수하지 않아 잔액이 100 으로 남아 진다.
 */
SW_TEST_CASE( EconomyReceiptsTest, GrantBetweenReadAndCommitIsRevokedByTheRefund )
{
    ReceiptFixture              fixture;
    InterleavingConnection      cut( fixture, InterleavingConnection::Cut::Redeem );
    vector<LedgerBalanceChange> listChange;
    SW_EXPECT_TRUE( fixture.refundVia( cut, EconomyRefundRecoveryMode::Debt, "tx1", &listChange ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( cut._cutResult == EconomyResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), listChange.size() );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    LedgerAuditReport audit;
    SW_REQUIRE_TRUE( LedgerAuditReport::computeReport( fixture._database, audit ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( audit.isBalanced() );
}

/** @brief [EconomyReceiptsTest] 회수 정책 Unspent: 남은 잔액 안에서만 회수해 빚을 만들지 않고, 다시 온 환불은 멱등이며 환불된 거래는 다시 받을 수 없다 */
SW_TEST_CASE( EconomyReceiptsTest, UnspentRecoveryTakesOnlyWhatIsLeft )
{
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    fixture.spend( kBuyer, 70 );
    fixture.spend( kBuyer, 10, "cur.gold" );

    vector<LedgerBalanceChange> listChange;
    SW_EXPECT_TRUE( fixture.refundVia( fixture._database, EconomyRefundRecoveryMode::Unspent, "tx1", &listChange ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), listChange.size() ); // 금은 다 썼으므로 보석만 움직인다
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
    SW_EXPECT_TRUE( fixture.refundVia( fixture._database, EconomyRefundRecoveryMode::Unspent ) == EconomyResult::AlreadyRefunded );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 영수증 상태 레코드가 깨지면 지급 · 환불 · 철회 모두 오류 로그와 Unavailable 이고 아무것도 움직이지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, UnreadableReceiptRecordHoldsTheTransaction )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    vector<ServiceRecord> listMark;
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( fixture._database, EconomyStoreLogic::getReceiptTable(), { "", "", 10 }, listMark ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMark.size() );
    ServiceTransaction broken;
    ServiceStoreTestAccess::putBytes( broken, EconomyStoreLogic::getReceiptTable(), listMark[0]._key, vector<uint8>{ 9 } );
    SW_REQUIRE_TRUE( fixture._database.commit( broken ) == ServiceStoreResult::Ok );

    SW_EXPECT_TRUE( fixture.refund().hasError( OnlineError::kUnavailable ) );
    (void)fixture.redeem( kBuyer );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kUnavailable ) );
    (void)fixture.withdraw( kBuyer );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 환불 저장소 실패는 Unavailable 이고 스토어가 다시 보내면 한 번만 회수한다 */
SW_TEST_CASE( EconomyReceiptsTest, RefundRetriesAfterStoreFailure )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.refund().hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectRead );
    SW_EXPECT_TRUE( fixture.refund( "tx2" ).hasError( OnlineError::kUnavailable ) );
}

/** @brief [EconomyReceiptsTest] 청약철회: 쓰지 않은 만큼만 돌려받고 내역을 알린다. 다시 하면 AlreadyRefunded, 그 뒤 온 스토어 환불은 또 회수하지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, WithdrawTakesBackOnlyUnused )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    fixture.spend( kBuyer, 70 );

    const EconomyWithdrawReply withdrawn = fixture.withdraw( kBuyer );
    SW_EXPECT_TRUE( withdrawn._result == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), withdrawn._listWithdrawn.size() );
    SW_EXPECT_EQUAL( int64( 30 ), withdrawn._listWithdrawn[0]._amount + withdrawn._listWithdrawn[1]._amount - 10 );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );

    SW_EXPECT_TRUE( fixture.withdraw( kBuyer )._result == EconomyResult::AlreadyRefunded );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
}

/**
 * @brief [EconomyReceiptsTest] 부분 환불은 그 상품의 그 수만 거둔다. 같은 환불이 다시 와도 한 번이고, 남은 수보다 많다는 알림도 남은 수까지만 거두며, 뒤의 주문 전체 환불은 나머지만 거둔다
 * @details 변이: 부분 환불을 주문 전체로 처리하면 첫 환불 뒤 금 잔액이 0 이라 진다. 환불 id 를 남기지 않으면 다시 온 알림이 보석을 100 더 거둬 진다.
 */
SW_TEST_CASE( EconomyReceiptsTest, PartialRefundRevokesOnlyItsUnits )
{
    SW_EXPECT_LOG( "EconomyStoreLogic.RefundExceedsRemaining" );
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeemItems( kBuyer, {
                                                      ReceiptLineItem{"com.x.gem100", 3},
                                                      ReceiptLineItem{ "com.x.gold5", 4}
    } )
                         ._result == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( int64( 300 ), fixture.getBalanceOf( kBuyer ) );
    SW_REQUIRE_EQUAL( int64( 50 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );

    SW_EXPECT_TRUE( fixture.refundUnits( "r1", "com.x.gem100", 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 200 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 40 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
    SW_EXPECT_TRUE( fixture.refundUnits( "r1", "com.x.gem100", 1 ) == EconomyResult::AlreadyRefunded ); // 겹친 조회의 같은 환불
    SW_EXPECT_EQUAL( int64( 200 ), fixture.getBalanceOf( kBuyer ) );

    SW_EXPECT_TRUE( fixture.refundUnits( "r2", "com.x.gem100", 5 ) == EconomyResult::Ok ); // 남은 둘만 거둔다
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 20 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );

    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::Ok ); // 주문 전체: 금 상품 넷만 남았다
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded );
    SW_EXPECT_TRUE( fixture.refundUnits( "r3", "com.x.gold5", 1 ) == EconomyResult::AlreadyRefunded );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) ); // 빚이 생기지 않는다(이중 회수 없음)
    LedgerAuditReport audit;
    SW_REQUIRE_TRUE( LedgerAuditReport::computeReport( fixture._database, audit ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( audit.isBalanced() );
}

/**
 * @brief [EconomyReceiptsTest] 현금으로 산 장비는 귀속 개체로 한 번 들어온다. 같은 영수증을 다른 난수로 다시 내도 둘째 개체가 생기지 않고 남에게 넘길 수 없다
 * @details 변이: 지급 난수를 영수증 레코드에 남기지 않으면 재전송이 다른 분개가 되어 처음 결과를 돌려주지 못한다.
 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemedEquipmentIsBoundAndIssuedOnce )
{
    EquipmentReceiptFixture fixture;
    const LedgerHolder      buyer = LedgerHolder::makeAccount( kBuyer );
    SW_REQUIRE_TRUE( fixture.redeemBlade( 1, 0x1111 )._result == EconomyResult::Ok );
    const vector<LedgerAssetID> listFirst = fixture.listOwnedItems( buyer );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "item.blade" ) );
    LedgerItemState state;
    SW_REQUIRE_TRUE( LedgerStore::readItem( fixture._database, listFirst[0], state ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( state._bBound == SW_TRUE );
    SW_EXPECT_NEAR( 40.0f, state._durability, 1.0e-4f );

    const EconomyRedeemReply replayed = fixture.redeemBlade( 1, 0x2222 );
    SW_EXPECT_TRUE( replayed._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( replayed._bReplayed == SW_TRUE );
    SW_EXPECT_TRUE( fixture.listOwnedItems( buyer ) == listFirst );
    SW_EXPECT_TRUE( fixture.moveBlade( listFirst[0], LedgerHolder::makeAccount( kOther ), "test/move/other", false ) == LedgerResult::Invalid );
}

/** @brief [EconomyReceiptsTest] 분개가 보존 정리로 지워진 뒤 같은 장비 영수증을 다시 내면 AlreadyRedeemed 이고 개체가 늘지 않는다(결함: 이미 있는 개체를 다시 발행하려 해 잘못된 요청이 나갔다) */
SW_TEST_CASE( EconomyReceiptsTest, RedeemedEquipmentStaysSpentAfterTheJournalIsSwept )
{
    EquipmentReceiptFixture fixture;
    const LedgerHolder      buyer = LedgerHolder::makeAccount( kBuyer );
    SW_REQUIRE_TRUE( fixture.redeemBlade( 1, 0x1111 )._result == EconomyResult::Ok );
    const vector<LedgerAssetID> listFirst = fixture.listOwnedItems( buyer );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    fixture.sweepJournal();

    SW_EXPECT_TRUE( fixture.redeemBlade( 1, 0x2222 )._result == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_TRUE( fixture.listOwnedItems( buyer ) == listFirst );
    LedgerAuditReport audit;
    SW_REQUIRE_TRUE( LedgerAuditReport::computeReport( fixture._database, audit ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( audit.isBalanced() );
}

/** @brief [EconomyReceiptsTest] 탈퇴가 소각한 장비의 환불은 상태만 바꾸고 거두지 못했다는 경고를 남기지 않는다(운영이 거둘 것이 없다 — 남기면 기대하지 않은 경고로 진다) */
SW_TEST_CASE( EconomyReceiptsTest, EquipmentRefundOfADeletedAccountIsQuiet )
{
    EquipmentReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeemBlade( 1, 0x1111 )._result == EconomyResult::Ok );
    fixture.deleteAccount( kBuyer );
    SW_REQUIRE_TRUE( fixture.listOwnedItems( LedgerHolder::makeAccount( kBuyer ) ).empty() );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded );
}

/** @brief [EconomyReceiptsTest] 장비의 부분 환불은 개체를 하나씩 거두고 창고에 넣은 것도 거둔다. 모두 거둔 뒤 빚이 남지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, EquipmentRefundTakesOneInstancePerUnit )
{
    EquipmentReceiptFixture fixture;
    const LedgerHolder      buyer = LedgerHolder::makeAccount( kBuyer );
    const LedgerHolder      stash = EconomyStoreLogic::makeStashHolder( kBuyer );
    SW_REQUIRE_TRUE( fixture.redeemBlade( 2, 0x1111 )._result == EconomyResult::Ok );
    const vector<LedgerAssetID> listOwned = fixture.listOwnedItems( buyer );
    SW_REQUIRE_EQUAL( size_t( 2 ), listOwned.size() );
    SW_REQUIRE_TRUE( fixture.moveBlade( listOwned[1], stash, "test/move/stash", true ) == LedgerResult::Ok );

    SW_EXPECT_TRUE( fixture.refundUnits( "r1", "com.x.blade", 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.listOwnedItems( buyer ).size() + fixture.listOwnedItems( stash ).size() );
    SW_EXPECT_TRUE( fixture.refundUnits( "r1", "com.x.blade", 1 ) == EconomyResult::AlreadyRefunded );
    SW_EXPECT_TRUE( fixture.refundUnits( "r2", "com.x.blade", 1 ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.listOwnedItems( buyer ).empty() );
    SW_EXPECT_TRUE( fixture.listOwnedItems( stash ).empty() );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "item.blade" ) );
    LedgerAuditReport audit;
    SW_REQUIRE_TRUE( LedgerAuditReport::computeReport( fixture._database, audit ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( audit.isBalanced() );
}

/** @brief [EconomyReceiptsTest] 이미 부서져 없는 장비의 환불은 빚을 만들지 않고 경고를 남긴다. 다시 온 환불은 멱등이다 */
SW_TEST_CASE( EconomyReceiptsTest, MissingEquipmentIsNeverDebt )
{
    SW_EXPECT_LOG( "EconomyStoreLogic.EquipmentNotRecovered" );
    EquipmentReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeemBlade( 1, 0x1111 )._result == EconomyResult::Ok );
    const vector<LedgerAssetID> listOwned = fixture.listOwnedItems( LedgerHolder::makeAccount( kBuyer ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listOwned.size() );
    SW_REQUIRE_TRUE( fixture.moveBlade( listOwned[0], LedgerHolder::makeSink(), "test/move/broken", false ) == LedgerResult::Ok );

    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, "item.blade" ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer, listOwned[0].getText() ) );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::AlreadyRefunded );
}

/** @brief [EconomyReceiptsTest] 청약철회는 손대지 않은 장비만 돌려받고, 손댄 것은 계정에 남긴다 */
SW_TEST_CASE( EconomyReceiptsTest, WithdrawTakesOnlyUntouchedEquipment )
{
    EquipmentReceiptFixture fixture;
    const LedgerHolder      buyer = LedgerHolder::makeAccount( kBuyer );
    SW_REQUIRE_TRUE( fixture.redeemBlade( 2, 0x1111 )._result == EconomyResult::Ok );
    const vector<LedgerAssetID> listOwned = fixture.listOwnedItems( buyer );
    SW_REQUIRE_EQUAL( size_t( 2 ), listOwned.size() );
    LedgerItemState worn;
    SW_REQUIRE_TRUE( LedgerStore::readItem( fixture._database, listOwned[0], worn ) == ServiceStoreResult::Ok );
    worn._durability = 12.0f;
    ServiceTransaction wear;
    SW_REQUIRE_TRUE( LedgerStore::stageItemState( fixture._database, kBuyer, listOwned[0], worn, wear ) == ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( fixture._database.commit( wear ) == ServiceStoreResult::Ok );

    const EconomyWithdrawReply withdrawn = fixture.withdraw( kBuyer );
    SW_EXPECT_TRUE( withdrawn._result == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), withdrawn._listWithdrawn.size() );
    SW_EXPECT_TRUE( withdrawn._listWithdrawn[0]._assetID == listOwned[1] );
    const vector<LedgerAssetID> listLeft = fixture.listOwnedItems( buyer );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLeft.size() );
    SW_EXPECT_TRUE( listLeft[0] == listOwned[0] );
}

/** @brief [EconomyReceiptsTest] 상품을 말하지 않는 부분 환불(구글)은 상품 하나짜리 주문에만 맞는다. 줄이 여럿이면 거두지 않고 오류 로그를 남긴다 */
SW_TEST_CASE( EconomyReceiptsTest, PartialRefundWithoutProductNeedsASingleLine )
{
    SW_EXPECT_LOG( "EconomyStoreLogic.RefundUnknownLine" );
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeemItems( kBuyer, {
                                                      ReceiptLineItem{ "com.x.gem100", 3 }
    } )
                         ._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.refundUnits( "1700000000000.1", "", 1 ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 200 ), fixture.getBalanceOf( kBuyer ) );

    ReceiptFixture multi;
    SW_REQUIRE_TRUE( multi.redeemItems( kBuyer, {
                                                    ReceiptLineItem{"com.x.gem100", 1},
                                                    ReceiptLineItem{ "com.x.gold5", 1}
    } )
                         ._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( multi.refundUnits( "1700000000000.1", "", 1 ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( int64( 100 ), multi.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 지급 전에 온 부분 환불은 그 수를 빼고 지급하게 한다. 다시 온 같은 환불은 더 거두지 않고, 모두 돌려준 주문은 지급하지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, PartialRefundBeforeRedeemGrantsTheRest )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.refundUnits( "r1", "com.x.gem100", 1 ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.redeemItems( kBuyer, {
                                                     ReceiptLineItem{ "com.x.gem100", 3 }
    } )
                        ._result == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 200 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_TRUE( fixture.refundUnits( "r1", "com.x.gem100", 1 ) == EconomyResult::AlreadyRefunded );
    SW_EXPECT_EQUAL( int64( 200 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_TRUE( fixture.refund() == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );

    ReceiptFixture all;
    SW_EXPECT_TRUE( all.refundUnits( "r1", "com.x.gem100", 2 ) == EconomyResult::Ok );
    SW_EXPECT_TRUE( all.redeemItems( kBuyer, {
                                                 ReceiptLineItem{ "com.x.gem100", 2 }
    } )
                        ._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_EQUAL( int64( 0 ), all.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 부분 환불 뒤 청약철회는 남은 수의 몫만 돌려받고, 그 뒤 온 부분 환불은 거두지 않는다. 변이: 철회가 분개의 다리를 그대로 쓰면 금이 0 이라 진다 */
SW_TEST_CASE( EconomyReceiptsTest, WithdrawAfterPartialRefundTakesOnlyTheRest )
{
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeemItems( kBuyer, {
                                                      ReceiptLineItem{ "com.x.gem100", 3 }
    } )
                         ._result == EconomyResult::Ok );
    SW_REQUIRE_TRUE( fixture.refundUnits( "r1", "com.x.gem100", 1 ) == EconomyResult::Ok );
    // 남은 몫은 보석 200 · 금 20 이다. 다른 주문으로 금 5 를 더 받아 두면 잔액이 남은 몫보다 많다(철회는 남은 몫까지만 거둔다)
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer, "tx2", ReceiptStatus::Valid, "com.x.gold5" )._result == EconomyResult::Ok );
    const EconomyWithdrawReply withdrawn = fixture.withdraw( kBuyer );
    SW_EXPECT_TRUE( withdrawn._result == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( int64( 5 ), fixture.getBalanceOf( kBuyer, "cur.gold" ) );
    SW_EXPECT_TRUE( fixture.refundUnits( "r2", "com.x.gem100", 1 ) == EconomyResult::AlreadyRefunded );
}

/** @brief [EconomyReceiptsTest] 줄 없는 지급 레코드(줄을 적기 전의 형식)는 깨진 레코드로 거절한다 — 판 번호 0 이라 옮기지 않고 형식 검사로 멈춘다 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemedReceiptWithoutLinesIsRejected )
{
    SW_EXPECT_LOG( "EconomyStoreLogic.ReceiptRecordShape" );
    ReceiptFixture fixture;
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    vector<ServiceRecord> listMark;
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( fixture._database, EconomyStoreLogic::getReceiptTable(), { "", "", 10 }, listMark ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listMark.size() );
    EconomyReceiptRecord legacy;
    legacy._state = EconomyReceiptState::Redeemed;
    ServiceTransaction overwrite;
    overwrite.put( EconomyStoreLogic::getReceiptTable(), listMark[0]._key, legacy );
    SW_REQUIRE_TRUE( fixture._database.commit( overwrite ) == ServiceStoreResult::Ok );

    SW_EXPECT_TRUE( fixture.refund().hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.refundUnits( "r1", "com.x.gem100", 1 ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 청약철회 거절: 다른 계정 · 없는 거래는 NotPurchaser, 기한이 지나면 WithdrawalExpired, 다 썼으면 NothingToWithdraw 다 */
SW_TEST_CASE( EconomyReceiptsTest, WithdrawRefusals )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.withdraw( kOther )._result == EconomyResult::NotPurchaser );
    SW_EXPECT_TRUE( fixture.withdraw( kBuyer, kNow, "tx-none" )._result == EconomyResult::NotPurchaser );
    (void)fixture.withdraw( kInvalidAccountID );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.withdraw( kBuyer, kNow + kWindow + Duration::fromMilliseconds( 1 ) )._result == EconomyResult::WithdrawalExpired );
    SW_EXPECT_EQUAL( int64( 100 ), fixture.getBalanceOf( kBuyer ) );

    fixture.spend( kBuyer, 100 );
    fixture.spend( kBuyer, 10, "cur.gold" );
    SW_EXPECT_TRUE( fixture.withdraw( kBuyer, kNow + kWindow )._result == EconomyResult::NothingToWithdraw ); // 기한 끝 시각은 안이다
}

/** @brief [EconomyReceiptsTest] 지갑과 내역: 지급 · 사용이 부호와 함께 최근 내역에 나온다 */
SW_TEST_CASE( EconomyReceiptsTest, WalletAndHistoryReflectMoves )
{
    ReceiptFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer )._result == EconomyResult::Ok );
    fixture.spend( kBuyer, 30 );

    EconomyWalletReply wallet;
    SW_EXPECT_TRUE( EconomyStoreLogic::readWallet( fixture._database, kBuyer, EconomyWalletRequest{}, wallet ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), wallet._listBalance.size() );

    EconomyHistoryRequest request;
    request._maxCount = 10;
    EconomyHistoryReply history;
    SW_EXPECT_TRUE( EconomyStoreLogic::readHistory( fixture._database, kBuyer, request, history ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), history._listHistory.size() );
    int64 total = 0;
    for ( const EconomyHistoryEntry& entry : history._listHistory )
    {
        for ( const LedgerBalance& change : entry._listChange )
        {
            if ( change._assetID.getText() == "cur.gem_paid" )
                total += change._amount;
        }
    }
    SW_EXPECT_EQUAL( int64( 70 ), total );
}

/** @brief [EconomyReceiptsTest] 서비스: 영수증은 스토어 검증 뒤에 지급한다. 등록 안 된 스토어 · 깨진 영수증 · 샌드박스는 거절, 멱등 키 없는 구매 · 로그인 전 요청도 거절한다 */
SW_TEST_CASE( EconomyReceiptsTest, ServiceRedeemsThroughTheValidator )
{
    EconomyServiceFixture           fixture;
    const EconomyService::CallReply redeemed = fixture.redeem( kBuyer, "fake|com.x.gem100|tx1|ok" );
    SW_EXPECT_TRUE( redeemed._result == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), fixture._data.getBalanceOf( kBuyer ) );

    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "not a receipt" )._result == EconomyResult::ReceiptInvalid );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "fake|com.x.gem100|tx2|sandbox" )._result == EconomyResult::ReceiptInvalid );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "fake|com.x.gem100|tx3|refunded" )._result == EconomyResult::ReceiptRefunded );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "fake|com.x.gem100|tx4|retry" )._result == EconomyResult::ReceiptPending );

    EconomyService::Call other{ kNow };
    other._redeem._storeName = "apple";
    other._redeem._payload   = "x";
    SW_EXPECT_TRUE( fixture.call( EconomyProtocol::Table::getIDOf<EconomyRedeemReceiptMethod>(), kBuyer, &other )._result == EconomyResult::ReceiptInvalid );

    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyPurchaseMethod>(), kBuyer );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kInvalidRequest ) );
    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyGetWalletMethod>(), kInvalidAccountID );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kUnauthenticated ) );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture.call( EconomyProtocol::Table::getIDOf<EconomyGetWalletMethod>(), kBuyer )._listBalance.size() );
}

/** @brief [EconomyReceiptsTest] 서비스: 창고를 바꾸는 요청은 멱등 키가 있어야 하고, 같은 키의 재시도는 한 번만 옮긴다. 로그인 전 요청은 거절한다 */
SW_TEST_CASE( EconomyReceiptsTest, ServiceMovesTheStashOnce )
{
    EconomyStashSettings stash;
    stash._baseSlotCount     = 1;
    stash._slotsPerExpansion = 1;
    stash._maxExpansionCount = 1;
    stash._expansionCurrency = "cur.gold";
    stash._expansionPrice    = 100;
    EconomyServiceFixture fixture{ false, makeEconomyPolicy()._receiptRedeemLimit, stash };
    SW_REQUIRE_TRUE( fixture.redeem( kBuyer, "fake|com.x.gold5|tx1|ok" )._result == EconomyResult::Ok );

    EconomyService::Call move{ kNow };
    move._stashMove._assetID = LedgerAssetID::parseOrEmpty( "cur.gold" );
    move._stashMove._amount  = 5;
    for ( const uint16 method : { EconomyProtocol::Table::getIDOf<EconomyStashDepositMethod>(), EconomyProtocol::Table::getIDOf<EconomyStashWithdrawMethod>(), EconomyProtocol::Table::getIDOf<EconomyStashExpandMethod>() } )
    {
        (void)fixture.call( method, kBuyer, &move );
        SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kInvalidRequest ) );
    }
    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyGetStashMethod>(), kInvalidAccountID );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kUnauthenticated ) );
    SW_EXPECT_EQUAL( int64( 5 ), fixture._data.getBalanceOf( kBuyer, "cur.gold" ) );

    move._idempotencyKey = NetIdempotencyKey{ 1u, 1u };
    SW_REQUIRE_TRUE( fixture.call( EconomyProtocol::Table::getIDOf<EconomyStashDepositMethod>(), kBuyer, &move )._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.call( EconomyProtocol::Table::getIDOf<EconomyStashDepositMethod>(), kBuyer, &move )._bReplayed == SW_TRUE );
    SW_EXPECT_EQUAL( int64( 0 ), fixture._data.getBalanceOf( kBuyer, "cur.gold" ) );
    const EconomyService::CallReply held = fixture.call( EconomyProtocol::Table::getIDOf<EconomyGetStashMethod>(), kBuyer );
    SW_REQUIRE_EQUAL( size_t( 1 ), held._listStash.size() );
    SW_EXPECT_EQUAL( int64( 5 ), held._listStash[0]._amount );
    SW_EXPECT_EQUAL( 1, held._slotCount );

    move._idempotencyKey = NetIdempotencyKey{ 1u, 2u };
    SW_EXPECT_TRUE( fixture.call( EconomyProtocol::Table::getIDOf<EconomyStashWithdrawMethod>(), kBuyer, &move )._listStash.empty() );
    SW_EXPECT_EQUAL( int64( 5 ), fixture._data.getBalanceOf( kBuyer, "cur.gold" ) );

    move._idempotencyKey = NetIdempotencyKey{ 1u, 3u };
    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyStashExpandMethod>(), kBuyer, &move );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kInsufficientFunds ) );
}

/** @brief [EconomyReceiptsTest] 서비스: 스토어가 보낸 환불 알림을 회수한다 */
SW_TEST_CASE( EconomyReceiptsTest, ServiceRevokesPushedRefunds )
{
    EconomyServiceFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "fake|com.x.gem100|tx1|ok" )._result == EconomyResult::Ok );
    FakeReceiptValidatorTestAccess::pushRefund( fixture._validator, "tx1", kNow );
    FakeReceiptValidatorTestAccess::pushRefund( fixture._validator, "tx1", kNow ); // 스토어는 다시 보낼 수 있다
    fixture.poll();
    SW_EXPECT_EQUAL( int64( 0 ), fixture._data.getBalanceOf( kBuyer ) );
}

/** @brief [EconomyReceiptsTest] 원장 보존 검사: 지급 · 사용 · 환불 뒤에도 잔액 합이 발행 - 소각과 맞는다(환불의 빚도 포함) */
SW_TEST_CASE( EconomyReceiptsTest, LedgerAuditStaysBalanced )
{
    EconomyServiceFixture fixture;
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "fake|com.x.gem100|tx1|ok" )._result == EconomyResult::Ok );
    fixture._data.spend( kBuyer, 70 );
    FakeReceiptValidatorTestAccess::pushRefund( fixture._validator, "tx1", kNow );
    fixture.poll();
    EconomyServiceTestAccess::requestLedgerAudit( fixture._service );
    fixture.poll();
    SW_EXPECT_TRUE( EconomyServiceTestAccess::wasLastAuditBalanced( fixture._service ) );
}

/** @brief [EconomyReceiptsTest] 지급 알림: 지급이 커밋된 뒤에만 스토어에 맡기고 레코드가 함께 남으며, 받았다는 답에 지운다. 지급 분개와 레코드는 한 트랜잭션이다 */
SW_TEST_CASE( EconomyReceiptsTest, DeliveryIsConfirmedAfterTheGrant )
{
    ReceiptFixture         data;
    MemoryServiceStore     store{ &data._database };
    DeliveryServiceFixture fixture( data, store );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1" ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), data.getBalanceOf( kBuyer ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );
    SW_EXPECT_EQUAL( string( "key.tx1" ), fixture._validator._listAsked[0]._deliveryKey );
    SW_EXPECT_EQUAL( string( "fake" ), fixture._validator._listAsked[0]._storeName );
    SW_EXPECT_EQUAL( size_t( 1 ), DeliveryTestUtil::countRecords( data ) );

    fixture._validator.answer( 0, ReceiptDeliveryStatus::Confirmed );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 0 ), DeliveryTestUtil::countRecords( data ) );
}

/** @brief [EconomyReceiptsTest] 지급이 지면 알리지 않는다 — 스토어가 환불하게 둔다. 저장소 실패 · 다른 구매자 · 이미 다른 계정이 받은 거래 모두 레코드도 알림도 없다. 저장소가 돌아와 다시 내면 그때 알린다 */
SW_TEST_CASE( EconomyReceiptsTest, FailedGrantIsNotConfirmed )
{
    ReceiptFixture         data;
    MemoryServiceStore     store{ &data._database };
    DeliveryServiceFixture fixture( data, store );
    fixture.poll(); // 기동 직후의 훑기를 먼저 끝낸다

    MemoryServiceDatabaseTestAccess::armFault( data._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1" ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture._validator._listAsked.empty() );
    SW_EXPECT_EQUAL( size_t( 0 ), DeliveryTestUtil::countRecords( data ) );
    SW_EXPECT_EQUAL( int64( 0 ), data.getBalanceOf( kBuyer ) );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1" ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );

    SW_EXPECT_TRUE( fixture.redeem( kOther, "tx1" ) == EconomyResult::AlreadyRedeemed );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );

    fixture._validator._buyerRule._binding = ReceiptBuyerBinding::AccountToken;
    fixture._validator._storeBuyerID       = ReceiptBuyerToken::make( kBuyer );
    SW_EXPECT_TRUE( fixture.redeem( kOther, "tx2" ) == EconomyResult::NotPurchaser );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), DeliveryTestUtil::countRecords( data ) );
}

/** @brief [EconomyReceiptsTest] 지급 알림의 재시도: 닿지 못하면 레코드가 남아 훑기 간격마다 다시 보내고, 날아가는 동안은 겹쳐 보내지 않으며, 거절은 지운다 */
SW_TEST_CASE( EconomyReceiptsTest, DeliveryRetriesUntilAnswered )
{
    ReceiptFixture         data;
    MemoryServiceStore     store{ &data._database };
    DeliveryServiceFixture fixture( data, store );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1" ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );

    fixture._now += Duration::fromMilliseconds( 1000 );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() ); // 아직 날아가는 중이다

    fixture._validator.answer( 0, ReceiptDeliveryStatus::Retry );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), DeliveryTestUtil::countRecords( data ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() ); // 간격 전이다

    fixture._now += Duration::fromMilliseconds( 1000 );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._validator._listAsked.size() );
    fixture._validator.answer( 1, ReceiptDeliveryStatus::Refused );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 0 ), DeliveryTestUtil::countRecords( data ) );
}

/** @brief [EconomyReceiptsTest] 재시작: 지급 뒤 알림을 끝내지 못하고 내려가도 다음 기동이 레코드를 읽어 다시 보낸다 — 메모리에만 있으면 3 일 뒤 스토어가 환불해 지급이 회수된다 */
SW_TEST_CASE( EconomyReceiptsTest, DeliverySurvivesARestart )
{
    ReceiptFixture     data;
    MemoryServiceStore store{ &data._database };
    {
        DeliveryServiceFixture before( data, store );
        SW_EXPECT_TRUE( before.redeem( kBuyer, "tx1" ) == EconomyResult::Ok );
    }
    DeliveryServiceFixture after( data, store );
    after.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), after._validator._listAsked.size() );
    SW_EXPECT_EQUAL( string( "key.tx1" ), after._validator._listAsked[0]._deliveryKey );
    SW_EXPECT_EQUAL( kFarDeadline.count(), after._validator._listAsked[0]._deadline.count() );
}

/** @brief [EconomyReceiptsTest] 같은 거래를 다시 내면 재생이지만 스토어가 아직 확인 전이라 했으니 다시 알린다 */
SW_TEST_CASE( EconomyReceiptsTest, ReplayedGrantIsConfirmedAgain )
{
    ReceiptFixture         data;
    MemoryServiceStore     store{ &data._database };
    DeliveryServiceFixture fixture( data, store );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1" ) == EconomyResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );
    fixture._validator.answer( 0, ReceiptDeliveryStatus::Confirmed );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 0 ), DeliveryTestUtil::countRecords( data ) );

    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1" ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 100 ), data.getBalanceOf( kBuyer ) );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._validator._listAsked.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), DeliveryTestUtil::countRecords( data ) );
}

/** @brief [EconomyReceiptsTest] 기한이 가까운데 끝나지 않은 지급 알림은 오류 로그를 한 번 남긴다(사람이 볼 시간) */
SW_TEST_CASE( EconomyReceiptsTest, DeliveryNearTheDeadlineAlarmsOnce )
{
    SW_EXPECT_LOG( "EconomyService.DeliveryNearDeadline" );
    ReceiptFixture         data;
    MemoryServiceStore     store{ &data._database };
    DeliveryServiceFixture fixture( data, store );
    fixture._validator._deadline = kNow + Duration::fromMilliseconds( 1000 );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "tx1" ) == EconomyResult::Ok );
    fixture._validator.answer( 0, ReceiptDeliveryStatus::Retry );
    fixture._now += Duration::fromMilliseconds( 1000 ); // 기한이 경고 폭(100) 안으로 왔다
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._validator._listAsked.size() );
    fixture._validator.answer( 1, ReceiptDeliveryStatus::Retry );
    fixture._now += Duration::fromMilliseconds( 1000 );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 3 ), fixture._validator._listAsked.size() ); // 기한이 지나도 스토어가 거절할 때까지 보낸다
}

/** @brief [EconomyReceiptsTest] 지급 알림 레코드: 판 번호가 다르거나 깨진 레코드는 오류와 함께 건너뛰고 나머지를 읽는다. 알림 키가 없는 결과는 일감을 만들지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, DeliveryRecordRules )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    ReceiptFixture          fixture;
    ReceiptValidationResult receipt;
    receipt._storeName     = "fake";
    receipt._transactionID = "tx1";
    ReceiptDeliveryTask task;
    SW_EXPECT_FALSE( EconomyStoreLogic::tryMakeDeliveryTask( receipt, task ) );
    receipt._deliveryKey = "k";
    SW_EXPECT_TRUE( EconomyStoreLogic::tryMakeDeliveryTask( receipt, task ) );
    SW_EXPECT_FALSE( task._recordKey.empty() );

    ServiceTransaction broken;
    ServiceStoreTestAccess::putBytes( broken, EconomyStoreLogic::getDeliveryTable(), "a", vector<uint8>{ 0xFF } );
    SW_EXPECT_TRUE( fixture._database.commit( broken ) == ServiceStoreResult::Ok );
    ServiceScanPage<ReceiptDeliveryTask> page;
    SW_EXPECT_TRUE( EconomyStoreLogic::listDeliveries( fixture._database, "", 10, page ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( page._listItem.empty() );
    SW_EXPECT_FALSE( page.hasMore() );
    SW_EXPECT_TRUE( EconomyStoreLogic::removeDelivery( fixture._database, "a" ) == ServiceStoreResult::Ok );
}

/**
 * @brief [EconomyReceiptsTest] 지급 알림 훑기는 앞 쪽의 마지막 키 뒤에서 잇고, 끝에 닿으면 처음으로 돌아간다.
 * @details 결함: 늘 처음부터 한 쪽만 읽어, 이 서버에 없는 스토어의 레코드가 앞자리를 채우면 뒤 알림은 한 번도 보내지 못한 채 기한을 넘겨 환불됐다.
 */
SW_TEST_CASE( EconomyReceiptsTest, DeliveryScanResumesAfterTheLastKey )
{
    SW_EXPECT_LOG( "EconomyService.DeliveryStoreNotConfigured" );
    ReceiptFixture     data;
    MemoryServiceStore store{ &data._database };
    DeliveryTestUtil::putRecord( data, "d/0", "other" );
    DeliveryTestUtil::putRecord( data, "d/1", "other" );
    DeliveryTestUtil::putRecord( data, "d/2", "fake" );
    DeliveryServiceFixture fixture( data, store, kNow, 2 );
    fixture.poll(); // 기동 직후 훑기는 앞 두 자리(d/0 · d/1)만 읽는다
    SW_EXPECT_TRUE( fixture._validator._listAsked.empty() );

    fixture._now += Duration::fromMilliseconds( 1000 );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );
    SW_EXPECT_EQUAL( string( "d/2" ), fixture._validator._listAsked[0]._recordKey );

    fixture._validator.answer( 0, ReceiptDeliveryStatus::Retry );
    fixture._now += Duration::fromMilliseconds( 1000 );
    fixture.poll(); // d/2 의 쪽이 가득 차지 않아 이 훑기는 처음(d/0 · d/1)부터다
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._validator._listAsked.size() );
    fixture._now += Duration::fromMilliseconds( 1000 );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._validator._listAsked.size() );
    SW_EXPECT_EQUAL( string( "d/2" ), fixture._validator._listAsked[1]._recordKey );
}

/** @brief [EconomyReceiptsTest] 환불 조회 기준: 기동 때 저장소에서 읽어 넘기고, 옮겨진 기준을 쓰며, 다시 켠 서비스가 그 값을 받는다 — 전에는 메모리에만 있어 재시작이 구간을 비웠다 */
SW_TEST_CASE( EconomyReceiptsTest, RefundCursorSurvivesARestart )
{
    ReceiptFixture     data;
    MemoryServiceStore store{ &data._database };
    MetricRegistry     metricRegistry;
    const auto         makeSettings = [&data]( ReceiptValidatorRegistry& registry, ServiceScheduler& scheduler )
    {
        EconomyService::Desc settings;
        settings._policy           = makeEconomyPolicy();
        settings._pScheduler       = &scheduler;
        settings._pCurrencyCatalog = &data._currencies;
        settings._pOfferCatalog    = SharedAssetRefTestAccess::borrow( &data._offers );
        settings._pItemCatalog     = &data._items;
        settings._pReceiptRegistry = &registry;
        settings._refundRecovery   = EconomyRefundRecoveryMode::Debt;
        return settings;
    };
    const auto poll = [&store]( EconomyService& service, UnixMilliseconds now )
    {
        for ( int32 round = 0; round < 4; ++round )
        {
            EconomyServiceTestAccess::update( service, now );
            while ( store.pollCompletions() > 0 )
            {
            }
        }
    };
    {
        CursorRecordingValidator validator;
        ReceiptValidatorRegistry registry;
        SW_EXPECT_TRUE( registry.registerValidator( &validator ) );
        ServiceScheduler scheduler;
        scheduler.initialize( store, 1 );
        EconomyService service{ metricRegistry };
        SW_EXPECT_TRUE( service.initialize( store, makeSettings( registry, scheduler ) ) );
        poll( service, kNow );
        SW_REQUIRE_EQUAL( size_t( 1 ), validator._listRestored.size() );
        SW_EXPECT_EQUAL( int64( 0 ), validator._listRestored[0].count() ); // 첫 기동이라 기준이 없다
        validator._moved = kNow + Duration::fromMilliseconds( 5 );
        poll( service, kNow );
        service.shutdown();
    }
    CursorRecordingValidator validator;
    ReceiptValidatorRegistry registry;
    SW_EXPECT_TRUE( registry.registerValidator( &validator ) );
    ServiceScheduler scheduler;
    scheduler.initialize( store, 1 );
    EconomyService service{ metricRegistry };
    SW_EXPECT_TRUE( service.initialize( store, makeSettings( registry, scheduler ) ) );
    poll( service, kNow + Duration::fromMilliseconds( 100 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), validator._listRestored.size() ); // 한 번만 넘긴다
    SW_EXPECT_EQUAL( ( kNow + Duration::fromMilliseconds( 5 ) ).count(), validator._listRestored[0].count() );
    service.shutdown();
}

/** @brief [EconomyReceiptsTest] 환불 조회 기준을 읽지 못하면 넘기지 않아 조회가 시작되지 않고, 다시 읽어 넘긴다 — 기준 없이 시작하면 구간을 건너뛴다 */
SW_TEST_CASE( EconomyReceiptsTest, UnreadableRefundCursorHoldsThePolling )
{
    SW_EXPECT_LOG( "EconomyService.RefundCursorReadFailed" );
    ReceiptFixture           data;
    MemoryServiceStore       store{ &data._database };
    CursorRecordingValidator validator;
    ReceiptValidatorRegistry registry;
    SW_EXPECT_TRUE( registry.registerValidator( &validator ) );
    ServiceScheduler scheduler;
    scheduler.initialize( store, 1 );
    EconomyService::Desc settings;
    settings._policy                    = makeEconomyPolicy();
    settings._pScheduler                = &scheduler;
    settings._pCurrencyCatalog          = &data._currencies;
    settings._pOfferCatalog             = SharedAssetRefTestAccess::borrow( &data._offers );
    settings._pItemCatalog              = &data._items;
    settings._pReceiptRegistry          = &registry;
    settings._policy._refundCursorRetry = Duration::fromMilliseconds( 1000 );
    settings._refundRecovery            = EconomyRefundRecoveryMode::Debt;
    MetricRegistry metricRegistry;
    EconomyService service{ metricRegistry };
    SW_EXPECT_TRUE( service.initialize( store, settings ) );

    MemoryServiceDatabaseTestAccess::armFault( data._database, ServiceStoreFault::RejectRead );
    EconomyServiceTestAccess::update( service, kNow );
    while ( store.pollCompletions() > 0 )
    {
    }
    EconomyServiceTestAccess::update( service, kNow + Duration::fromMilliseconds( 999 ) ); // 간격 전에는 다시 읽지 않는다
    while ( store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_TRUE( validator._listRestored.empty() );

    EconomyServiceTestAccess::update( service, kNow + Duration::fromMilliseconds( 1000 ) );
    while ( store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_EQUAL( size_t( 1 ), validator._listRestored.size() );
    service.shutdown();
}

/** @brief [EconomyReceiptsTest] 기준 시각의 저장 규칙: 없으면 0, 쓴 값을 읽고, 깨진 값은 오류와 Invalid 다 */
SW_TEST_CASE( EconomyReceiptsTest, RefundCursorRecord )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    ReceiptFixture   fixture;
    UnixMilliseconds lastRead{ 7 };
    SW_EXPECT_TRUE( EconomyStoreLogic::readRefundCursor( fixture._database, "google", lastRead ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), lastRead.count() );
    SW_EXPECT_TRUE( EconomyStoreLogic::writeRefundCursor( fixture._database, "google", kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( EconomyStoreLogic::readRefundCursor( fixture._database, "google", lastRead ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( kNow.count(), lastRead.count() );

    ServiceTransaction broken;
    ServiceStoreTestAccess::putBytes( broken, EconomyStoreLogicTestAccess::getRefundCursorTable(), "apple", vector<uint8>{} );
    SW_EXPECT_TRUE( fixture._database.commit( broken ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( EconomyStoreLogic::readRefundCursor( fixture._database, "apple", lastRead ) == ServiceStoreResult::Invalid );
}

/** @brief [EconomyReceiptsTest] 시작: 카탈로그가 없거나 환불 회수 정책을 정하지 않으면 서지 않는다 */
SW_TEST_CASE( EconomyReceiptsTest, ServiceNeedsDependencies )
{
    SW_EXPECT_LOG( "EconomyService.EconomyServiceNeedsCatalogs" );
    SW_EXPECT_LOG( "EconomyService.EconomyServiceNeedsRefundRecovery" );
    MetricRegistry metricRegistry;
    EconomyService service{ metricRegistry };

    ReceiptFixture     data;
    MemoryServiceStore store{ &data._database };
    SW_EXPECT_FALSE( service.initialize( store, EconomyService::Desc{} ) );
    EconomyService::Desc settings;
    settings._policy           = makeEconomyPolicy();
    settings._pCurrencyCatalog = &data._currencies;
    settings._pOfferCatalog    = SharedAssetRefTestAccess::borrow( &data._offers );
    settings._pItemCatalog     = &data._items;
    SW_EXPECT_FALSE( service.initialize( store, settings ) ); // 회수 정책은 코드 기본값이 없다 — 설정 `_refundRecovery` 가 고른다
}

/** @brief [EconomyReceiptsTest] 시작: 예약 테이블이 없으면 서지 않는다(원장 보존 검사가 조용히 꺼지지 않는다) */
SW_TEST_CASE( EconomyReceiptsTest, ServiceNeedsScheduler )
{
    SW_EXPECT_LOG( "EconomyService.EconomyServiceNeedsScheduler" );
    ReceiptFixture       data;
    MemoryServiceStore   store{ &data._database };
    EconomyService::Desc settings;
    settings._policy           = makeEconomyPolicy();
    settings._pCurrencyCatalog = &data._currencies;
    settings._pOfferCatalog    = SharedAssetRefTestAccess::borrow( &data._offers );
    settings._pItemCatalog     = &data._items;
    settings._refundRecovery   = EconomyRefundRecoveryMode::Debt;
    MetricRegistry metricRegistry;
    EconomyService service{ metricRegistry };
    SW_EXPECT_FALSE( service.initialize( store, settings ) );
}

/** @brief [EconomyReceiptsTest] 한 계정이 검증을 쌓으면 계정 상한에서 Busy 이고 다른 계정은 받는다. 답이 오면 자리가 풀린다. 상한이 없으면 한 계정이 스토어 호출 한도를 다 먹는다 */
SW_TEST_CASE( EconomyReceiptsTest, ValidationFloodIsBusyPerAccount )
{
    HoldingReceiptValidator  store;
    ReceiptValidatorRegistry registry;
    SW_REQUIRE_TRUE( registry.registerValidator( &store ) );
    uint64 ticket = 0;
    SW_EXPECT_TRUE( registry.submitValidation( "hold", "r", 7, UnixMilliseconds{}, ticket ) == ReceiptSubmitStatus::Busy ); // 상한을 받지 않은 레지스트리는 맡지 않는다
    constexpr int32 kMaxPerAccount = 3;
    registry.setPendingLimits( kMaxPerAccount, kMaxPerAccount + 1 );
    for ( int32 index = 0; index < kMaxPerAccount; ++index )
    {
        SW_EXPECT_TRUE( registry.submitValidation( "hold", "r", 7, UnixMilliseconds{}, ticket ) == ReceiptSubmitStatus::Submitted );
    }
    SW_EXPECT_TRUE( registry.submitValidation( "hold", "r", 7, UnixMilliseconds{}, ticket ) == ReceiptSubmitStatus::Busy );
    SW_EXPECT_EQUAL( uint64( 0 ), ticket );
    SW_EXPECT_TRUE( registry.submitValidation( "hold", "r", 8, UnixMilliseconds{}, ticket ) == ReceiptSubmitStatus::Submitted );
    SW_EXPECT_TRUE( registry.submitValidation( "hold", "r", 9, UnixMilliseconds{}, ticket ) == ReceiptSubmitStatus::Busy ); // 서버 전체 상한이다
    SW_EXPECT_TRUE( registry.submitValidation( "nope", "r", 9, UnixMilliseconds{}, ticket ) == ReceiptSubmitStatus::UnknownStore );

    store.answerAll();
    vector<ReceiptValidationResult> listResult;
    registry.pollCompletions( listResult );
    SW_EXPECT_EQUAL( size_t( kMaxPerAccount + 1 ), listResult.size() );
    SW_EXPECT_TRUE( registry.submitValidation( "hold", "r", 7, UnixMilliseconds{}, ticket ) == ReceiptSubmitStatus::Submitted );
}

/** @brief [EconomyReceiptsTest] 서비스 종료는 날아가던 검증을 Retry 로 끝내 ReceiptPending 으로 답한다. 스토어 응답은 `update` 만 진행하므로 레지스트리를 먼저 내리지 않으면 종료 대기가 시한까지 서고 호출을 답 없이 버린다 */
SW_TEST_CASE( EconomyReceiptsTest, ShutdownAnswersAValidationInFlight )
{
    ReceiptFixture           data;
    MemoryServiceStore       store{ &data._database };
    HoldingReceiptValidator  validator;
    ReceiptValidatorRegistry registry;
    SW_REQUIRE_TRUE( registry.registerValidator( &validator ) );
    ServiceScheduler scheduler;
    scheduler.initialize( store, 1 );
    EconomyService::Desc settings;
    settings._policy           = makeEconomyPolicy();
    settings._pScheduler       = &scheduler;
    settings._pCurrencyCatalog = &data._currencies;
    settings._pOfferCatalog    = SharedAssetRefTestAccess::borrow( &data._offers );
    settings._pItemCatalog     = &data._items;
    settings._pReceiptRegistry = &registry;
    settings._refundRecovery   = EconomyRefundRecoveryMode::Debt;
    MetricRegistry           metricRegistry;
    test::MemoryCacheFixture cache;
    EconomyService           service{ metricRegistry };
    SW_REQUIRE_TRUE( service.initialize( store, settings ) );
    service.attachCache( cache._router );

    EconomyReplySink     sink;
    EconomyService::Call call{ kNow };
    call._method            = EconomyProtocol::Table::getIDOf<EconomyRedeemReceiptMethod>();
    call._accountID         = kBuyer;
    call._redeem._storeName = "hold";
    call._redeem._payload   = "r";
    service.submitCall( call, SW_DELEGATE_METHOD( EconomyService::ReplyDelegate, &EconomyReplySink::onReply, &sink ) );
    cache.pollUntilIdle();
    EconomyServiceTestAccess::update( service, kNow );
    while ( store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_TRUE( sink._listReply.empty() ); // 스토어가 아직 답하지 않았다

    service.shutdown();
    SW_REQUIRE_EQUAL( size_t( 1 ), sink._listReply.size() );
    SW_EXPECT_TRUE( EconomyReplySink::toResult( sink._listReply[0] ) == EconomyResult::ReceiptPending );
}

/**
 * @brief [EconomyReceiptsTest] 영수증 지급 요청은 계정마다 창 한도까지만 레지스트리로 간다. 넘은 요청은 kRateLimited 이고 스토어 검증을 부르지 않으며(그 거래를 다른 계정이 지급받는다), 다른 계정은 제 창을 쓴다. 캐시가 세지 못하면 kUnavailable 이다
 * @details 변이: 창이 없던 때는 한 계정의 연타가 모두 스토어 검증으로 갔다(계정마다 동시 검증 상한만 있었다).
 */
SW_TEST_CASE( EconomyReceiptsTest, RedeemWindowIsPerAccount )
{
    EconomyServiceFixture fixture{ false, 2 };
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "fake|com.x.gem100|tx1|ok" )._result == EconomyResult::Ok );
    SW_EXPECT_TRUE( fixture.redeem( kBuyer, "fake|com.x.gem100|tx2|ok" )._result == EconomyResult::Ok );
    (void)fixture.redeem( kBuyer, "fake|com.x.gem100|tx3|ok" );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( fixture._lastRetryAfter == makeEconomyPolicy()._receiptRedeemSpan );                 // 같은 프로세스 호출도 원격과 같은 몸을 받는다
    SW_EXPECT_TRUE( fixture.redeem( kOther, "fake|com.x.gem100|tx3|ok" )._result == EconomyResult::Ok ); // kBuyer 의 셋째 요청은 tx3 를 쓰지 않았다
    SW_EXPECT_EQUAL( 1, countRedeemDeniedOf( fixture._data._database, kBuyer ) );
    SW_EXPECT_EQUAL( 0, countRedeemDeniedOf( fixture._data._database, kOther ) );

    fixture._cache._store.shutdown(); // 캐시가 닿지 않는다
    (void)fixture.redeem( kOther, "fake|com.x.gem100|tx4|ok" );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( 0, countRedeemDeniedOf( fixture._data._database, kOther ) ); // 세지 못한 거절은 한도 거절이 아니다
}

/** @brief [EconomyReceiptsTest] 결함: 거래소 쓰기에 계정 창이 없어 한 계정이 등록 · 취소를 연타할 수 있었다. 한도를 넘으면 kRateLimited 이고, 목록은 세지 않으며, 다른 계정은 제 창을 쓴다 */
SW_TEST_CASE( EconomyReceiptsTest, MarketWriteWindowIsPerAccount )
{
    EconomyMarketSettings market = makeMarketSettings();
    market._requestLimit         = 1;
    EconomyServiceFixture fixture{ false, makeEconomyPolicy()._receiptRedeemLimit, EconomyStashSettings{}, market };
    EconomyService::Call  cancel{ kNow };
    cancel._listing._listingID = "gone";
    cancel._idempotencyKey     = NetIdempotencyKey{ 1u, 1u };
    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyCancelListingMethod>(), kBuyer, &cancel );
    SW_EXPECT_TRUE( fixture._lastServiceResult == EconomyResult::ListingGone );
    cancel._idempotencyKey = NetIdempotencyKey{ 1u, 2u };
    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyCancelListingMethod>(), kBuyer, &cancel );
    SW_EXPECT_TRUE( fixture._lastServiceResult.hasError( OnlineError::kRateLimited ) );
    SW_EXPECT_TRUE( fixture._lastRetryAfter == market._requestSpan );
    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyBrowseMarketMethod>(), kBuyer );
    SW_EXPECT_TRUE( fixture._lastServiceResult == EconomyResult::Ok );
    (void)fixture.call( EconomyProtocol::Table::getIDOf<EconomyCancelListingMethod>(), kOther, &cancel );
    SW_EXPECT_TRUE( fixture._lastServiceResult == EconomyResult::ListingGone );
}

/** @brief [EconomyReceiptsTest] 결함: 원장 지표의 자산 라벨이 장비 개체 id 라 시리즈가 장비 수만큼 늘었다. 같은 정의의 개체는 한 시리즈로 합한다 */
SW_TEST_CASE( EconomyReceiptsTest, LedgerMetricsLabelDefinitionsNotInstances )
{
    EconomyServiceFixture fixture;
    for ( uint64 instanceID = 1; instanceID <= 3; ++instanceID )
    {
        const optional<LedgerAssetID> blade = LedgerAssetID::makeItemInstance( "blade", instanceID );
        SW_REQUIRE_TRUE( blade.has_value() );
        StringBuilder<constant::buffer::kMax128> journalKey;
        journalKey.appendFormat( "test/mint/%#", instanceID );
        test::LedgerTestUtil::mintItem( fixture._data._database, kBuyer, blade->getText(), LedgerItemState{}, journalKey.view() );
    }
    EconomyServiceTestAccess::requestLedgerAudit( fixture._service );
    fixture.poll();
    string text;
    fixture._metricRegistry.writePrometheusText( text );
    SW_EXPECT_TRUE( text.find( "economy_issued_total{asset=\"item.blade\"} 3" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "economy_ledger_imbalance{asset=\"item.blade\"} 0" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "item.blade-" ) == string::npos );
}

/** @brief [EconomyReceiptsTest] 거래소를 연 서비스는 틱에서 기간이 끝난 등록을 판 사람에게 돌려준다(판 사람이 거두지 않아도 된다) */
SW_TEST_CASE( EconomyReceiptsTest, ServiceTickReturnsExpiredListings )
{
    const EconomyMarketSettings market = makeMarketSettings();
    EconomyServiceFixture       fixture{ false, makeEconomyPolicy()._receiptRedeemLimit, EconomyStashSettings{}, market };
    test::LedgerTestUtil::grant( fixture._data._database, test::OpenLedgerPolicy::get(), kBuyer, "item.hat", 1, "test/grant/hat" );
    EconomyMarketLogic::Input input;
    input._assetID    = LedgerAssetID::parseOrEmpty( "item.hat" );
    input._listingID  = "l1";
    input._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( kBuyer ), 1, 1 );
    input._amount     = 1;
    input._price      = 10;
    input._accountID  = kBuyer;
    input._now        = kNow - Duration::fromHours( 2 );
    EconomyPurchaseReply reply;
    SW_REQUIRE_TRUE( EconomyMarketLogic::sell( fixture._data._database, fixture._data._currencies, market, input, reply ) == EconomyResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), fixture._data.getBalanceOf( kBuyer, "item.hat" ) );
    fixture.poll();
    SW_EXPECT_EQUAL( int64( 1 ), fixture._data.getBalanceOf( kBuyer, "item.hat" ) );
    SW_EXPECT_EQUAL( 0, fixture._data._database.countRecords( EconomyMarketLogic::getListingTable() ) );
}

SW_TEST_FILE_END()
