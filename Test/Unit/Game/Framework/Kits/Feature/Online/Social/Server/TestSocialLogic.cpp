// SocialLogicTest — 친구 로직(메모리 저장소 + 메모리 캐시 + 프로세스 안 버스): 관계 바꾸기와 양쪽 알림, 이름으로 신청, 이 서버 관계 메모리(차단 조회)와 버스로 다시 읽기,
// 읽는 도중 바뀐 관계, 접속 상태 쓰기 · 연장 · 조회 · 떠날 때 · 친구 역색인을 따른 전달. 규칙 표는 SocialLinkRulesTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialCounts.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialLogic.h"
#include "Game/Framework/Runtime/Online/Bus/Server/LocalServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/Social/Server/SocialTestPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

#include <algorithm>

SW_TEST_FILE_BEGIN( TestSocialLogic )

using namespace sw;

namespace
{
    constexpr AccountID        kAlice = 11;
    constexpr AccountID        kBob   = 12;
    constexpr AccountID        kCarol = 13;
    constexpr AccountID        kGhost = 999999; ///< 이름 색인에 없는 계정(가입한 적 없거나 탈퇴했다)
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr uint64           kServerA = 1;
    constexpr uint64           kServerB = 2;

    /** @brief 이름은 "alice" · "bob" 만 알고, id 는 `kGhost` 만 모르는 이름 인덱스입니다. */
    class FakeNameIndex final : public IAccountNameIndex
    {
    public:
        ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& /*connection*/, string_view displayName, AccountIdentity& outIdentity ) const override
        {
            if ( displayName == "unavailable" )
                return ServiceStoreResult::Unavailable;
            if ( displayName == "alice" )
                outIdentity._accountID = kAlice;
            else if ( displayName == "bob" )
                outIdentity._accountID = kBob;
            else
                return ServiceStoreResult::NotFound;
            return ServiceStoreResult::Ok;
        }
        ServiceStoreResult readIdentity( IServiceStoreConnection& /*connection*/, AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            if ( accountID == kGhost )
                return ServiceStoreResult::NotFound;
            outIdentity._accountID = accountID;
            return ServiceStoreResult::Ok;
        }
    };

    /** @brief 서버 하나입니다. 영속 · 캐시 데이터와 버스 허브는 빌립니다. */
    struct SocialFixture
    {
        MetricRegistry             _metricRegistry;
        ServerBusReadLog           _busReadLog{ _metricRegistry };
        MemoryServiceStore         _store;
        MemoryCacheStore           _cache;
        CacheStoreRouter           _router;
        FakeNameIndex              _nameIndex;
        unique_ptr<LocalServerBus> _transport;
        unique_ptr<ServerBus>      _bus;
        SocialLogic                _service;
        uint64                     _nextTag{ 1 };

        SocialFixture( MemoryServiceDatabase& database, MemoryCacheDatabase& cacheData, LocalServerBusBroker* pBroker, uint64 serverID )
            : _store{ &database }
            , _cache{ &cacheData }
            , _router{}
            , _nameIndex{}
            , _transport{}
            , _bus{}
            , _service{}
        {
            _router.initialize( _cache );
            SocialLogic::Dependencies dependencies;
            dependencies._pStore     = &_store;
            dependencies._pRouter    = &_router;
            dependencies._pNameIndex = &_nameIndex;
            dependencies._linkPolicy = test::SocialTestPolicy::makeLinks();
            if ( pBroker != nullptr )
            {
                _transport = make_unique<LocalServerBus>( pBroker, serverID );
                _bus       = make_unique<ServerBus>( *_transport, _busReadLog );
                _transport->subscribe( SocialLogic::kLinksTopic.getName() );
                _transport->subscribe( SocialLogic::kPresenceTopic.getName() );
                dependencies._pBus = _bus.get();
            }
            _service.initialize( dependencies );
        }

        ~SocialFixture()
        {
            poll();
            _service.shutdown();
            _router.shutdown();
        }

        void pollBus()
        {
            if ( _transport == nullptr )
                return;
            vector<ServerBusMessage> listMessage;
            _transport->pollMessages( listMessage );
            for ( const ServerBusMessage& message : listMessage )
            {
                _service.handleBusMessage( *_bus, message );
            }
        }

        void poll()
        {
            pollBus();
            while ( _store.pollCompletions() + _router.poll() > 0 )
            {
            }
        }

        vector<SocialCompletion> takeAll()
        {
            poll();
            vector<SocialCompletion> listCompletion;
            _service.takeCompletions( listCompletion );
            return listCompletion;
        }

        SocialCompletion take()
        {
            vector<SocialCompletion> listCompletion = takeAll();
            return test::OnlineCompletionTestUtil::takeOnly( listCompletion );
        }

        SocialServiceResult change( SocialLinkOperation operation, AccountID accountID, AccountID otherID )
        {
            _service.changeLink( operation, accountID, otherID, kNow, _nextTag++ );
            return take()._result;
        }

        vector<SocialLink> links( AccountID accountID )
        {
            _service.listLinks( accountID, _nextTag++ );
            return take()._listLink;
        }

        vector<SocialNotification> takeNotifications()
        {
            poll();
            return test::OnlineCompletionTestUtil::takeNotifications<SocialNotification>( _service );
        }

        void befriend( AccountID first, AccountID second )
        {
            SW_EXPECT_TRUE( change( SocialLinkOperation::Request, first, second ) == SocialResult::Ok );
            SW_EXPECT_TRUE( change( SocialLinkOperation::Accept, second, first ) == SocialResult::Ok );
            (void)takeNotifications();
        }

        SocialServiceResult setPresence( AccountID accountID, SocialPresenceStatus status, string_view activity = "", UnixMilliseconds now = kNow )
        {
            _service.setPresence( accountID, status, activity, now, _nextTag++ );
            return take()._result;
        }

        vector<SocialPresence> queryPresence( AccountID accountID )
        {
            _service.queryFriendPresence( accountID, _nextTag++ );
            return take()._listPresence;
        }
    };

    /** @brief 시계 · 데이터와 서버 하나의 묶음입니다. */
    struct SocialWorld
    {
        MemoryServiceDatabase _database;
        test::MemoryCacheData _cache;
        LocalServerBusBroker     _broker;
        SocialFixture         _rig;

        explicit SocialWorld( bool bBus = false )
            : _database{}
            , _cache{}
            , _broker{}
            , _rig{ _database, _cache._database, bBus ? &_broker : nullptr, kServerA }
        {
        }

        /** @brief 표 @p table 에서 계정 @p ownerID 로 시작하는 레코드 하나를 이 빌드가 모르는 형식 머리로 덮습니다. */
        void corruptOwnedRecord( const hashed_string& table, AccountID ownerID )
        {
            vector<ServiceRecord> listRecord;
            SW_EXPECT_TRUE( ServiceStoreTestAccess::listRecords( _database, table, { ServiceKeyUtil::makeHex64( ownerID ), "", 100 }, listRecord ) == ServiceStoreResult::Ok );
            SW_EXPECT_EQUAL( size_t( 1 ), listRecord.size() );
            if ( listRecord.size() != 1 )
                return;
            ServiceTransaction transaction;
            ServiceStoreTestAccess::putBytes( transaction, table, listRecord[0]._key, vector<uint8>{ 9 } );
            SW_EXPECT_TRUE( _database.commit( transaction ) == ServiceStoreResult::Ok );
        }
    };
} // namespace

