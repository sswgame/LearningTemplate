// MailboxServiceTest — 우편함 끝단(클라이언트 · 호스트 · 서비스 · 메모리 저장소): 입구(로그인 · 멱등 키 · 깨진 본문 · 모르는 메서드), 목록 · 수령 · 삭제와 클라이언트 캐시, 캠페인 메모리와 재읽기 실패,
// 만료 정리, 공통 범주의 재시도와 응답 기억, 새 우편 알림과 오프라인 푸시, 지표. 저장 규칙은 MailboxStoreLogicTest 가 본다. 프로토콜 표로 선 키트의 본보기이다(nogpu).
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxService.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IOfflinePushSink.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailCampaign.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxServiceTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Mail/Server/ServiceMailStoreTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestMailboxService )

using namespace sw;

namespace
{
    constexpr AccountID        kPlayer = 22;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr int32            kClaimedRetentionDays = 1; ///< 받은 우편을 남기는 기간(키트 설정의 가장 짧은 값)

    /** @brief 상한이 없고 모든 자산이 이전 가능인 원장 정책입니다. 정책 규칙은 MailboxStoreLogicTest 가 본다. */
    const ILedgerPolicy& getOpenLedgerPolicy()
    {
        return test::OpenLedgerPolicy::get();
    }

    /** @brief 호스트와 클라이언트까지 실제로 도는 묶음입니다. 선언 순서가 수명이다(서비스가 망보다 오래 산다). */
    struct MailboxFixture
    {
        MailboxService          _service{};
        test::OnlineTestFixture _rig{ false };
        ServiceScheduler        _scheduler{}; ///< 만료 정리의 예약 테이블이다(이 테스트는 갱신하지 않고 `requestSweep` 로 정리를 돌린다)
        MailboxClient           _client{};
        int32                   _clientIndex{ -1 };

        explicit MailboxFixture( MailboxService::Desc settings, bool bLogin = true )
        {
            _scheduler.initialize( _rig._server._store, 1 );
            settings._pScheduler = &_scheduler;
            SW_EXPECT_TRUE( _service.initialize( _rig._server._store, getOpenLedgerPolicy(), settings, _rig._server._metricRegistry ) );
            SW_EXPECT_TRUE( _rig._server._host.registerServerService( &_service ) );
            _rig._server.start();
            _clientIndex = _rig._clients.connect( _rig._server._port, { &_client } );
            _client.initialize( &_rig._clients.getClient( _clientIndex ) );
            update();
            if ( bLogin )
            {
                _rig._clients.login( _clientIndex, kPlayer );
                update();
            }
        }

        ~MailboxFixture() { _service.shutdown(); }

        void update( UnixMilliseconds now = kNow ) { test::OnlineTestUtil::updateAll( { &_rig._server }, _rig._clients, test::OnlineTestClock{ now } ); }

        template <typename TKey>
        OnlineResult<typename MailboxClient::MethodOf<TKey>::Reply> call( const typename MailboxClient::MethodOf<TKey>::Request& request, const NetIdempotencyKey& key = NetIdempotencyKey{}, UnixMilliseconds now = kNow )
        {
            using Result    = OnlineResult<typename MailboxClient::MethodOf<TKey>::Reply>;
            Result result   = {};
            bool   bReplied = false;
            (void)_client.template call<TKey>( request, OnlineReplyDelegate<typename MailboxClient::MethodOf<TKey>::Reply>{ [&result, &bReplied]( const Result& reply )
            {
                result   = reply;
                bReplied = true;
            } },
                                               key );
            update( now );
            SW_EXPECT_TRUE( bReplied );
            return result;
        }

        OnlineResult<MailboxListReply> list( UnixMilliseconds now = kNow ) { return call<MailboxListMethod>( MailboxListRequest{}, NetIdempotencyKey{}, now ); }

        /** @brief 클라이언트 창구를 거치지 않고 본문을 그대로 보내 공통 오류를 받습니다(창구는 키 없는 수령 · 깨진 본문을 만들지 않는다). */
        uint16 sendRaw( uint16 method, const BitWriter& body, const OnlineServiceClient::RequestParams& params = OnlineServiceClient::RequestParams{} )
        {
            uint16 errorCode = OnlineError::kOk;
            bool   bReplied  = false;
            (void)_rig._clients.getClient( _clientIndex ).sendRequest( method, body, params, OnlineServiceClient::ResponseDelegate{ [&errorCode, &bReplied]( const OnlineServiceClient::Response& response )
            {
                errorCode = response._errorCode;
                bReplied  = true;
            } } );
            update();
            SW_EXPECT_TRUE( bReplied );
            return errorCode;
        }

