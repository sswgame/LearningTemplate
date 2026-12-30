// CacheAccountPresenceTest — 서버 여러 대의 접속 상태: 한 서버가 적은 계정을 다른 서버가 id · 표시 이름(대소문자 무시)으로 찾고, 떠나면 지우되 다른 서버로 옮긴 기록은 남기며,
// 캐시 장애와 캐시가 없는 호스트의 찾기는 "접속 안 함" 이 아니라 찾기 실패로 끝나고, 놓은 주인 몫의 찾기는 부르지 않는다. 서버 둘이 메모리 캐시 · 로컬 버스를 나눈다(`OnlineTestFixture.h`).
// 알림 중계는 A 의 `sendRemotePushFrom` → 버스 → B 의 받은 계정 차단 거름 → 클라이언트까지 진짜 사슬로 본다(거래 · 우편 테스트는 가짜 접속 상태를 쓴다).
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Time/IClock.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/CacheAccountPresence.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestCacheAccountPresence )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr AccountID        kAlice  = 42;
    constexpr uint64           kServer = 1;
    constexpr uint64           kOther  = 2;

    // 운영은 `Revoked` 를 중계하지 않는다. 계정 키트 안에서 쓸 수 있는 알림이 이것뿐이라 이 테스트만 그 줄을 중계 줄로 적은 표를 올린다(이름은 빌드에서 하나뿐이어야 한다).
    using RelayTestTable = OnlineProtocolTable<AccountProtocol, AccountProtocol::kMethodRange, OnlineMethodList<>, OnlinePushList<OnlineRelayedPushDesc<AccountRevokedPush, AccountRevokedPush>>>;
    static_assert( RelayTestTable::getPushTypeOf<AccountRevokedPush>() == AccountProtocol::Table::getPushTypeOf<AccountRevokedPush>(), "the relay test table must keep the kit's push number" );

    const OnlinePushRelayEntry kRevokedRelayForTest{ "CacheAccountPresenceTest.Revoked", RelayTestTable{} };

    /** @brief 받는 계정 Bob 의 차단 목록입니다. `kBlockedSender` 는 막았고, Carol 과의 관계는 아직 읽지 않았다(Unknown). */
    class RecipientBlockList final : public IAccountBlockList
    {
    public:
        static constexpr AccountID kBob           = 43;
        static constexpr AccountID kBlockedSender = 50;
        static constexpr AccountID kCarol         = 51;
        static constexpr AccountID kDave          = 52;

        AccountBlockState getBlockState( AccountID ownerID, AccountID otherID ) const override
        {
            if ( ownerID != kBob )
                return AccountBlockState::NotBlocked;
            if ( otherID == kBlockedSender )
                return AccountBlockState::Blocked;
            return otherID == kCarol ? AccountBlockState::Unknown : AccountBlockState::NotBlocked;
        }
        ServiceStoreResult readBlockState( IServiceStoreConnection& /*connection*/, AccountID /*ownerID*/, AccountID /*otherID*/, AccountBlockState& outState ) const override
        {
            outState = AccountBlockState::Unknown;
            return ServiceStoreResult::Unavailable;
        }
    };

    /** @brief Bob 의 클라이언트에 온 `Revoked` 알림의 사유 코드를 적습니다. 경우마다 사유 코드를 달리 보내 어느 알림이 왔는지 가른다. */
    class RevokedPushSink final : public OnlineClientService
    {
    public:
        vector<string> _listReasonCode{};

        const OnlineProtocolEntry& getProtocol() const override { return AccountProtocol::kOnlineEntry; }
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {}
        void                       onServicePush( uint16 type, BitReader& body ) override
        {
            AccountRevokedPush push;
            if ( type == AccountProtocol::Table::getPushTypeOf<AccountRevokedPush>() && AccountProtocol::MessageTypes::read( body, push ) == LayoutReadResult::Ok )
                _listReasonCode.push_back( push._reasonCode );
        }

        int32 countOf( const utf8* pReasonCode ) const
        {
            return ContainerUtil::countIf( _listReasonCode, [pReasonCode]( const string& reasonCode )
            { return reasonCode == pReasonCode; } );
        }
    };

    /**
     * @brief 서버의 중계 주제(`push.<서버>`)를 구독해 접속 상태로 넘기는 서비스입니다. 운영은 `AccountService::attachHost` · `onServerBusMessage` 가 같은 일을 한다.
     * @details 호스트에 올리지 않고 버스 구독에만 쓴다. 호스트보다 먼저 사라져 구독을 놓는다.
     */
    class PushTopicForwarder final : public IOnlineServerService
    {
    public:
        explicit PushTopicForwarder( CacheAccountPresence& presence )
            : _presence{ presence }
            , _subscription{}
        {
        }

        void subscribe( OnlineServiceHost& host ) { _subscription = host.subscribeServerBus( CacheAccountPresence::makePushTopic( host.getServerBus()->getServerID() ), this ); }

        const OnlineProtocolEntry& getProtocol() const override { return AccountProtocol::kOnlineEntry; }
        void                       onServiceRequest( OnlineServiceHost& /*host*/, const OnlineCallContext& /*context*/, BitReader& /*body*/ ) override {}
        void                       onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message ) override
        {
            (void)_presence.handlePushMessage( bus, message );
        }

    private:
        CacheAccountPresence& _presence;
        Subscription          _subscription;
    };

    struct FoundSink
    {
        vector<AccountPresenceResult> _listResult{};

        void onFound( const AccountPresenceResult& result ) { _listResult.push_back( result ); }
    };

    /** @brief 캐시 · 버스를 나눈 서버 둘과 서버마다의 접속 상태입니다. 접속 상태는 호스트가 살아 있을 때 내린다. */
    struct PresenceFixture
    {
        LoopbackStreamNetwork  _network{ 9u };
        MemoryServiceDatabase  _database{};
        MemoryCacheDatabase    _cacheDatabase{ ClockReference::realTime() };
        LocalServerBusBroker      _broker{};
        test::OnlineTestServer _serverA{ _network, &_database, &_cacheDatabase, &_broker, kServer };
        test::OnlineTestServer _serverB{ _network, &_database, &_cacheDatabase, &_broker, kOther };
        OnlinePushRelayLog     _relayLogA{ _serverA._metricRegistry };
        OnlinePushRelayLog     _relayLogB{ _serverB._metricRegistry };
        CacheAccountPresence   _presenceA{};
        CacheAccountPresence   _presenceB{};
        FoundSink              _sink{};
        Subscription           _ownerB{};

        PresenceFixture()
        {
            _serverA.start();
            _serverB.start();
            _presenceA.attach( &_serverA._host, _relayLogA );
            _presenceB.attach( &_serverB._host, _relayLogB );
            _ownerB = _presenceB.createFindSubscription();
        }

        ~PresenceFixture()
        {
            _ownerB.reset();
            _presenceA.shutdown();
            _presenceB.shutdown();
        }

        void poll()
        {
            for ( int32 round = 0; round < 6; ++round )
            {
                _serverA.update( kNow );
                _serverB.update( kNow );
                _presenceA.update( kNow );
                _presenceB.update( kNow );
            }
        }

        AccountPresenceDelegate makeDelegate() { return SW_DELEGATE_METHOD( AccountPresenceDelegate, &FoundSink::onFound, &_sink ); }

        /** @brief 서버 B 에서 찾고 결과 하나를 받습니다. */
        AccountPresenceResult findAccountFromB( AccountID accountID )
        {
            _sink._listResult.clear();
            const uint64 lookupID = _presenceB.submitFindByAccount( accountID, makeDelegate(), _ownerB );
            poll();
            return takeOne( lookupID );
        }

        AccountPresenceResult findNameFromB( string_view displayName )
        {
            _sink._listResult.clear();
            const uint64 lookupID = _presenceB.submitFindByDisplayName( displayName, makeDelegate(), _ownerB );
            poll();
            return takeOne( lookupID );
        }

        AccountPresenceResult takeOne( uint64 lookupID )
        {
            SW_EXPECT_TRUE( lookupID != 0 );
            SW_EXPECT_EQUAL( size_t( 1 ), _sink._listResult.size() );
            if ( _sink._listResult.empty() )
                return AccountPresenceResult{};
            SW_EXPECT_EQUAL( lookupID, _sink._listResult[0]._requestID );
            return _sink._listResult[0];
        }
    };

    struct CacheAccountPresenceTestUtil
    {
        static AccountIdentity makeIdentity( AccountID accountID, const utf8* pDisplayName )
        {
            AccountIdentity identity;
            identity._accountID   = accountID;
            identity._displayName = pDisplayName;
            return identity;
        }

        static AccountRevokedPush makeRevoked( const utf8* pReasonCode )
        {
            AccountRevokedPush push;
            push._reasonCode = pReasonCode;
            return push;
        }

        /** @brief 조립 레지스트리의 중계 거절 지표 `online_push_relay_rejected_total` 값입니다(중계 기록이 올린 카운터와 같은 것이다). */
        static uint64 getRelayRejectedCount( MetricRegistry& registry )
        {
            return registry.registerCounter( "online_push_relay_rejected_total", "Relayed pushes this process could not convert to its own build (no entry, other body type, unreadable body)" )->getValue();
        }
    };
} // namespace