/** @brief [SocialLogicTest] 신청 · 수락: 양쪽 줄이 맞고 받는 쪽이 알림을 받으며, 수락하면 둘 다 FriendAdded 를 받는다. 자신 · 0 은 Invalid 다 */
SW_TEST_CASE( SocialLogicTest, RequestAndAcceptNotifyBothSides )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kAlice ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kInvalidAccountID ).hasError( OnlineError::kInvalidRequest ) );

    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kBob ) == SocialResult::Ok );
    vector<SocialNotification> listNotification = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._type == SocialNotificationType::FriendRequested );
    SW_EXPECT_EQUAL( kBob, listNotification[0]._recipientID );
    SW_EXPECT_EQUAL( kAlice, listNotification[0]._otherID );

    vector<SocialLink> listAlice = fixture.links( kAlice );
    SW_REQUIRE_EQUAL( size_t( 1 ), listAlice.size() );
    SW_EXPECT_TRUE( listAlice[0]._state == SocialLinkState::Outgoing );
    SW_EXPECT_EQUAL( kNow.count(), listAlice[0]._since.count() );
    vector<SocialLink> listBob = fixture.links( kBob );
    SW_REQUIRE_EQUAL( size_t( 1 ), listBob.size() );
    SW_EXPECT_TRUE( listBob[0]._state == SocialLinkState::Incoming );

    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Accept, kBob, kAlice ) == SocialResult::Ok );
    listNotification = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 2 ), listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._type == SocialNotificationType::FriendAdded );
    SW_EXPECT_TRUE( listNotification[1]._type == SocialNotificationType::FriendAdded );
    SW_EXPECT_TRUE( fixture.links( kAlice )[0]._state == SocialLinkState::Friend );

    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Remove, kAlice, kBob ) == SocialResult::Ok );
    listNotification = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._type == SocialNotificationType::FriendRemoved );
    SW_EXPECT_TRUE( fixture.links( kBob ).empty() );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [SocialLogicTest] 이름으로 신청: 찾으면 그 계정에 신청하고 완료에 계정을 싣는다. 없으면 kNotFound, 자신은 Invalid, 빈 이름은 Invalid, 저장소 실패는 Unavailable 이다 */