        string sendMail( int64 amount, UnixMilliseconds expires = UnixMilliseconds{ 0 }, string_view idempotencyKey = "mail.a" )
        {
            ServiceMailMessage message;
            message._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( "cur.gold" ), amount } );
            message._titleKey           = "mail.reward";
            message._idempotencyKey     = string( idempotencyKey );
            message._fundingHolder      = LedgerHolder::makeMint();
            message._recipientAccountID = kPlayer;
            message._created            = kNow;
            message._expires            = expires;
            message._expiryAction       = ServiceMailStoreTestAccess::getDefaultExpiryAction( message._fundingHolder );
            ServiceTransaction transaction;
            string             mailKey;
            bool               bReplayed = false;
            SW_EXPECT_TRUE( ServiceMailStore::stageSend( _rig._database, message, transaction, mailKey, bReplayed ) == LedgerResult::Ok );
            SW_EXPECT_TRUE( _rig._database.commit( transaction ) == ServiceStoreResult::Ok );
            return mailKey;
        }

        int64 getBalanceOf( AccountID accountID ) { return test::LedgerTestUtil::readAccountBalance( _rig._database, accountID, "cur.gold" ); }
    };

    struct MailboxServiceTestUtil
    {
        /** @brief 새 우편 알림을 돌지 않는 설정입니다(알림을 보는 케이스만 켠다). */
        static MailboxService::Desc makeQuietSettings()
        {
            MailboxService::Desc settings;
            settings._sweepInterval          = Duration::fromMilliseconds( 60000 );
            settings._delivery._campaignRefresh        = Duration::fromMilliseconds( 60000 );
            settings._delivery._sweepBatchCount        = 256;
            settings._delivery._notificationBatchCount = 32;
            settings._delivery._notificationInterval   = Duration::zero();
            settings._claimedRetentionDays   = kClaimedRetentionDays;
            settings._maxClaimAllCount       = 16;
            settings._maxClaimAllScanCount   = 500;
            settings._parcel._deliveryDelay  = Duration::zero();
            settings._parcel._retention      = Duration::fromDays( 30 );
            settings._parcel._feeCurrency = "cur.gold";
            settings._parcel._baseFee     = 2;
            settings._parcel._maxSendPerDay   = 5;
            return settings;
        }

        static MailboxMailRequest makeMailRequest( string_view mailKey )
        {
            MailboxMailRequest request;
            request._mailKey = string( mailKey );
            return request;
        }
    };

    /** @brief 오프라인 푸시 호출을 셉니다. */
    class FakeOfflinePush final : public IOfflinePushSink
    {
    public:
        vector<AccountID> _listAccount{};

        void sendOfflinePush( AccountID accountID, string_view /*titleKey*/, string_view /*bodyKey*/, string_view /*deepLink*/, UnixMilliseconds /*now*/ ) override { _listAccount.push_back( accountID ); }
    };

    /** @brief 계정 찾기를 들고 있다가 테스트가 답하는 접속 상태입니다(서버 여러 대 구성). */
    class FakeMailPresence final : public AccountPresence
    {
    public:
        size_t getPendingCount() const { return _listFind.size(); }

        uint64 submitFindByDisplayName( string_view /*displayName*/, const AccountPresenceDelegate& /*onFound*/, const Subscription& /*owner*/ ) override { return 0; }
        uint64 submitFindByAccount( AccountID /*accountID*/, const AccountPresenceDelegate& onFound, const Subscription& /*owner*/ ) override
        {
            _listFind.push_back( PendingFind{ onFound, ++_lastRequestID } );
            return _lastRequestID;
        }
        bool relayRemotePush( const OnlinePushRelay& /*relay*/ ) override { return false; }

        /** @brief 맨 앞 찾기에 @p read 로 답합니다. 계정 id 는 실제 구현처럼 접속해 있을 때만 싣는다. */
        void answerFront( ReadResult read )
        {
            const PendingFind find = _listFind.front();
            _listFind.erase( _listFind.begin() );
            AccountPresenceResult result;
            result._requestID = find._requestID;
            result._read      = read;
            find._onFound( result );
        }

    protected:
        void releaseSubscription( uint64 /*id*/ ) override {}

    private:
        struct PendingFind
        {
            AccountPresenceDelegate _onFound;
            uint64                  _requestID;
        };

        vector<PendingFind> _listFind{};
        uint64              _lastRequestID{ 0 };
    };
} // namespace