/** @brief [CacheAccountPresenceTest] 서버 A 에 접속한 계정을 서버 B 가 계정 id 와 표시 이름(대소문자 무시)으로 찾고, 접속한 서버를 받는다 */
SW_TEST_CASE( CacheAccountPresenceTest, OtherServerFindsTheAccountByIDAndName )
{
    PresenceFixture fixture;
    SW_REQUIRE_TRUE( fixture._presenceA.isEnabled() && fixture._presenceB.isEnabled() );
    fixture._presenceA.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alice" ) );
    fixture.poll();

    const AccountPresenceResult byAccount = fixture.findAccountFromB( kAlice );
    SW_EXPECT_TRUE( byAccount.isOnline() );
    SW_EXPECT_EQUAL( kServer, byAccount._serverID );
    SW_EXPECT_EQUAL( kAlice, byAccount._identity._accountID );

    const AccountPresenceResult byName = fixture.findNameFromB( "ALICE" );
    SW_EXPECT_TRUE( byName.isOnline() );
    SW_EXPECT_EQUAL( kServer, byName._serverID );
    SW_EXPECT_EQUAL( kAlice, byName._identity._accountID );
    SW_EXPECT_EQUAL( string( "Alice" ), byName._identity._displayName );

    SW_EXPECT_FALSE( fixture.findAccountFromB( kAlice + 1 ).isOnline() );
    SW_EXPECT_FALSE( fixture.findNameFromB( "Bob" ).isOnline() );
}