SW_TEST_CASE( SocialLogicTest, RequestByName )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    fixture._service.requestFriendByName( kAlice, "bob", kNow, 1 );
    const SocialCompletion found = fixture.take();
    SW_EXPECT_TRUE( found._result == SocialResult::Ok );
    SW_EXPECT_EQUAL( kBob, found._otherID );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.links( kBob ).size() );

    fixture._service.requestFriendByName( kAlice, "nobody", kNow, 2 );
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kNotFound ) );
    fixture._service.requestFriendByName( kAlice, "alice", kNow, 3 );
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kInvalidRequest ) );
    fixture._service.requestFriendByName( kAlice, "", kNow, 4 );
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kInvalidRequest ) );
    fixture._service.requestFriendByName( kAlice, "unavailable", kNow, 5 );
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kUnavailable ) );
}

/** @brief [SocialLogicTest] 없는 계정: id 로 받은 신청 · 차단은 이름 색인에 없는 계정이면 kNotFound 이고 줄을 쓰지 않는다 */
SW_TEST_CASE( SocialLogicTest, OpeningLinkToUnknownAccountIsRefused )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kGhost ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kGhost ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.links( kAlice ).empty() );
    SW_EXPECT_TRUE( fixture.takeNotifications().empty() );
}

/** @brief [SocialLogicTest] 차단 조회: 관계를 바꾸면 이 서버 메모리가 따라가고, 막은 쪽에서만 Blocked 다. 관계를 읽지 않은 계정은 Unknown 이다 */
SW_TEST_CASE( SocialLogicTest, BlockedLookupFollowsChanges )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    (void)fixture.links( kAlice );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::NotBlocked );
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kBob, kAlice ) == AccountBlockState::Unknown ); // 밥의 관계는 이 서버가 읽지 않았다
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Unblock, kAlice, kBob ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::NotBlocked );
}

/**
 * @brief [SocialLogicTest] 저장소의 접촉 판정은 접속과 무관하게 두 방향을 읽는다. 막은 쪽이 누구인지 가르고, 읽지 못하거나 줄이 깨졌으면 허용이 아니라 모름이다
 * @details 변이: 한 방향만 읽으면 둘째나 셋째 단언이, 실패를 막지 않음으로 읽으면 마지막 둘이 진다.
 */
SW_TEST_CASE( SocialLogicTest, StoredContactReadsBothDirections )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    SW_EXPECT_LOG( "SocialLogic.RecordCorrupt" );
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_EXPECT_TRUE( SocialLogic::readContact( world._database, kAlice, kBob ).isAllowed() );
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    SW_EXPECT_TRUE( SocialLogic::readContact( world._database, kAlice, kBob ).getState() == AccountContactState::BlockedBySelf );
    SW_EXPECT_TRUE( SocialLogic::readContact( world._database, kBob, kAlice ).getState() == AccountContactState::BlockedByPeer );

    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectRead );
    SW_EXPECT_TRUE( SocialLogic::readContact( world._database, kAlice, kCarol ).isUnknown() );
    world.corruptOwnedRecord( SocialLogic::getLinkTable().getName(), kAlice );
    SW_EXPECT_TRUE( SocialLogic::readContact( world._database, kBob, kAlice ).isUnknown() );
}

/** @brief [SocialLogicTest] 로그인 직후: 관계를 읽기 전 차단 조회는 Unknown 이고(막지 않음으로 접지 않는다), 로그인 때 건 읽기가 끝나면 친구 기능을 부르지 않아도 Blocked 다 */
SW_TEST_CASE( SocialLogicTest, BlockIsUnknownUntilTheLoginLoadEnds )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    fixture._service.removeAccount( kAlice ); // 떠났다가 다시 로그인한다
    (void)fixture.takeAll();

    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Unknown );
    fixture._service.attachAccount( kAlice );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Unknown ); // 읽는 중
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
}

/** @brief [SocialLogicTest] 다른 서버가 관계를 바꾸면 버스 알림으로 다시 읽는다. 읽는 도중 알림이 와도 끝난 뒤 한 번 더 읽어 새 값이 된다 — 막음이 빠지면 차단이 샌다 */
SW_TEST_CASE( SocialLogicTest, BusChangeReloadsEvenDuringALoad )
{
    SocialWorld    world( true );
    SocialFixture  rigB( world._database, world._cache._database, &world._broker, kServerB );
    SocialFixture& rigA = world._rig;
    (void)rigA.links( kAlice );
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::NotBlocked );

    // A 가 읽기를 맡겨(이미 이전 값을 읽었다) 완료를 기다리는 동안 B 에서 막음을 쓴다
    rigA._service.listLinks( kAlice, 7 );
    SW_EXPECT_TRUE( rigB.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    rigA.pollBus();
    (void)rigA.takeAll();
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
    SW_EXPECT_EQUAL( 0, rigA._service.getPendingCount() );

    SW_EXPECT_TRUE( rigB.change( SocialLinkOperation::Unblock, kAlice, kBob ) == SocialResult::Ok ); // 평소의 길
    rigA.poll();
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::NotBlocked );
}

/**
 * @brief [SocialLogicTest] 관계 하나를 바꾸면 그 상대의 줄만 다시 읽는다. 목록 전체를 다시 읽으면 변경 비용이 관계 수만큼 늘고(친구 신청 p95), 깨진 다른 줄 하나가 새 막음을 메모리에 못 들어오게 한다
 * @details 변이: 바뀐 줄 대신 목록 전체를 읽으면 깨진 밥의 줄에서 읽기가 실패해 캐럴의 막음이 NotBlocked 로 남아 진다.
 */