/** @brief [MailboxServiceTest] 입구: 로그인 전은 kUnauthenticated, 키 없는 수령 · 깨진 본문 · 모르는 메서드는 kInvalidRequest 이고 저장소에 닿지 않는다 */
SW_TEST_CASE( MailboxServiceTest, EntryRules )
{
    {
        MailboxFixture anonymous( MailboxServiceTestUtil::makeQuietSettings(), false );
        SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, anonymous.list()._errorCode );
    }
    MailboxFixture fixture( MailboxServiceTestUtil::makeQuietSettings() );
    const string   mailKey = fixture.sendMail( 5 );

    BitWriter claimBody;
    SW_REQUIRE_TRUE( MailboxProtocol::MessageTypes::write( claimBody, MailboxServiceTestUtil::makeMailRequest( mailKey ) ) );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( MailboxProtocol::Table::getIDOf<MailboxClaimMethod>(), claimBody ) );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( MailboxProtocol::Table::getIDOf<MailboxClaimAllMethod>(), BitWriter{} ) );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kPlayer ) );

    BitWriter brokenBody;
    brokenBody.writeVarUint( 7u );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( MailboxProtocol::Table::getIDOf<MailboxListMethod>(), brokenBody ) );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.sendRaw( static_cast<uint16>( MailboxProtocol::kMethodRange + 0x7F ), BitWriter{} ) );
}

/** @brief [MailboxServiceTest] 흐름: 목록이 캐시를 채우고, 읽음 · 수령 · 지우기가 그 우편을 바로 고치며, 수령하면 잔액이 오르고 답에 잔액이 실린다 */
SW_TEST_CASE( MailboxServiceTest, ListClaimDelete )
{
    MailboxFixture fixture( MailboxServiceTestUtil::makeQuietSettings() );
    const string   mailKey = fixture.sendMail( 5 );

    const OnlineResult<MailboxListReply> listed = fixture.list();
    SW_EXPECT_TRUE( listed.isOk() );
    SW_EXPECT_FALSE( listed._idempotencyKey.isValid() ); // 읽기(`ReadOnly`)는 창구가 키를 만들지 않는다
    SW_REQUIRE_EQUAL( size_t( 1 ), listed._reply._listMail.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._client.getMails().size() );
    SW_EXPECT_EQUAL( 1, fixture._client.countUnread() );

    const OnlineResult<MailboxResultReply> marked = fixture.call<MailboxMarkReadMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ) );
    SW_EXPECT_TRUE( marked.isOk() );
    SW_EXPECT_FALSE( marked._idempotencyKey.isValid() ); // 본래 멱등(`IdempotentSet`)도 키가 없다
    SW_EXPECT_EQUAL( 0, fixture._client.countUnread() );

    const OnlineResult<MailboxClaimReply> claimed = fixture.call<MailboxClaimMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ) );
    SW_EXPECT_TRUE( claimed.isOk() );
    SW_EXPECT_FALSE( claimed._reply._listBalance.empty() );
    SW_EXPECT_TRUE( claimed._idempotencyKey.isValid() ); // 키를 넘기지 않아도 창구가 만들었다
    SW_EXPECT_EQUAL( int64( 5 ), fixture.getBalanceOf( kPlayer ) );
    SW_EXPECT_TRUE( fixture._client.getMails()[0]._state == ServiceMailState::Claimed );

    const OnlineResult<MailboxResultReply> deleted = fixture.call<MailboxDeleteMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ) );
    SW_EXPECT_TRUE( deleted.isOk() );
    SW_EXPECT_FALSE( deleted._idempotencyKey.isValid() ); // 본래 멱등(`IdempotentRemove`)도 키가 없다
    SW_EXPECT_TRUE( fixture._client.getMails().empty() );
    SW_EXPECT_TRUE( fixture.list()._reply._listMail.empty() );
}

/** @brief [MailboxServiceTest] 업무 결과는 공통 범주가 아니라 응답의 결과 칸으로 온다 */
SW_TEST_CASE( MailboxServiceTest, DomainResultTravelsInTheReply )
{
    MailboxFixture fixture( MailboxServiceTestUtil::makeQuietSettings() );
    const string   mailKey = fixture.sendMail( 5 );

    const OnlineResult<MailboxResultReply> refused = fixture.call<MailboxDeleteMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ) );
    SW_EXPECT_EQUAL( OnlineError::kOk, refused._errorCode );
    SW_EXPECT_TRUE( refused._reply._result == MailboxResult::HasAttachments );
    SW_EXPECT_FALSE( refused.isOk() );
    SW_EXPECT_FALSE( refused.isRetryable() );
}