/** @brief [CacheAccountPresenceTest] 떠나면 기록을 지우지만, 그사이 다른 서버에 새로 접속했으면 그쪽 기록을 남긴다(내 것일 때만 지운다) */
SW_TEST_CASE( CacheAccountPresenceTest, LeavingErasesOnlyItsOwnRecord )
{
    PresenceFixture fixture;
    fixture._presenceA.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alice" ) );
    fixture.poll();
    fixture._presenceA.recordOffline( kAlice );
    fixture.poll();
    SW_EXPECT_FALSE( fixture.findAccountFromB( kAlice ).isOnline() );
    SW_EXPECT_FALSE( fixture.findNameFromB( "Alice" ).isOnline() );

    fixture._presenceA.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alice" ) );
    fixture.poll();
    fixture._presenceB.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alice" ) ); // 새 로그인이 이긴다
    fixture.poll();
    fixture._presenceA.recordOffline( kAlice ); // A 의 늦은 정리가 B 의 기록을 지우면 안 된다
    fixture.poll();
    const AccountPresenceResult moved = fixture.findAccountFromB( kAlice );
    SW_EXPECT_TRUE( moved.isOnline() );
    SW_EXPECT_EQUAL( kOther, moved._serverID );
}

/** @brief [CacheAccountPresenceTest] 표시 이름이 바뀌면 이전 이름으로는 찾지 못하고 새 이름으로 찾는다 */
SW_TEST_CASE( CacheAccountPresenceTest, RenameMovesTheNameRecord )
{
    PresenceFixture fixture;
    fixture._presenceA.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alice" ) );
    fixture.poll();
    fixture._presenceA.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alicia" ) );
    fixture.poll();
    SW_EXPECT_FALSE( fixture.findNameFromB( "Alice" ).isOnline() );
    const AccountPresenceResult renamed = fixture.findNameFromB( "alicia" );
    SW_EXPECT_TRUE( renamed.isOnline() );
    SW_EXPECT_EQUAL( kAlice, renamed._identity._accountID );
}