SW_TEST_CASE( SocialLogicTest, ChangeReadsOnlyTheChangedLink )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
    world.corruptOwnedRecord( SocialLogic::getLinkTable().getName(), kAlice ); // 밥의 줄이다. 읽으면 오류 로그가 남는다

    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kCarol ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kCarol ) == AccountBlockState::Blocked );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked ); // 바꾸지 않은 줄은 그대로다
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Unblock, kAlice, kCarol ) == SocialResult::Ok );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kCarol ) == AccountBlockState::NotBlocked );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
}

/**
 * @brief [SocialLogicTest] 읽는 도중 여러 상대의 관계가 바뀌면 끝난 뒤 그 줄을 모두 읽는다
 * @details 변이: 바뀐 상대를 하나만 기억하면 나머지 막음이 빠지고, 도는 읽기가 끝나기 전에 읽으면 옛 목록이 새 줄을 덮어 진다.
 */
SW_TEST_CASE( SocialLogicTest, EveryLinkChangedDuringALoadIsReadAgain )
{
    constexpr AccountID kDave = 14;
    SocialWorld         world( true );
    SocialFixture       rigB( world._database, world._cache._database, &world._broker, kServerB );
    SocialFixture&      rigA = world._rig;
    SW_REQUIRE_TRUE( rigA.change( SocialLinkOperation::Block, kAlice, kCarol ) == SocialResult::Ok );

    rigA._service.listLinks( kAlice, 7 ); // 캐럴만 막은 값을 이미 읽었다
    SW_EXPECT_TRUE( rigB.change( SocialLinkOperation::Block, kAlice, kDave ) == SocialResult::Ok );
    SW_EXPECT_TRUE( rigB.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    SW_EXPECT_TRUE( rigB.change( SocialLinkOperation::Unblock, kAlice, kCarol ) == SocialResult::Ok );
    rigA.pollBus();
    SW_EXPECT_EQUAL( 1, rigA._service.getPendingCount() ); // 도는 읽기가 끝날 때까지 줄 읽기를 맡기지 않는다
    (void)rigA.takeAll();
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kAlice, kDave ) == AccountBlockState::Blocked );
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kAlice, kCarol ) == AccountBlockState::NotBlocked );
    SW_EXPECT_EQUAL( 0, rigA._service.getPendingCount() );
}

/**
 * @brief [SocialLogicTest] 실패한 전체 읽기는 바뀐 줄 읽기가 도는 동안 차례가 와도 잃지 않는다
 * @details 변이: 도는 읽기가 있을 때 큐에 다시 올리지 않거나 줄 읽기의 성공이 큐에서 빼면 마지막 `update` 가 아무 읽기도 맡기지 않아 진다.
 */
SW_TEST_CASE( SocialLogicTest, ChangedLinkReadKeepsTheFailedLoadRetry )
{
    SocialWorld    world( true );
    SocialFixture  rigB( world._database, world._cache._database, &world._broker, kServerB );
    SocialFixture& rigA = world._rig;
    (void)rigA.links( kAlice );
    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectRead );
    rigA._service.listLinks( kAlice, 9 );
    SW_EXPECT_TRUE( rigA.take()._result.hasError( OnlineError::kUnavailable ) );

    SW_EXPECT_TRUE( rigB.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    rigA.pollBus();
    SW_EXPECT_EQUAL( 1, rigA._service.getPendingCount() ); // 바뀐 줄 읽기
    rigA._service.update( kNow );
    SW_EXPECT_EQUAL( 1, rigA._service.getPendingCount() );
    rigA.poll();
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
    rigA._service.update( kNow + Duration::fromSeconds( 60 ) );
    SW_EXPECT_EQUAL( 1, rigA._service.getPendingCount() ); // 남은 전체 읽기
}

/** @brief [SocialLogicTest] 저장소 실패: 쓰기는 Unavailable 이고 알림이 없다. 읽기 실패는 메모리를 비우지 않는다 */
SW_TEST_CASE( SocialLogicTest, StoreFailures )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    (void)fixture.takeNotifications();

    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kCarol ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.takeNotifications().empty() );

    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectRead );
    fixture._service.listLinks( kAlice, 9 );
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
}

/**
 * @brief [SocialLogicTest] 로그인 때 건 관계 읽기가 실패하면 `update` 가 다시 읽는다 — 차단 조회가 Unknown 에 머물면 채팅 기록 · 귓속말이 계정이 떠날 때까지 막힌다
 * @details 변이: 실패한 계정을 다시 읽기 큐(`_loadRetryQueue`)에 올리지 않거나 `update` 의 다시 읽기를 빼면 마지막 조회가 Unknown 이라 진다. 다시 읽기 간격 안의 두 번째 `update` 는 새 읽기를 맡기지 않는다.
 */