/** @brief [MailboxServiceTest] 모두 받기: 받은 수를 돌려주고 잔액이 합만큼 오른다 */
SW_TEST_CASE( MailboxServiceTest, ClaimAllCounts )
{
    MailboxFixture fixture( MailboxServiceTestUtil::makeQuietSettings() );
    (void)fixture.sendMail( 5, UnixMilliseconds{ 0 }, "mail.a" );
    (void)fixture.sendMail( 7, UnixMilliseconds{ 0 }, "mail.b" );
    const OnlineResult<MailboxClaimReply> claimed = fixture.call<MailboxClaimAllMethod>( OnlineNoBody{} );
    SW_EXPECT_TRUE( claimed.isOk() );
    SW_EXPECT_EQUAL( 2, claimed._reply._claimedCount );
    SW_EXPECT_EQUAL( int64( 12 ), fixture.getBalanceOf( kPlayer ) );
}

/** @brief [MailboxServiceTest] 캠페인: 틱이 읽어 메모리에 두고 첫 쪽 목록 앞에 끼운다. 끝난 캠페인은 빠지고, 읽기가 실패하면 있던 목록을 둔다 */
SW_TEST_CASE( MailboxServiceTest, CampaignsAppearInFirstPage )
{
    SW_EXPECT_LOG( "MailboxService.MailCampaignsCouldNot" );
    MailboxService::Desc settings       = MailboxServiceTestUtil::makeQuietSettings();
    settings._delivery._campaignRefresh = Duration::fromMilliseconds( 1000 );
    MailboxFixture fixture( settings );

    ServiceMailCampaign campaign;
    campaign._campaignID   = 1;
    campaign._instigatorID = 7;
    campaign._titleKey     = "mail.campaign";
    campaign._start        = kNow - Duration::fromMilliseconds( 1 );
    campaign._end          = kNow + Duration::fromMilliseconds( 10000 );
    campaign._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( "cur.gold" ), 3 } );
    ServiceTransaction transaction;
    SW_REQUIRE_TRUE( ServiceMailCampaign::stageCreate( campaign, transaction ) );
    SW_REQUIRE_TRUE( fixture._rig._database.commit( transaction ) == ServiceStoreResult::Ok );

    SW_EXPECT_TRUE( fixture.list()._reply._listMail.empty() ); // 아직 다시 읽지 않았다
    fixture.update( kNow + Duration::fromMilliseconds( 1000 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.list( kNow + Duration::fromMilliseconds( 1000 ) )._reply._listMail.size() );

    MemoryServiceDatabaseTestAccess::armFault( fixture._rig._database, ServiceStoreFault::RejectRead );
    fixture.update( kNow + Duration::fromMilliseconds( 2000 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.list( kNow + Duration::fromMilliseconds( 2000 ) )._reply._listMail.size() );

    fixture.update( kNow + Duration::fromMilliseconds( 12000 ) );
    SW_EXPECT_TRUE( fixture.list( kNow + Duration::fromMilliseconds( 12000 ) )._reply._listMail.empty() );
}

/** @brief [MailboxServiceTest] TTL: 끝난 캠페인과 그 수령 표식(묶음 줄 하나)을 기간 뒤에 지운다. 색인 없는 옛 표식은 백필이 캠페인을 읽어 줄을 채운다(감사 O-9) */
SW_TEST_CASE( MailboxServiceTest, EndedCampaignsAndClaimsExpire )
{
    MemoryServiceDatabase database;
    ServiceMailCampaign   campaign;
    campaign._campaignID   = 1;
    campaign._instigatorID = 7;
    campaign._titleKey     = "mail.campaign";
    campaign._start        = kNow - Duration::fromMilliseconds( 1 );
    campaign._end          = kNow + Duration::fromMilliseconds( 10000 );
    campaign._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( "cur.gold" ), 3 } );
    ServiceTransaction created;
    SW_REQUIRE_TRUE( ServiceMailCampaign::stageCreate( campaign, created ) );
    SW_REQUIRE_TRUE( database.commit( created ) == ServiceStoreResult::Ok );
    ServiceTransaction claims; // 받은 계정의 표식 둘과, 색인보다 먼저 지운 캠페인의 옛 표식 하나
    ServiceStoreTestAccess::putBytes( claims, ServiceMailCampaign::getClaimTable(), ServiceMailCampaignClaimKey{ uint64( 1 ), uint64( 100 ) }.view(), vector<uint8>{}, ServiceRecord::kAbsentVersion );
    ServiceStoreTestAccess::putBytes( claims, ServiceMailCampaign::getClaimTable(), ServiceMailCampaignClaimKey{ uint64( 1 ), uint64( 101 ) }.view(), vector<uint8>{}, ServiceRecord::kAbsentVersion );
    ServiceStoreTestAccess::putBytes( claims, ServiceMailCampaign::getClaimTable(), ServiceMailCampaignClaimKey{ uint64( 9 ), uint64( 100 ) }.view(), vector<uint8>{}, ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( database.commit( claims ) == ServiceStoreResult::Ok );

    ServiceTTLRule        claimRule    = ServiceMailCampaign::makeClaimTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule        campaignRule = ServiceMailCampaign::makeCampaignTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, claimRule, kNow + Duration::fromMilliseconds( 5000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );                                          // 캠페인이 없는 옛 표식만 - 받을 캠페인이 없다
    SW_EXPECT_EQUAL( 2, database.countRecords( ServiceMailCampaign::getClaimTable() ) ); // 진행 중인 캠페인의 표식은 남는다(다시 받기를 막는다)
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, claimRule, kNow + Duration::fromMilliseconds( 12000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceMailCampaign::getClaimTable() ) );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, campaignRule, kNow + Duration::fromMilliseconds( 12000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceMailCampaign::getCampaignTable() ) );
}