/**
 * @brief [CacheAccountPresenceTest] 캐시 장애는 "접속 안 함" 이 아니다. 없는 기록은 Missing 이고, 캐시가 답하지 못하면 계정 id · 이름 찾기 모두 Invalid(찾기 실패)다
 * @details 변이: 캐시 결과를 보지 않고 값을 못 읽으면 Missing 으로 답하면 아래 isLookupFailed 단언이 진다. 그러면 귓속말 · 거래 초대가 상대 없음, 매칭 유예가 파티 추방으로 끝난다.
 */
SW_TEST_CASE( CacheAccountPresenceTest, CacheFailureIsNotReadAsOffline )
{
    PresenceFixture fixture;
    fixture._presenceA.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alice" ) );
    fixture.poll();
    const AccountPresenceResult missingAccount = fixture.findAccountFromB( kAlice + 1 );
    SW_EXPECT_TRUE( missingAccount._read == ReadResult::Missing );
    SW_EXPECT_TRUE( fixture.findNameFromB( "Bob" )._read == ReadResult::Missing );

    fixture._serverB._cache.shutdown(); // 서버 B 의 캐시가 답하지 못한다(Unavailable)
    const AccountPresenceResult failedAccount = fixture.findAccountFromB( kAlice );
    SW_EXPECT_TRUE( failedAccount.isLookupFailed() );
    SW_EXPECT_FALSE( failedAccount.isOnline() );
    SW_EXPECT_TRUE( fixture.findNameFromB( "Alice" ).isLookupFailed() );
}

/** @brief [CacheAccountPresenceTest] 캐시 · 버스가 없는(붙지 않은) 접속 상태의 찾기는 맡긴 함수 안이 아니라 다음 틱에 한 번 끝난다. 접속 여부를 모르니 실패(Invalid)이고, 없는 계정 0 은 Missing 이다 */
SW_TEST_CASE( CacheAccountPresenceTest, DetachedFindEndsFailedOnTheNextTick )
{
    MetricRegistry       metricRegistry;
    OnlinePushRelayLog   relayLog( metricRegistry );
    CacheAccountPresence presence;
    presence.attach( nullptr, relayLog );
    SW_EXPECT_FALSE( presence.isEnabled() );
    Subscription owner = presence.createFindSubscription();
    FoundSink    sink;
    const uint64 lookupID = presence.submitFindByAccount( kAlice, SW_DELEGATE_METHOD( AccountPresenceDelegate, &FoundSink::onFound, &sink ), owner );
    SW_EXPECT_TRUE( lookupID != 0 );
    SW_EXPECT_TRUE( sink._listResult.empty() );
    presence.update( kNow );
    SW_REQUIRE_EQUAL( size_t( 1 ), sink._listResult.size() );
    SW_EXPECT_EQUAL( lookupID, sink._listResult[0]._requestID );
    SW_EXPECT_TRUE( sink._listResult[0].isLookupFailed() );
    presence.update( kNow );
    SW_EXPECT_EQUAL( size_t( 1 ), sink._listResult.size() );

    (void)presence.submitFindByAccount( kInvalidAccountID, SW_DELEGATE_METHOD( AccountPresenceDelegate, &FoundSink::onFound, &sink ), owner );
    presence.update( kNow );
    SW_REQUIRE_EQUAL( size_t( 2 ), sink._listResult.size() );
    SW_EXPECT_TRUE( sink._listResult[1]._read == ReadResult::Missing );
    owner.reset();
}

/** @brief [CacheAccountPresenceTest] 주인 몫을 놓은 찾기는 답이 와도 부르지 않고, 살아 있지 않은 몫으로는 맡기지 않는다(오류) */
SW_TEST_CASE( CacheAccountPresenceTest, ReleasedOwnerIsNotCalled )
{
    PresenceFixture fixture;
    fixture._presenceA.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( kAlice, "Alice" ) );
    fixture.poll();
    Subscription owner = fixture._presenceB.createFindSubscription();
    (void)fixture._presenceB.submitFindByAccount( kAlice, fixture.makeDelegate(), owner );
    owner.reset();
    fixture.poll();
    SW_EXPECT_TRUE( fixture._sink._listResult.empty() );

    SW_EXPECT_LOG( "CacheAccountPresence.CacheAccountPresenceFindWithoutLive" );
    SW_EXPECT_EQUAL( uint64( 0 ), fixture._presenceB.submitFindByAccount( kAlice, fixture.makeDelegate(), owner ) );
}