SW_TEST_CASE( SocialLogicTest, FailedLoginLoadIsRetriedByUpdate )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    fixture._service.removeAccount( kAlice ); // 떠났다가 다시 로그인한다
    (void)fixture.takeAll();

    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectRead );
    fixture._service.attachAccount( kAlice );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Unknown ); // 읽기가 실패했다

    fixture._service.update( kNow );
    SW_EXPECT_EQUAL( 1, fixture._service.getPendingCount() );
    fixture._service.update( kNow ); // 읽는 중에는 또 맡기지 않는다
    SW_EXPECT_EQUAL( 1, fixture._service.getPendingCount() );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Blocked );
    fixture._service.update( kNow + Duration::fromSeconds( 60 ) ); // 읽은 뒤에는 다시 읽지 않는다
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/**
 * @brief [SocialLogicTest] 깨진 관계 줄은 "관계 없음" 으로 읽지 않는다. 로그인 읽기가 실패로 남아 차단 조회가 Unknown 이고, `update` 가 다시 읽어도 고칠 때까지 Unknown 이다
 * @details 변이: 읽지 못한 줄을 건너뛰면 읽기가 성공해 막음이 빠진 NotBlocked 가 되어 진다.
 */
SW_TEST_CASE( SocialLogicTest, CorruptLinkKeepsTheBlockUnknown )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    SW_EXPECT_LOG( "SocialLogic.RecordCorrupt" );
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    fixture._service.removeAccount( kAlice ); // 떠났다가 다시 로그인한다
    (void)fixture.takeAll();
    world.corruptOwnedRecord( SocialLogic::getLinkTable().getName(), kAlice );

    fixture._service.attachAccount( kAlice );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Unknown );
    fixture._service.update( kNow );
    SW_EXPECT_EQUAL( 1, fixture._service.getPendingCount() ); // 실패한 읽기라 다시 맡긴다
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.queryBlockLocal( kAlice, kBob ) == AccountBlockState::Unknown );
    fixture._service.listLinks( kAlice, 50 );
    SW_EXPECT_TRUE( fixture.take()._result.hasError( OnlineError::kUnavailable ) );
}

/**
 * @brief [SocialLogicTest] 깨진 개수 레코드는 0 으로 읽지 않는다. 관계 바꾸기가 kUnavailable 이고 저장소에 아무것도 쓰지 않는다
 * @details 변이: 깨진 개수를 0 으로 읽으면 신청이 Ok 가 되고 개수를 1 로 다시 써 상한이 초기화된다.
 */
SW_TEST_CASE( SocialLogicTest, CorruptCountIsNotReadAsZero )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    SW_EXPECT_LOG( "SocialLogic.RecordCorrupt" );
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kBob ) == SocialResult::Ok );
    (void)fixture.takeNotifications();
    world.corruptOwnedRecord( SocialLogic::getCountTable().getName(), kAlice );
    const uint64 contentHash = MemoryServiceDatabaseTestAccess::computeContentHash( world._database );

    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kCarol ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( contentHash, MemoryServiceDatabaseTestAccess::computeContentHash( world._database ) );
    SW_EXPECT_TRUE( fixture.takeNotifications().empty() );
}

/**
 * @brief [SocialLogicTest] 탈퇴 정리: 지운 계정의 깨진 줄은 지우고 역색인도 지운다. 상대의 깨진 개수는 0 으로 읽지 않고 Corrupt 로 멈춰 재시도 대기열에 남는다
 * @details 변이: 깨진 내 줄에서 역색인을 지우지 않으면 막음 역색인이 남고, 상대 개수를 0 으로 읽으면 Ok 가 되어 진다.
 */
SW_TEST_CASE( SocialLogicTest, AccountDeletionWithCorruptRecords )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    SW_EXPECT_LOG( "SocialLogic.RecordCorrupt" );
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Block, kAlice, kBob ) == SocialResult::Ok );
    world.corruptOwnedRecord( SocialLogic::getLinkTable().getName(), kAlice );
    SW_EXPECT_TRUE( SocialLogic::deleteAccount( world._database, kAlice, kNow ) == ServiceStoreResult::Ok );
    vector<ServiceRecord> listBlockedBy;
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( world._database, SocialLogic::getBlockedByTable().getName(),{ "", "", 100 }, listBlockedBy ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listBlockedBy.empty() );

    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Request, kCarol, kBob ) == SocialResult::Ok );
    (void)fixture.takeNotifications();
    world.corruptOwnedRecord( SocialLogic::getCountTable().getName(), kBob );
    SW_EXPECT_TRUE( SocialLogic::deleteAccount( world._database, kCarol, kNow ) == ServiceStoreResult::Corrupt );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.links( kCarol ).size() ); // 아무 줄도 지우지 않았다
}