/** @brief [MailboxServiceTest] 정리: 만료된 우편을 치워 목록에서 사라진다 */
SW_TEST_CASE( MailboxServiceTest, SweepRemovesExpiredMail )
{
    MailboxFixture fixture( MailboxServiceTestUtil::makeQuietSettings() );
    (void)fixture.sendMail( 5, kNow + Duration::fromMilliseconds( 10 ) );
    MailboxServiceTestAccess::requestSweep( fixture._service );
    fixture.update( kNow + Duration::fromMilliseconds( 11 ) );
    SW_EXPECT_TRUE( fixture.list( kNow + Duration::fromMilliseconds( 11 ) )._reply._listMail.empty() );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kPlayer ) ); // 발행한 재원은 받지 않으면 사라진다
}

/** @brief [MailboxServiceTest] 시작: 받은 우편의 보관 기간이 없으면 서지 않는다(설정 필수 값, 기본값으로 메우지 않는다) */
SW_TEST_CASE( MailboxServiceTest, NeedsClaimedRetention )
{
    SW_EXPECT_LOG( "MailboxService.ClaimedRetentionMissing" );
    MemoryServiceDatabase database;
    MemoryServiceStore    store{ &database };
    MailboxService::Desc  settings = MailboxServiceTestUtil::makeQuietSettings();
    settings._claimedRetentionDays = 0;
    MetricRegistry metricRegistry;
    MailboxService service;
    SW_EXPECT_FALSE( service.initialize( store, getOpenLedgerPolicy(), settings, metricRegistry ) );
}

/** @brief [MailboxServiceTest] 시작: 예약 테이블이 없으면 서지 않는다(만료 정리가 조용히 꺼지지 않는다) */
SW_TEST_CASE( MailboxServiceTest, NeedsScheduler )
{
    SW_EXPECT_LOG( "MailboxService.SchedulerMissing" );
    MemoryServiceDatabase database;
    MemoryServiceStore    store{ &database };
    MetricRegistry        metricRegistry;
    MailboxService        service;
    SW_EXPECT_FALSE( service.initialize( store, getOpenLedgerPolicy(), MailboxServiceTestUtil::makeQuietSettings(), metricRegistry ) );
}

/** @brief [MailboxServiceTest] 시작: 우편함 키트는 원장 정책(경제 키트)을 필수로 받는다 — 경제 키트 없는 설정은 기동 오류다. 정책 없이 서면 다른 계정이 맡긴 유료 재화도 받는다 */
SW_TEST_CASE( MailboxServiceTest, MailboxKitWithoutEconomyKitStopsStartup )
{
    const string failure = test::OnlineRuntimeFixture::describeStartupFailure( R"({ "mailbox": {} })", kNow );
    SW_EXPECT_TRUE( failure.find( "needs economy" ) != string::npos );
}