/**
 * @brief [CacheAccountPresenceTest] 서버 A 가 보낸 계정 알림(`sendRemotePushFrom`)은 버스를 건너 서버 B 에서 받는 계정의 차단으로 걸러진다. 막은 사람과 관계를 아직 모르는 사람의 알림은 가지 않는다
 * @details 변이: B 의 `deliverRelay` 가 `sendPush` 를 부르거나 봉투가 `_senderID` 를 싣지 않으면 막힌 사람 · Carol 의 알림이 Bob 에게 가서 첫 단언이 진다.
 *          음성 대조: 막지 않은 사람과 시스템 알림은 가고, 차단 목록을 떼면 막힌 사람의 알림도 간다(버린 까닭이 중계 항목 · 연결이 아니라 차단이다).
 */
SW_TEST_CASE( CacheAccountPresenceTest, RelayedPushFromABlockedSenderIsDroppedOnTheReceivingServer )
{
    using Block = RecipientBlockList;
    RecipientBlockList blockList; // 호스트보다 오래 산다
    RevokedPushSink    sink;
    PresenceFixture    fixture;
    SW_REQUIRE_TRUE( fixture._presenceA.isEnabled() && fixture._presenceB.isEnabled() );
    PushTopicForwarder forwarderB( fixture._presenceB ); // 호스트보다 먼저 사라져 구독을 놓는다
    forwarderB.subscribe( fixture._serverB._host );
    test::OnlineTestClients     clients( fixture._network );
    const test::OnlineTestClock clock{ kNow };
    const auto                  pollAll = [&fixture, &clients, &clock]()
    {
        for ( int32 round = 0; round < 8; ++round )
        {
            clients.update( clock._clientTime );
            fixture.poll();
        }
    };

    const int32 bobClient = clients.connect( fixture._serverB._port, { &sink } );
    pollAll();
    SW_REQUIRE_TRUE( clients.getClient( bobClient ).isReady() );
    clients.login( bobClient, Block::kBob );
    fixture._presenceB.recordOnline( CacheAccountPresenceTestUtil::makeIdentity( Block::kBob, "Bob" ) );
    pollAll();
    fixture._serverB._host.setBlockList( &blockList );

    SW_EXPECT_TRUE( ( fixture._presenceA.sendRemotePushFrom<RelayTestTable, AccountRevokedPush>( Block::kBlockedSender, Block::kBob, CacheAccountPresenceTestUtil::makeRevoked( "blocked" ) ) ) );
    SW_EXPECT_TRUE( ( fixture._presenceA.sendRemotePushFrom<RelayTestTable, AccountRevokedPush>( Block::kCarol, Block::kBob, CacheAccountPresenceTestUtil::makeRevoked( "unread" ) ) ) );
    pollAll();
    SW_EXPECT_TRUE( sink._listReasonCode.empty() );

    SW_EXPECT_TRUE( ( fixture._presenceA.sendRemotePushFrom<RelayTestTable, AccountRevokedPush>( Block::kDave, Block::kBob, CacheAccountPresenceTestUtil::makeRevoked( "friend" ) ) ) );
    SW_EXPECT_TRUE( ( fixture._presenceA.sendRemotePush<RelayTestTable, AccountRevokedPush>( Block::kBob, CacheAccountPresenceTestUtil::makeRevoked( "system" ) ) ) );
    pollAll();
    SW_EXPECT_EQUAL( 1, sink.countOf( "friend" ) );
    SW_EXPECT_EQUAL( 1, sink.countOf( "system" ) );

    fixture._serverB._host.setBlockList( nullptr );
    SW_EXPECT_TRUE( ( fixture._presenceA.sendRemotePushFrom<RelayTestTable, AccountRevokedPush>( Block::kBlockedSender, Block::kBob, CacheAccountPresenceTestUtil::makeRevoked( "blocked" ) ) ) );
    pollAll();
    SW_EXPECT_EQUAL( 1, sink.countOf( "blocked" ) );
    SW_EXPECT_EQUAL( 0, sink.countOf( "unread" ) );
    SW_EXPECT_EQUAL( size_t( 3 ), sink._listReasonCode.size() );
    SW_EXPECT_EQUAL( uint64( 0 ), CacheAccountPresenceTestUtil::getRelayRejectedCount( fixture._serverB._metricRegistry ) ); // 모두 B 의 빌드로 바뀌었다 — 버린 것은 차단뿐이다
}

SW_TEST_FILE_END()