/** @brief [SocialLogicTest] 접속 상태: 친구에게 알리고, 친구가 아니면 안 알린다. 조회는 이 서버 계정은 메모리, 다른 서버 계정은 캐시에서 읽는다. 틀린 값은 Invalid 다 */
SW_TEST_CASE( SocialLogicTest, PresenceReachesFriends )
{
    SocialWorld    world( true );
    SocialFixture  rigB( world._database, world._cache._database, &world._broker, kServerB );
    SocialFixture& rigA = world._rig;
    rigA.befriend( kAlice, kBob );
    (void)rigA.links( kAlice );
    rigB.poll();
    (void)rigB.links( kBob );
    (void)rigA.takeNotifications();
    (void)rigB.takeNotifications();

    SW_EXPECT_TRUE( rigA.setPresence( kAlice, SocialPresenceStatus::Offline ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( rigA.setPresence( kAlice, SocialPresenceStatus::Online, string( static_cast<size_t>( SocialLimit::kMaxActivitySize ) + 1, 'x' ) ).hasError( OnlineError::kInvalidRequest ) );

    SW_EXPECT_TRUE( rigA.setPresence( kAlice, SocialPresenceStatus::Online, "dungeon" ) == SocialResult::Ok );
    const vector<SocialNotification> listB = rigB.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listB.size() ); // 다른 서버의 친구에게 버스로 간다
    SW_EXPECT_EQUAL( kBob, listB[0]._recipientID );
    SW_EXPECT_TRUE( listB[0]._type == SocialNotificationType::PresenceChanged );
    SW_EXPECT_EQUAL( string( "dungeon" ), listB[0]._presence._activity );

    const vector<SocialPresence> listFromCache = rigB.queryPresence( kBob );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFromCache.size() );
    SW_EXPECT_EQUAL( kAlice, listFromCache[0]._accountID );
    SW_EXPECT_TRUE( listFromCache[0]._status == SocialPresenceStatus::Online );
    SW_EXPECT_EQUAL( string( "dungeon" ), listFromCache[0]._activity );

    SW_EXPECT_TRUE( rigA.setPresence( kBob, SocialPresenceStatus::Online, "same" ) == SocialResult::Ok ); // Bob 이 A 에도 있는 경우 메모리에서 읽는다
    (void)rigA.links( kAlice );
    const vector<SocialPresence> listFromMemory = rigA.queryPresence( kAlice );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFromMemory.size() );
    SW_EXPECT_EQUAL( string( "same" ), listFromMemory[0]._activity );
}

/** @brief [SocialLogicTest] 접속 상태 전달은 친구 역색인을 따른다 — 관계를 다시 읽거나(끊음) 계정이 떠나면 받는 사람에서 빠지고, 다시 오면 돌아온다. 친구가 아닌 계정과 자신은 받지 않는다 */
SW_TEST_CASE( SocialLogicTest, PresenceFanoutFollowsFriendIndex )
{
    constexpr AccountID kDave = 14; // 이 서버에 있지만 친구가 아니다
    SocialWorld         world;
    SocialFixture&      fixture = world._rig;
    fixture.befriend( kAlice, kBob );
    fixture.befriend( kAlice, kCarol );
    (void)fixture.links( kAlice );
    (void)fixture.links( kBob );
    (void)fixture.links( kCarol );
    (void)fixture.links( kDave );
    (void)fixture.takeNotifications();

    const auto collectRecipients = [&fixture]( SocialPresenceStatus status )
    {
        SW_EXPECT_TRUE( fixture.setPresence( kAlice, status ) == SocialResult::Ok );
        vector<AccountID> listRecipient;
        for ( const SocialNotification& notification : fixture.takeNotifications() )
        {
            if ( notification._type == SocialNotificationType::PresenceChanged && notification._otherID == kAlice )
                listRecipient.push_back( notification._recipientID );
        }
        VectorUtil::sort( listRecipient );
        return listRecipient;
    };

    vector<AccountID> listRecipient = collectRecipients( SocialPresenceStatus::Online );
    SW_REQUIRE_EQUAL( size_t( 2 ), listRecipient.size() );
    SW_EXPECT_EQUAL( kBob, listRecipient[0] );
    SW_EXPECT_EQUAL( kCarol, listRecipient[1] );

    SW_EXPECT_TRUE( fixture.change( SocialLinkOperation::Remove, kBob, kAlice ) == SocialResult::Ok ); // 두 사람 모두 다시 읽는다
    (void)fixture.takeNotifications();
    listRecipient = collectRecipients( SocialPresenceStatus::Away );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRecipient.size() );
    SW_EXPECT_EQUAL( kCarol, listRecipient[0] );

    fixture._service.removeAccount( kCarol ); // 접속 상태를 쓰지 않았으니 조용히 떠난다
    SW_EXPECT_TRUE( collectRecipients( SocialPresenceStatus::Busy ).empty() );

    (void)fixture.links( kCarol ); // 다시 접속하면 역색인에 돌아온다
    listRecipient = collectRecipients( SocialPresenceStatus::Online );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRecipient.size() );
    SW_EXPECT_EQUAL( kCarol, listRecipient[0] );

    (void)fixture.links( kCarol ); // 같은 목록을 다시 읽어도 두 번 받지 않는다
    SW_EXPECT_EQUAL( size_t( 1 ), collectRecipients( SocialPresenceStatus::InGame ).size() );
}