/** @brief [MailboxServiceTest] 정리: 받은 우편은 받은 뒤 보관 기간이 지나면 정리가 지운다 — 우편 레코드가 0 이 되고 받은 재화는 그대로다 */
SW_TEST_CASE( MailboxServiceTest, SweepRemovesClaimedMail )
{
    MailboxFixture fixture( MailboxServiceTestUtil::makeQuietSettings() );
    const string   mailKey = fixture.sendMail( 5, kNow + Duration::fromMilliseconds( 10 ) );
    SW_EXPECT_TRUE( fixture.call<MailboxClaimMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ) ).isOk() );
    MailboxServiceTestAccess::requestSweep( fixture._service );
    fixture.update( kNow + Duration::fromMilliseconds( 11 ) );
    SW_EXPECT_EQUAL( 1, fixture._rig._database.countRecords( ServiceMailStore::getMailTable() ) ); // 원래 만료가 지났어도 보관 기간까지 남는다
    MailboxServiceTestAccess::requestSweep( fixture._service );
    fixture.update( kNow + Duration::fromDays( kClaimedRetentionDays ) );
    SW_EXPECT_EQUAL( 0, fixture._rig._database.countRecords( ServiceMailStore::getMailTable() ) );
    SW_EXPECT_EQUAL( int64( 5 ), fixture.getBalanceOf( kPlayer ) );
}

/** @brief [MailboxServiceTest] 일시 장애는 공통 범주로 와서 기억되지 않아 같은 멱등 키의 재시도가 서비스에 닿아 끝나고, 끝난 수령은 기억한 답을 주어 원장이 한 번만 움직인다 */
SW_TEST_CASE( MailboxServiceTest, RetryableCategoryReachesTheServiceAgain )
{
    MailboxFixture fixture( MailboxServiceTestUtil::makeQuietSettings() );
    const string   mailKey = fixture.sendMail( 5 );

    MemoryServiceDatabaseTestAccess::armFault( fixture._rig._database, ServiceStoreFault::RejectCommit );
    const OnlineResult<MailboxClaimReply> failed = fixture.call<MailboxClaimMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ) );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, failed._errorCode );
    SW_EXPECT_TRUE( failed.isRetryable() );
    SW_EXPECT_EQUAL( int64( 0 ), fixture.getBalanceOf( kPlayer ) );

    const OnlineResult<MailboxClaimReply> retried = fixture.call<MailboxClaimMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ), failed._idempotencyKey );
    SW_EXPECT_TRUE( retried.isOk() );
    SW_EXPECT_EQUAL( 1, retried._reply._claimedCount );
    SW_EXPECT_EQUAL( int64( 5 ), fixture.getBalanceOf( kPlayer ) );

    const OnlineResult<MailboxClaimReply> replayed = fixture.call<MailboxClaimMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ), failed._idempotencyKey );
    SW_EXPECT_TRUE( replayed.isOk() ); // 다시 처리했다면 AlreadyClaimed 이다
    SW_EXPECT_EQUAL( 1, replayed._reply._claimedCount );
    SW_EXPECT_EQUAL( int64( 5 ), fixture.getBalanceOf( kPlayer ) );
}

/** @brief [MailboxServiceTest] 알림: 접속한 계정의 새 우편은 표에 적은 알림으로 클라이언트에 닿는다 */
SW_TEST_CASE( MailboxServiceTest, NewMailPushReachesTheClient )
{
    MailboxService::Desc settings            = MailboxServiceTestUtil::makeQuietSettings();
    settings._delivery._notificationInterval = Duration::fromMilliseconds( 1 );
    MailboxFixture fixture( settings );
    const string   mailKey = fixture.sendMail( 5 );
    fixture.update( kNow + Duration::fromMilliseconds( 10 ) );

    ConsumerToken token;
    SW_REQUIRE_TRUE( fixture._client.makeNewMailPoller().claim( token ) );
    vector<MailboxNewMail> listNewMail;
    fixture._client.makeNewMailPoller().takeAll( token, listNewMail );
    SW_REQUIRE_EQUAL( size_t( 1 ), listNewMail.size() );
    SW_EXPECT_EQUAL( mailKey, listNewMail[0]._mailKey );
}

/** @brief [MailboxServiceTest] 알림: 접속하지 않은 계정의 새 우편은 기기 푸시로 간다 */
SW_TEST_CASE( MailboxServiceTest, NewMailGoesToOfflinePushWhenAway )
{
    FakeOfflinePush    offlinePush;
    MailboxService::Desc settings            = MailboxServiceTestUtil::makeQuietSettings();
    settings._delivery._notificationInterval = Duration::fromMilliseconds( 1 );
    settings._pOfflinePush         = &offlinePush;
    MailboxFixture fixture( settings, false );
    (void)fixture.sendMail( 5 );
    fixture.update( kNow + Duration::fromMilliseconds( 10 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), offlinePush._listAccount.size() );
    SW_EXPECT_EQUAL( kPlayer, offlinePush._listAccount[0] );
}

/**
 * @brief [MailboxServiceTest] 서버 여러 대: 어느 서버에도 접속하지 않았거나 찾기가 실패하면 받는 계정으로 기기 푸시가 간다
 * @details 변이: 찾기 결과의 계정 id(접속해 있지 않으면 0)로 푸시하면 0 이라 아무것도 보내지 않아 진다.
 */
SW_TEST_CASE( MailboxServiceTest, NewMailGoesToOfflinePushAfterPresenceLookup )
{
    FakeOfflinePush    offlinePush;
    FakeMailPresence   presence;
    MailboxService::Desc settings            = MailboxServiceTestUtil::makeQuietSettings();
    settings._delivery._notificationInterval = Duration::fromMilliseconds( 1 );
    settings._pOfflinePush         = &offlinePush;
    settings._pPresence            = &presence;
    MailboxFixture fixture( settings, false );
    (void)fixture.sendMail( 5, UnixMilliseconds{ 0 }, "mail.a" );
    fixture.update( kNow + Duration::fromMilliseconds( 10 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), presence.getPendingCount() );
    presence.answerFront( ReadResult::Missing );
    SW_REQUIRE_EQUAL( size_t( 1 ), offlinePush._listAccount.size() );
    SW_EXPECT_EQUAL( kPlayer, offlinePush._listAccount[0] );

    (void)fixture.sendMail( 5, UnixMilliseconds{ 0 }, "mail.b" );
    fixture.update( kNow + Duration::fromMilliseconds( 20 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), presence.getPendingCount() );
    presence.answerFront( ReadResult::Invalid ); // 접속 여부를 모르면 기기 푸시로 알린다
    SW_REQUIRE_EQUAL( size_t( 2 ), offlinePush._listAccount.size() );
    SW_EXPECT_EQUAL( kPlayer, offlinePush._listAccount[1] );
}

/** @brief [MailboxServiceTest] 지표: 업무 결과와 공통 범주를 메서드마다 한 표에 센다 */
SW_TEST_CASE( MailboxServiceTest, MetricsCountKitResultsAndCommonCategories )
{
    MailboxFixture  fixture( MailboxServiceTestUtil::makeQuietSettings() );
    MetricRegistry& registry = fixture._rig._server._metricRegistry;
    const string    mailKey  = fixture.sendMail( 5 );

    (void)fixture.list();
    BitWriter claimBody;
    SW_REQUIRE_TRUE( MailboxProtocol::MessageTypes::write( claimBody, MailboxServiceTestUtil::makeMailRequest( mailKey ) ) );
    (void)fixture.sendRaw( MailboxProtocol::Table::getIDOf<MailboxClaimMethod>(), claimBody ); // 키가 없다
    (void)fixture.call<MailboxDeleteMethod>( MailboxServiceTestUtil::makeMailRequest( mailKey ) );

    const auto readCount = [&registry]( const utf8* pMethod, const utf8* pResult )
    {
        const vector<MetricRegistry::Label> listLabel = {
            {"service", "mailbox"},
            { "method",   pMethod},
            { "result",   pResult}
        };
        const MetricCounter* pCounter = registry.registerCounter( "service_requests_total", "Service requests by method and result", listLabel );
        return pCounter != nullptr ? pCounter->getValue() : uint64( 0 );
    };
    SW_EXPECT_EQUAL( uint64( 1 ), readCount( "list", "ok" ) );
    SW_EXPECT_EQUAL( uint64( 1 ), readCount( "claim", "error_invalid_request" ) );
    SW_EXPECT_EQUAL( uint64( 1 ), readCount( "delete", "has_attachments" ) );
}