/** @brief [SocialLogicTest] 떠나면 친구에게 Offline 을 알리고 캐시 값을 지워 조회가 Offline 이다. 접속 상태를 쓰지 않은 계정은 조용히 떠난다 */
SW_TEST_CASE( SocialLogicTest, LeavingGoesOffline )
{
    SocialWorld    world;
    SocialFixture& fixture = world._rig;
    fixture.befriend( kAlice, kBob );
    (void)fixture.links( kAlice );
    (void)fixture.links( kBob );
    SW_EXPECT_TRUE( fixture.setPresence( kAlice, SocialPresenceStatus::Online ) == SocialResult::Ok );
    (void)fixture.takeNotifications();

    fixture._service.removeAccount( kCarol ); // 모르는 계정
    fixture._service.removeAccount( kAlice );
    const vector<SocialNotification> listNotification = fixture.takeNotifications();
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_TRUE( listNotification[0]._presence._status == SocialPresenceStatus::Offline );

    const vector<SocialPresence> listPresence = fixture.queryPresence( kBob );
    SW_REQUIRE_EQUAL( size_t( 1 ), listPresence.size() );
    SW_EXPECT_TRUE( listPresence[0]._status == SocialPresenceStatus::Offline );

    fixture._service.removeAccount( kBob ); // 쓰지 않았으니 알림이 없다
    SW_EXPECT_TRUE( fixture.takeNotifications().empty() );
}

/** @brief [SocialLogicTest] 접속 상태 값은 시한이 있어 주기마다 연장한다 — 연장이 멈춘(죽은) 서버의 계정은 시한 뒤 Offline 으로 보인다 */
SW_TEST_CASE( SocialLogicTest, PresenceExpiresWithoutRefresh )
{
    SocialWorld    world;
    SocialFixture  other( world._database, world._cache._database, nullptr, kServerB );
    SocialFixture& fixture = world._rig;
    fixture.befriend( kAlice, kBob );
    (void)other.links( kBob );
    constexpr sw::Duration kTTL = sw::Duration::fromMilliseconds( 90000 ); // `SocialLogic.cpp` 의 접속 상태 시한
    SW_EXPECT_TRUE( fixture.setPresence( kAlice, SocialPresenceStatus::Online ) == SocialResult::Ok );

    world._cache._clock.advance( kTTL - sw::Duration::fromMilliseconds( 1000 ) );
    fixture._service.update( kNow + kTTL - sw::Duration::fromMilliseconds( 1000 ) ); // 연장한다
    fixture.poll();
    world._cache._clock.advance( sw::Duration::fromMilliseconds( 2000 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), other.queryPresence( kBob ).size() );
    SW_EXPECT_TRUE( other.queryPresence( kBob )[0]._status == SocialPresenceStatus::Online );

    world._cache._clock.advance( kTTL + sw::Duration::fromMilliseconds( 1 ) ); // 더 연장하지 않는다
    SW_EXPECT_TRUE( other.queryPresence( kBob )[0]._status == SocialPresenceStatus::Offline );
}

/** @brief [SocialLogicTest] 함께 들어온 계정의 접속 상태 연장은 틱마다 상한까지만 쓰고 나머지는 다음 틱에 잇는다. 연장한 계정은 다음 간격까지, 떠난 계정은 아예 쓰지 않는다 */
SW_TEST_CASE( SocialLogicTest, PresenceRefreshIsSpreadOverTicks )
{
    constexpr int32  kAccountCount = 300;
    constexpr int32  kBatch        = 256; // `SocialLogic.cpp` 의 한 틱 연장 상한
    constexpr uint64 kFirstID      = 1000;
    SocialWorld      world;
    SocialFixture&   fixture = world._rig;
    for ( int32 index = 0; index < kAccountCount; ++index )
    {
        SW_REQUIRE_TRUE( fixture.setPresence( kFirstID + static_cast<uint64>( index ), SocialPresenceStatus::Online ) == SocialResult::Ok );
    }
    fixture._service.removeAccount( kFirstID + 299 );
    fixture.poll();

    fixture._service.update( kNow + Duration::fromSeconds( 29 ) ); // 아직 연장 간격 전이다
    SW_EXPECT_EQUAL( 0, fixture._cache.getPendingCount() );
    const UnixMilliseconds due = kNow + Duration::fromSeconds( 30 );
    fixture._service.update( due );
    SW_EXPECT_EQUAL( kBatch, fixture._cache.getPendingCount() );
    fixture.poll();
    fixture._service.update( due );
    SW_EXPECT_EQUAL( kAccountCount - 1 - kBatch, fixture._cache.getPendingCount() );
    fixture.poll();
    fixture._service.update( due );
    SW_EXPECT_EQUAL( 0, fixture._cache.getPendingCount() );
}