/** @brief [MailboxServiceTest] 조립: 설정 글이 고른 키트 · 저장소로 서버가 서고 클라이언트가 끝까지 지난다. 저장소 항목을 고르지 않으면 서지 않는다 */
SW_TEST_CASE( MailboxServiceTest, ServerAssembledFromConfigServesTheClient )
{
    // 우편함 키트는 경제 키트의 원장 정책을 필수로 받는다 — 화폐 · 상품 카탈로그를 임시 영역에 쓴다
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "mail.currencies.xml" ), R"(<CurrencyCatalog><Currency id="cur.gold"/><Currency id="cur.gem"/></CurrencyCatalog>)" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "mail.offers.xml" ), R"(<OfferCatalog><Offer id="pack"><Price asset="cur.gold" amount="1"/><Grant asset="cur.gem" amount="1"/></Offer></OfferCatalog>)" ).has_value() );
    StringBuilder<constant::buffer::kMax2048> kitJSON;
    kitJSON.appendFormat( R"("economy": { "_currencyCatalog": "%#/mail.currencies.xml", "_offerCatalog": "%#/mail.offers.xml", "_refundRecovery": "Debt", "_stash": { "_baseSlotCount": 8, "_slotsPerExpansion": 4, "_maxExpansionCount": 4, "_expansionCurrency": "cur.gold", "_expansionPrice": 100 }, "_policy": { "_withdrawalSpan": 604800000, "_refundCursorRetry": 30000, "_deliveryScanInterval": 300000, "_deliveryAlarmMargin": 86400000, "_deliveryScanMaxCount": 200, "_auditMinuteOfDay": 270, "_receiptRedeemLimit": 10, "_receiptRedeemSpan": 60000, "_maxPendingReceiptPerAccount": 4, "_maxPendingReceiptCount": 256 } },
"mailbox": { "_sweepInterval": 60000, "_claimedRetentionDays": 30, "_delivery": { "_campaignRefresh": 60000, "_notificationInterval": 1000, "_sweepBatchCount": 256, "_notificationBatchCount": 32 }, "_maxClaimAllCount": 16, "_maxClaimAllScanCount": 500, "_endedCampaignTTL": { "_expireAfterDays": 30, "_maxScanPerSweep": 100, "_maxDeletePerSweep": 100 }, "_parcel": { "_deliveryDelay": 2000, "_retention": 2592000000, "_feeCurrency": "cur.gold", "_baseFee": 5, "_attachmentFee": 1, "_insuranceFee": 10, "_lossPermille": 0, "_maxSendPerDay": 20 } })",
                          test::ScopedScratchDomain::kDomain, test::ScopedScratchDomain::kDomain );
    constexpr const utf8*                     kServerJSON = R"({ "_mapStore": { "local": { "_driver": "memory" } }, "_mapCache": { "local": { "_driver": "memory" } } })";
    StringBuilder<constant::buffer::kMax2048> onlineJSON;
    onlineJSON.appendFormat( R"({ "_storeName": "local", "_cacheName": "local", "_mapKit": { "testLogin": {}, %# } })", kitJSON.view() );

    MailboxClient              client; // 묶음보다 먼저 선언해 나중에 지운다 - 지울 때 스스로 등록을 푼다
    test::OnlineRuntimeFixture fixture;
    {
        const expected<void> result = fixture.fromConfig( test::OnlineRuntimeFixture::withServerBaseSettings( kServerJSON ), test::OnlineRuntimeFixture::withBaseSettings( onlineJSON.view() ), kNow );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    const int32 clientIndex = fixture._clients.connect( test::OnlineRuntimeFixture::kPort, { &client } );
    client.initialize( &fixture._clients.getClient( clientIndex ) );
    fixture.updateAll( test::OnlineTestClock{ kNow } );
    fixture._clients.login( clientIndex, kPlayer );
    fixture.updateAll( test::OnlineTestClock{ kNow } );

    bool bReplied = false;
    (void)client.call<MailboxListMethod>( MailboxListRequest{}, OnlineReplyDelegate<MailboxListReply>{ [&bReplied]( const OnlineResult<MailboxListReply>& result )
    {
        SW_EXPECT_TRUE( result.isOk() );
        bReplied = true;
    } } );
    fixture.updateAll( test::OnlineTestClock{ kNow } );
    SW_EXPECT_TRUE( bReplied );

    StringBuilder<constant::buffer::kMax2048> unnamedJSON;
    unnamedJSON.appendFormat( R"({ "_mapKit": { %# } })", kitJSON.view() );
    test::OnlineRuntimeFixture unnamed;
    const expected<void>       failed1 = unnamed.fromConfig( test::OnlineRuntimeFixture::withServerBaseSettings( kServerJSON ), test::OnlineRuntimeFixture::withBaseSettings( unnamedJSON.view() ), kNow );
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( "_storeName" ) != string::npos );
}

/** @brief [MailboxServiceTest] 수령 · 소포 응답의 바뀐 잔액 수에는 상한이 없다 — 첨부한 자산 종류가 정한다 */
SW_TEST_CASE( MailboxServiceTest, BalancesPastTheOldCapRoundTrip )
{
    const LedgerBalance balance{ LedgerAssetID::parseOrEmpty( "item.wood" ), 3 };
    MailboxClaimReply   claim;
    claim._listBalance.assign( 1500, balance );
    test::NetBodyTestUtil::expectPayloadRoundTrips( claim );
    MailboxParcelReply parcel;
    parcel._listBalance.assign( 1500, balance );
    test::NetBodyTestUtil::expectPayloadRoundTrips( parcel );
}

SW_TEST_FILE_END()