/** @brief [SocialLogicTest] 다시 시도할 공통 범주(일시 장애 · 경합)는 요청 층이 기억하지 않아 같은 멱등 키의 관계 바꾸기 재시도가 서비스에 다시 닿고, 끝난 결과는 기억한다 */
SW_TEST_CASE( SocialLogicTest, RetryableReplyReachesTheServiceAgain )
{
    test::ReplyRetentionFixture<SocialProtocol, SocialLinkReply> fixture;
    SocialLinkReply                                              finished;
    finished._result = SocialResult::Ok;
    fixture.expectFailureReachesService( SocialProtocol::Table::getIDOf<SocialRequestFriendMethod>(), OnlineError::kUnavailable, finished );
    fixture.expectFailureReachesService( SocialProtocol::Table::getIDOf<SocialRequestFriendMethod>(), OnlineError::kBusy, finished );
}

/**
 * @brief [SocialLogicTest] 계정 삭제 → 친구 키트의 관계 표에 그 계정의 레코드 0: 친구 · 보낸 신청 · 나를 막은 사람(내 쪽 줄이 없다)까지 지워지고 상대 목록이 비며 개수가 돌아온다(감사 P0-7)
 * @details 변이: 역색인(`social_blocked_by`)을 빼면 나를 막은 사람의 줄이 남아 진다.
 */
SW_TEST_CASE( SocialLogicTest, AccountDeletionErasesLinks )
{
    constexpr AccountID kBlocker = 15;
    SocialWorld         world;
    SocialFixture&      fixture = world._rig;
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kBob ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Accept, kBob, kAlice ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Request, kAlice, kCarol ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( fixture.change( SocialLinkOperation::Block, kBlocker, kAlice ) == SocialResult::Ok );
    (void)fixture.takeNotifications();

    SW_REQUIRE_TRUE( SocialLogic::deleteAccount( world._database, kAlice, kNow ) == ServiceStoreResult::Ok );
    const string aliceHex = ServiceKeyUtil::makeHex64( kAlice );
    for ( const hashed_string* pTable : { &SocialLogic::getLinkTable().getName(), &SocialLogic::getCountTable().getName(), &SocialLogic::getBlockedByTable().getName() } )
    {
        vector<ServiceRecord> listRecord;
        SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( world._database, *pTable,{ "", "", 100 }, listRecord ) == ServiceStoreResult::Ok );
        for ( const ServiceRecord& record : listRecord )
        {
            SW_EXPECT_TRUE( record._key.find( aliceHex ) == string::npos );
        }
    }
    SW_EXPECT_TRUE( fixture.links( kBob ).empty() );
    SW_EXPECT_TRUE( fixture.links( kCarol ).empty() );
    SW_EXPECT_TRUE( fixture.links( kBlocker ).empty() );
    SW_EXPECT_TRUE( SocialLogic::deleteAccount( world._database, kAlice, kNow ) == ServiceStoreResult::Ok ); // 멱등
}

/**
 * @brief [SocialLogicTest] 계정 삭제 뒤 접속해 있는 상대의 메모리 관계도 지운 계정을 놓는다. 이 서버는 다음 틱에 다시 읽고 다른 서버는 버스로 다시 읽는다
 * @details 변이: `update` 가 탈퇴 정리의 상대 목록을 비우지 않거나 버스로 알리지 않으면 서버 B 의 밥은 다음 로그인까지 지운 계정을 막은 채로 남는다.
 */
SW_TEST_CASE( SocialLogicTest, AccountDeletionReloadsOnlineCounterparts )
{
    constexpr AccountID kBlocker = 15;
    SocialWorld         world( true );
    SocialFixture       rigB( world._database, world._cache._database, &world._broker, kServerB );
    SocialFixture&      rigA = world._rig;
    SW_REQUIRE_TRUE( rigA.change( SocialLinkOperation::Block, kBlocker, kAlice ) == SocialResult::Ok );
    SW_REQUIRE_TRUE( rigB.change( SocialLinkOperation::Block, kBob, kAlice ) == SocialResult::Ok );
    (void)rigA.links( kBlocker );
    (void)rigB.links( kBob );
    rigA.poll();
    SW_REQUIRE_TRUE( rigA._service.queryBlockLocal( kBlocker, kAlice ) == AccountBlockState::Blocked );
    SW_REQUIRE_TRUE( rigB._service.queryBlockLocal( kBob, kAlice ) == AccountBlockState::Blocked );

    vector<AccountID> listCounterpart;
    SW_REQUIRE_TRUE( SocialLogic::deleteAccount( world._database, kAlice, kNow, &listCounterpart ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), listCounterpart.size() );
    rigA._service.queueDeletedLinks( kAlice, listCounterpart );
    rigA._service.update( kNow );
    rigA.poll();
    rigB.poll();
    SW_EXPECT_TRUE( rigA._service.queryBlockLocal( kBlocker, kAlice ) == AccountBlockState::NotBlocked );
    SW_EXPECT_TRUE( rigB._service.queryBlockLocal( kBob, kAlice ) == AccountBlockState::NotBlocked );
}

SW_TEST_FILE_END()
