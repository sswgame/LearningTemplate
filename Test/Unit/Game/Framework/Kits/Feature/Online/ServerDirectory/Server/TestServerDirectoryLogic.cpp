// ServerDirectoryLogicTest — 서버 디렉터리 서비스(메모리 저장소 · 캐시): 배정 · 목록, 점검의 막기와 허용 계정, 변경 규칙 · 완료 · 감사 기록, 저장소 실패와 손상 레코드에서 이전 값 지키기,
// 다시 읽기 일정(주기 · 알림 · 쓰기 뒤), 보이는 상태의 바뀜 표시, GM 창구의 결과 변환. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/String/fixed_string.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/Clock.h"
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryProtocol.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Server/ServerDirectoryLogic.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Directory/Server/ServerRegistration.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestServerDirectoryLogic )

using namespace sw;

namespace
{
    /** @struct ServerDirectoryLogicTestAccess @brief `ServerDirectoryLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServerDirectoryLogicTestAccess
    {
        static constexpr const utf8* kApplyMaintenance = "applyMaintenance";
        static constexpr const utf8* kApplyAnnouncement = "applyAnnouncement";

        static void setMaintenance( ServerDirectoryLogic& self, const MaintenanceSpan& window, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag ) { test::ReflectedMethod<void( const MaintenanceSpan&, const ServiceOperator&, string_view, UnixMilliseconds, uint64 )>::call( self, kApplyMaintenance, window, instigator, memo, now, requestTag ); }
        static void postAnnouncement( ServerDirectoryLogic& self, const ServiceAnnouncement& announcement, const ServiceOperator& instigator, UnixMilliseconds now, uint64 requestTag ) { test::ReflectedMethod<void( const ServiceAnnouncement&, const ServiceOperator&, UnixMilliseconds, uint64 )>::call( self, kApplyAnnouncement, announcement, instigator, now, requestTag ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr AccountID        kPlayer   = 22;
    constexpr AccountID        kTester   = 23;
    constexpr uint64           kServerID = 5;
    constexpr AccountID        kGM       = 7;
    constexpr AccountID        kStranger = 8;
    constexpr int32            kMaxAssignSeat = 4; ///< 설정의 배정 한 번 좌석 상한

    constexpr const utf8* kStatusRevisionField = "_statusRevision"; ///< `ServerDirectoryLogic::_statusRevision` 의 `PROPERTY( NoSave )` 칸

    uint64 getStatusRevision( const ServerDirectoryLogic& service )
    {
        return test::ReflectedFieldRead::read<uint64>( service, kStatusRevisionField );
    }

    /** @brief 늘 허락하는 가드입니다(등급 읽기는 Admin 키트의 테스트가 본다). */
    class AllowGuard final : public IServiceWriteGuard
    {
    public:
        ServiceStoreResult validateAllowed( IServiceStoreConnection& /*connection*/ ) const override { return ServiceStoreResult::Ok; }
    };

    /** @brief 운영자가 아닌 계정의 가드입니다(허락할 근거가 없다). */
    class DenyGuard final : public IServiceWriteGuard
    {
    public:
        ServiceStoreResult validateAllowed( IServiceStoreConnection& /*connection*/ ) const override { return ServiceStoreResult::NotFound; }
    };

    ServiceOperator makeGM()
    {
        return ServiceOperator{ kGM, make_shared<const AllowGuard>() };
    }

    ServerDescriptor makeDescriptor( uint64 serverID = kServerID )
    {
        ServerDescriptor descriptor;
        descriptor._serverID     = serverID;
        descriptor._type         = "game";
        descriptor._region       = "kr";
        descriptor._address      = "10.0.0.1";
        descriptor._buildVersion = 7;
        descriptor._capacity     = 100;
        descriptor._port         = 7000;
        descriptor._portCount    = 1;
        return descriptor;
    }

    MaintenanceSpan makeSpan( string_view scope = "game", UnixMilliseconds start = kNow - Duration::fromMilliseconds( 1 ), UnixMilliseconds end = kNow + Duration::fromMilliseconds( 1000 ) )
    {
        MaintenanceSpan window;
        window._scope      = string( scope );
        window._messageKey = "maint.key";
        window._start      = start;
        window._end        = end;
        return window;
    }

    ServiceAnnouncement makeAnnouncement( uint64 announcementID = 1, UnixMilliseconds start = kNow - Duration::fromMilliseconds( 1 ), UnixMilliseconds end = kNow + Duration::fromMilliseconds( 1000 ), int32 priority = 0 )
    {
        ServiceAnnouncement announcement;
        announcement._text           = "notice.key";
        announcement._announcementID = announcementID;
        announcement._start          = start;
        announcement._end            = end;
        announcement._priority       = priority;
        return announcement;
    }

    ServerAssignmentRequest makeAssignment( string_view type = "game", string_view region = "kr" )
    {
        ServerAssignmentRequest request;
        request._type   = string( type );
        request._region = string( region );
        return request;
    }

    struct DirectoryServiceFixture
    {
        ManualClock           _clock;
        MemoryCacheDatabase   _cacheData;
        MemoryCacheStore      _cache;
        CacheStoreRouter      _router;
        MemoryServiceDatabase _database;
        MemoryServiceStore    _store;
        ServerRegistration    _registration;
        ServerDirectoryLogic  _service;

        DirectoryServiceFixture()
            : _clock{ MonotonicMilliseconds{ 0 } }
            , _cacheData{ _clock }
            , _cache{ &_cacheData }
            , _router{}
            , _database{}
            , _store{ &_database }
            , _registration{}
            , _service{}
        {
            _router.initialize( _cache );
            ServerDirectoryLogic::Dependencies dependencies;
            dependencies._pStore  = &_store;
            dependencies._pRouter = &_router;
            ServerDirectoryLogic::Desc settings; // 서버 종류는 키트 설정의 기본값("game") 그대로다
            settings._connectType                    = "game";
            settings._refresh._reloadPeriod          = Duration::fromMilliseconds( 30000 );
            settings._refresh._stale                 = Duration::fromMilliseconds( 15000 );
            settings._refresh._registryRefreshPeriod = Duration::fromMilliseconds( 1 );
            settings._seatReservationTTL             = Duration::fromMilliseconds( 30000 );
            settings._maxAssignSeat                  = kMaxAssignSeat;
            _service.initialize( dependencies, settings );
        }

        ~DirectoryServiceFixture()
        {
            _service.shutdown();
            _registration.shutdown();
            _router.shutdown();
        }

        /** @brief 서비스와 등록을 한 번 돌리고 캐시 · 저장소 답을 끝까지 나눠 줍니다. */
        void update( UnixMilliseconds now )
        {
            _service.update( now );
            if ( _registration.getStatus()._descriptor._serverID != 0 )
                _registration.update( now );
            poll();
        }

        void poll()
        {
            for ( int32 round = 0; round < 8; ++round )
            {
                const int32 routerJob = _router.poll();
                const int32 storeJob  = _store.pollCompletions();
                const bool  bIdle     = routerJob == 0 && storeJob == 0 && _cache.getPendingCount() == 0;
                if ( bIdle )
                    return;
            }
        }

        /** @brief 서버 하나를 올리고 서비스의 서버 목록까지 닿게 합니다. */
        void startServer( ServerState state = ServerState::Open, int32 load = 0 )
        {
            SW_REQUIRE_TRUE( _registration.initialize( &_router, makeDescriptor() ) );
            _registration.setState( state );
            _registration.setLoad( load );
            refreshRegistry();
        }

        void refreshRegistry( UnixMilliseconds now = kNow )
        {
            // 색인 → 기록 두 왕복과 읽기 주기를 지나게 시각을 조금씩 민다
            for ( int64 offset = 0; offset < 4; ++offset )
            {
                update( now + Duration::fromMilliseconds( offset ) );
            }
        }

        /** @brief 지금 시각으로 배정합니다. @p pOutAssignment 가 있으면 배정을 받습니다. */
        ServerDirectoryServiceResult assign( AccountID accountID, const ServerAssignmentRequest& request, ServerAssignment* pOutAssignment = nullptr )
        {
            ServerAssignment                   assignment;
            const ServerDirectoryServiceResult result = _service.assignServer( accountID, request, kNow, assignment );
            if ( pOutAssignment != nullptr )
                *pOutAssignment = assignment;
            return result;
        }

        ServerDirectoryServiceResult finishOne()
        {
            poll();
            vector<ServerDirectoryCompletion> listCompletion;
            _service.takeCompletions( listCompletion );
            SW_EXPECT_EQUAL( size_t( 1 ), listCompletion.size() );
            return listCompletion.empty() ? ServerDirectoryResult::Count : listCompletion.back()._result;
        }

        ServerDirectoryServiceResult setMaintenance( const MaintenanceSpan& window )
        {
            ServerDirectoryLogicTestAccess::setMaintenance( _service, window, makeGM(), "memo", kNow, 1 );
            return finishOne();
        }

        ServerDirectoryServiceResult postAnnouncement( const ServiceAnnouncement& announcement )
        {
            ServerDirectoryLogicTestAccess::postAnnouncement( _service, announcement, makeGM(), kNow, 1 );
            return finishOne();
        }

        /** @brief 다른 서버가 쓴 것처럼 서비스를 거치지 않고 끝이 없는 공지 @p firstID .. @p lastID 를 넣습니다. */
        void writeAnnouncementRange( uint64 firstID, uint64 lastID )
        {
            for ( uint64 announcementID = firstID; announcementID <= lastID; ++announcementID )
            {
                ServiceTransaction transaction;
                transaction.put( ServerDirectoryLogic::getAnnouncementTable(), ServiceKeyUtil::makeHex64( announcementID ), makeAnnouncement( announcementID, kNow - Duration::fromMilliseconds( 1 ), UnixMilliseconds{} ), 0 );
                SW_REQUIRE_TRUE( _database.commit( transaction ) == ServiceStoreResult::Ok );
            }
        }

        /** @brief 다른 서버가 쓴 것처럼 서비스를 거치지 않고 점검을 넣습니다. */
        void writeMaintenanceDirectly( const MaintenanceSpan& window )
        {
            ServiceTransaction transaction;
            transaction.put( ServerDirectoryLogic::getMaintenanceTable(), window._scope, window, 0 );
            SW_REQUIRE_TRUE( _database.commit( transaction ) == ServiceStoreResult::Ok );
        }
    };
} // namespace

/** @brief [ServerDirectoryLogicTest] 배정: 등록된 서버를 고른다. 모르는 종류 · 틀린 지역 이름은 Invalid, 시작 중인 서버뿐이면 NoServer 이다 */
SW_TEST_CASE( ServerDirectoryLogicTest, AssignPicksRegisteredServer )
{
    DirectoryServiceFixture fixture;
    SW_EXPECT_TRUE( fixture.assign( kPlayer, makeAssignment() ) == ServerDirectoryResult::NoServer );
    SW_EXPECT_TRUE( fixture.assign( kPlayer, makeAssignment( "unknown" ) ).hasError( ServerDirectoryProtocol::kUnknownTypeError ) );
    SW_EXPECT_TRUE( fixture.assign( kPlayer, makeAssignment( "game", "KR!" ) ).hasError( ServerDirectoryProtocol::kUnknownTypeError ) );

    fixture.startServer();
    ServerAssignment assignment;
    SW_EXPECT_FALSE( fixture.assign( kPlayer, makeAssignment(), &assignment ).isFailed() );
    SW_EXPECT_TRUE( assignment._result == ServerDirectoryResult::Ok );
    SW_EXPECT_EQUAL( kServerID, assignment._serverID );
    SW_EXPECT_EQUAL( string( "10.0.0.1" ), assignment._address );
    SW_EXPECT_EQUAL( uint16( 7000 ), assignment._port );
}

/**
 * @brief [ServerDirectoryLogicTest] 배정 좌석 수: 설정 상한(`_maxAssignSeat`)까지만 받고, 넘는 수 · 0 이하는 kInvalidRequest 이며 좌석을 예약하지 않는다
 * @details 변이: 와이어 상한(64)만 보아, 한 계정이 64 석씩 예약해 빈 서버를 찬 것처럼 만들던 결함이다.
 */
SW_TEST_CASE( ServerDirectoryLogicTest, AssignRefusesSeatsOverTheConfiguredLimit )
{
    DirectoryServiceFixture fixture;
    fixture.startServer( ServerState::Open, 96 ); // 100 석 가운데 4 석이 남았다
    ServerAssignmentRequest request = makeAssignment();
    request._seatCount              = kMaxAssignSeat + 1;
    SW_EXPECT_TRUE( fixture.assign( kPlayer, request ).hasError( OnlineError::kInvalidRequest ) );
    request._seatCount = 0;
    SW_EXPECT_TRUE( fixture.assign( kPlayer, request ).hasError( OnlineError::kInvalidRequest ) );

    request._seatCount = kMaxAssignSeat; // 거절이 좌석을 예약했다면 남은 4 석이 모자란다
    SW_EXPECT_TRUE( fixture.assign( kPlayer, request ) == ServerDirectoryResult::Ok );
    request._seatCount = 1;
    SW_EXPECT_TRUE( fixture.assign( kPlayer, request ) == ServerDirectoryResult::NoServer ); // 예약이 남은 좌석을 채웠다
}

/** @brief [ServerDirectoryLogicTest] 목록: 찬 비율을 계산하고 오래된 서버는 뺀다. 모르는 종류는 Invalid 이다 */
SW_TEST_CASE( ServerDirectoryLogicTest, ListServersSkipsStale )
{
    DirectoryServiceFixture fixture;
    fixture.startServer( ServerState::Open, 25 );

    vector<ServerListEntry> listEntry;
    SW_EXPECT_TRUE( fixture._service.listServers( "unknown", kNow, listEntry ).hasError( ServerDirectoryProtocol::kUnknownTypeError ) );
    SW_EXPECT_TRUE( fixture._service.listServers( "game", kNow, listEntry ) == ServerDirectoryResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( uint8( 25 ), listEntry[0]._fillPercent );
    SW_EXPECT_EQUAL( string( "kr" ), listEntry[0]._region );

    listEntry.clear();
    SW_EXPECT_TRUE( fixture._service.listServers( "game", kNow + Duration::fromMilliseconds( 60000 ), listEntry ) == ServerDirectoryResult::Ok );
    SW_EXPECT_TRUE( listEntry.empty() );
}

/** @brief [ServerDirectoryLogicTest] 점검: 쓰기 뒤 다시 읽어 막는다. 끝 시각과 안내 키를 주고, 범위 밖 종류와 기간 밖은 막지 않으며, 지우면 풀린다 */
SW_TEST_CASE( ServerDirectoryLogicTest, MaintenanceBlocksAssignment )
{
    DirectoryServiceFixture fixture;
    fixture.startServer();
    const UnixMilliseconds now{ kNow };

    SW_REQUIRE_TRUE( fixture.setMaintenance( makeSpan() ) == ServerDirectoryResult::Ok );
    SW_EXPECT_TRUE( fixture.assign( kPlayer, makeAssignment() ) == ServerDirectoryResult::Ok ); // 아직 다시 읽기 전이다
    fixture.update( kNow );

    ServerAssignment blocked;
    SW_EXPECT_FALSE( fixture.assign( kPlayer, makeAssignment(), &blocked ).isFailed() );
    SW_EXPECT_TRUE( blocked._result == ServerDirectoryResult::Maintenance );
    SW_EXPECT_EQUAL( ( kNow + Duration::fromMilliseconds( 1000 ) ).count(), blocked._maintenanceEnd.count() );
    SW_EXPECT_EQUAL( string( "maint.key" ), blocked._messageKey );

    MaintenanceSpan window;
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now, &window ) );
    SW_EXPECT_EQUAL( string( "game" ), window._scope );
    SW_EXPECT_FALSE( fixture._service.isBlockedByMaintenance( "chat", kPlayer, now ) );
    SW_EXPECT_FALSE( fixture._service.isBlockedByMaintenance( "game", kPlayer, kNow + Duration::fromMilliseconds( 1000 ) ) );

    fixture._service.clearMaintenance( "game", makeGM(), "memo", now, 2 );
    SW_REQUIRE_TRUE( fixture.finishOne() == ServerDirectoryResult::Ok );
    fixture.update( kNow );
    SW_EXPECT_FALSE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
}

/** @brief [ServerDirectoryLogicTest] 허용 계정: 점검 중에도 배정받고, 점검 상태의 서버도 후보다. 다른 계정은 막히며 상태에 허용 목록이 보이지 않는 것은 형식이 보장한다 */
SW_TEST_CASE( ServerDirectoryLogicTest, AllowedAccountPassesMaintenance )
{
    DirectoryServiceFixture fixture;
    fixture.startServer( ServerState::Maintenance );
    SW_EXPECT_TRUE( fixture.assign( kTester, makeAssignment() ) == ServerDirectoryResult::NoServer ); // 점검이 걸리지 않았으면 점검 서버는 후보가 아니다

    MaintenanceSpan window = makeSpan( MaintenanceSpan::kScopeAll );
    window._listAllowedAccount.push_back( kTester );
    SW_REQUIRE_TRUE( fixture.setMaintenance( window ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );

    SW_EXPECT_TRUE( fixture.assign( kTester, makeAssignment() ) == ServerDirectoryResult::Ok );
    SW_EXPECT_TRUE( fixture.assign( kPlayer, makeAssignment() ) == ServerDirectoryResult::Maintenance );
}

/** @brief [ServerDirectoryLogicTest] 변경 규칙: 틀린 범위 · 뒤집힌 기간 · 빈 공지 · id 0 · 너무 큰 값은 Invalid 이고 저장소가 그대로다 */
SW_TEST_CASE( ServerDirectoryLogicTest, InvalidChangesTouchNothing )
{
    DirectoryServiceFixture fixture;
    const uint64            hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );

    SW_EXPECT_TRUE( fixture.setMaintenance( makeSpan( "Bad.Scope" ) ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.setMaintenance( makeSpan( "game", UnixMilliseconds{ 10 }, UnixMilliseconds{ 10 } ) ).hasError( OnlineError::kInvalidRequest ) );
    MaintenanceSpan tooMany = makeSpan();
    tooMany._listAllowedAccount.assign( static_cast<size_t>( ServerDirectoryLimit::kMaxAllowedAccountCount ) + 1, kPlayer );
    SW_EXPECT_TRUE( fixture.setMaintenance( tooMany ).hasError( OnlineError::kInvalidRequest ) );
    fixture._service.clearMaintenance( "Bad.Scope", makeGM(), "memo", kNow, 1 );
    SW_EXPECT_TRUE( fixture.finishOne().hasError( OnlineError::kInvalidRequest ) );

    SW_EXPECT_TRUE( fixture.postAnnouncement( makeAnnouncement( 0 ) ).hasError( OnlineError::kInvalidRequest ) );
    ServiceAnnouncement emptyText = makeAnnouncement();
    emptyText._text.clear();
    SW_EXPECT_TRUE( fixture.postAnnouncement( emptyText ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.postAnnouncement( makeAnnouncement( 1, UnixMilliseconds{ 10 }, UnixMilliseconds{ 5 } ) ).hasError( OnlineError::kInvalidRequest ) );

    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );
}

/** @brief [ServerDirectoryLogicTest] 없는 것을 지우면 NotFound 이고, 있는 공지를 지우면 Ok 이며 쓴 변경마다 감사 기록이 남는다 */
SW_TEST_CASE( ServerDirectoryLogicTest, RemoveAndAudit )
{
    DirectoryServiceFixture fixture;
    fixture._service.removeAnnouncement( 9, makeGM(), kNow, 1 );
    SW_EXPECT_TRUE( fixture.finishOne().hasError( OnlineError::kNotFound ) );
    fixture._service.clearMaintenance( "game", makeGM(), "memo", kNow, 2 );
    SW_EXPECT_TRUE( fixture.finishOne().hasError( OnlineError::kNotFound ) );

    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 9 ) ) == ServerDirectoryResult::Ok );
    fixture._service.removeAnnouncement( 9, makeGM(), kNow, 3 );
    SW_EXPECT_TRUE( fixture.finishOne() == ServerDirectoryResult::Ok );

    vector<ServiceAuditEntry> listEntry;
    string                    nextCursor;
    SW_REQUIRE_TRUE( ServiceAuditLog::listEntries( fixture._database, "sd/", "", 10, listEntry, nextCursor ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t( 2 ), listEntry.size() ); // 찾지 못한 지우기는 기록하지 않는다
}

/** @brief [ServerDirectoryLogicTest] 운영자 권한: 가드가 거절하거나 없는 변경은 Forbidden 이고 표를 건드리지 않으며 거절 감사 줄(`<동작>.denied`)을 남긴다. 운영자는 통과한다 */
SW_TEST_CASE( ServerDirectoryLogicTest, OperatorGuardRefusesNonOperators )
{
    SW_EXPECT_LOG( "ServiceAuditLog.WriteWithoutGuard" ); // 권한 확인 없는 운영자 쓰기는 감사 기록이 거절하며 오류로 남긴다
    SW_EXPECT_LOG( "ServiceAuditedWriteQueue.UntrackedRequestFailed" );
    DirectoryServiceFixture fixture;
    const UnixMilliseconds  now{ kNow };
    const ServiceOperator   stranger{ kStranger, make_shared<const DenyGuard>() };
    const ServiceOperator   withoutGuard{ kStranger, nullptr };

    ServerDirectoryLogicTestAccess::setMaintenance( fixture._service, makeSpan(), stranger, "memo", now, 1 );
    SW_EXPECT_TRUE( fixture.finishOne().hasError( OnlineError::kForbidden ) );
    ServerDirectoryLogicTestAccess::postAnnouncement( fixture._service, makeAnnouncement( 4 ), withoutGuard, now, 2 );
    SW_EXPECT_TRUE( fixture.finishOne().hasError( OnlineError::kForbidden ) );

    IServerDirectoryControl& control = fixture._service;
    control.clearMaintenance( "game", stranger, "memo", now, 3 );
    control.removeAnnouncement( 4, stranger, now, 4 );
    control.removeAnnouncement( 5, stranger, now, ServiceControlCompletion::kUntrackedRequest ); // 답할 호출이 없으니 완료로 나오지 않는다
    fixture.poll();
    vector<ServiceControlCompletion> listCompletion;
    control.pollControlCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCompletion.size() );
    for ( const ServiceControlCompletion& completion : listCompletion )
    {
        SW_EXPECT_EQUAL( OnlineError::kForbidden, completion._errorCode );
    }

    ServiceRecord record;
    SW_EXPECT_TRUE( fixture._database.readRecord( ServerDirectoryLogic::getMaintenanceTable(), "game", record ) == ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( fixture._database.readRecord( ServerDirectoryLogic::getAnnouncementTable(), ServiceKeyUtil::makeHex64( 4 ), record ) == ServiceStoreResult::NotFound );

    vector<ServiceAuditEntry> listEntry;
    string                    nextCursor;
    SW_REQUIRE_TRUE( ServiceAuditLog::listEntries( fixture._database, "sd/", "", 10, listEntry, nextCursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 5 ), listEntry.size() );
    const auto countAction = [&listEntry]( string_view action )
    {
        int32 count = 0;
        for ( const ServiceAuditEntry& entry : listEntry )
        {
            if ( entry._action == action )
                ++count;
        }
        return count;
    };
    SW_EXPECT_EQUAL( 1, countAction( "sd.maintenance.set.denied" ) );
    SW_EXPECT_EQUAL( 1, countAction( "sd.notice.post.denied" ) );
    SW_EXPECT_EQUAL( 1, countAction( "sd.maintenance.clear.denied" ) );
    SW_EXPECT_EQUAL( 2, countAction( "sd.notice.remove.denied" ) );
    for ( const ServiceAuditEntry& entry : listEntry )
    {
        SW_EXPECT_EQUAL( ServiceAuditLog::makeOperatorInstigator( kStranger ), entry._instigator );
    }

    // 운영자는 통과하고 효과 줄이 남는다
    SW_REQUIRE_TRUE( fixture.setMaintenance( makeSpan() ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
    listEntry.clear();
    SW_REQUIRE_TRUE( ServiceAuditLog::listEntries( fixture._database, "sd/", "", 10, listEntry, nextCursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 6 ), listEntry.size() ); // 거절 다섯에 이 쓰기 하나
    SW_EXPECT_EQUAL( 1, countAction( "sd.maintenance.set" ) );
}

/** @brief [ServerDirectoryLogicTest] 저장소 실패: 쓰기 실패는 Unavailable 이고 다시 읽지 않는다. 읽기 실패는 있던 값을 둔다 */
SW_TEST_CASE( ServerDirectoryLogicTest, StoreFailuresKeepPreviousState )
{
    DirectoryServiceFixture fixture;
    const UnixMilliseconds  now{ kNow };
    SW_REQUIRE_TRUE( fixture.setMaintenance( makeSpan() ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );
    SW_REQUIRE_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.setMaintenance( makeSpan( "chat" ) ).hasError( OnlineError::kUnavailable ) );
    fixture.update( kNow );
    SW_EXPECT_FALSE( fixture._service.isBlockedByMaintenance( "chat", kPlayer, now ) );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectRead );
    fixture._service.notifyChanged();
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [ServerDirectoryLogicTest] 손상 레코드: 규칙을 어긴 레코드가 있으면 그 읽기 전체를 버리고 있던 값을 지킨다 */
SW_TEST_CASE( ServerDirectoryLogicTest, BadRecordKeepsPreviousState )
{
    SW_EXPECT_LOG( "ServiceRecordReader.RecordBreaksWriteRules" );
    DirectoryServiceFixture fixture;
    const UnixMilliseconds  now{ kNow };
    SW_REQUIRE_TRUE( fixture.setMaintenance( makeSpan() ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );

    fixture.writeMaintenanceDirectly( makeSpan( "chat", UnixMilliseconds{ 10 }, UnixMilliseconds{ 5 } ) ); // 기간이 뒤집혔다
    fixture._service.notifyChanged();
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
    SW_EXPECT_FALSE( fixture._service.isBlockedByMaintenance( "chat", kPlayer, now ) );
}

/** @brief [ServerDirectoryLogicTest] 공지 표가 상한(128)에 닿으면 새 공지 게시를 거절하고, 여러 서버가 함께 게시해 조금 넘친 표는 그대로 읽는다. 읽기 상한(256)까지 넘쳐도 점검은 반영한다 — 공지가 점검 · 기동을 막지 않는다 */
SW_TEST_CASE( ServerDirectoryLogicTest, AnnouncementOverflowDoesNotBlockMaintenance )
{
    SW_EXPECT_LOG( "ServiceRecordReader.TableTooLarge" );
    DirectoryServiceFixture fixture;
    const UnixMilliseconds  now{ kNow };
    fixture.writeAnnouncementRange( 1, 128 );
    fixture._service.notifyChanged();
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture.postAnnouncement( makeAnnouncement( 500 ) ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.postAnnouncement( makeAnnouncement( 7 ) ) == ServerDirectoryResult::Ok ); // 있는 공지를 고치는 것은 받는다

    fixture.writeAnnouncementRange( 129, 129 ); // 다른 서버가 같은 순간에 게시했다
    fixture._service.notifyChanged();
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture.postAnnouncement( makeAnnouncement( 129 ) ) == ServerDirectoryResult::Ok ); // 읽지 못했으면 새 공지로 보고 거절한다

    fixture.writeAnnouncementRange( 130, 257 );
    fixture.writeMaintenanceDirectly( makeSpan() );
    fixture._service.notifyChanged();
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
}

/**
 * @brief [ServerDirectoryLogicTest] 게임 포트의 점검 정책: 배정을 거치지 않고 게임 서버에 바로 붙는 연결도 이 서버 종류(또는 all)의 점검 중에는 허용 계정만 받는다.
 *        점검 표를 읽기 전에는 모두 거절하고, 다른 종류의 점검과 기간 밖은 막지 않는다
 */
SW_TEST_CASE( ServerDirectoryLogicTest, MaintenanceRejectsDirectGameConnects )
{
    DirectoryServiceFixture  fixture;
    const IConnectAdmission& admission = fixture._service.getConnectAdmission();
    SW_EXPECT_FALSE( admission.isAccepted( kPlayer ) ); // 아직 점검 표를 읽지 않았다
    fixture.update( kNow );
    SW_EXPECT_TRUE( admission.isAccepted( kPlayer ) );

    fixture.writeMaintenanceDirectly( makeSpan( "chat" ) );
    fixture._service.notifyChanged();
    fixture.update( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( admission.isAccepted( kPlayer ) ); // 다른 종류의 점검이다

    MaintenanceSpan window = makeSpan( "game" );
    window._listAllowedAccount.push_back( kTester );
    fixture.writeMaintenanceDirectly( window );
    fixture._service.notifyChanged();
    fixture.update( kNow + Duration::fromMilliseconds( 2 ) );
    SW_EXPECT_FALSE( admission.isAccepted( kPlayer ) );
    SW_EXPECT_TRUE( admission.isAccepted( kTester ) );

    fixture.update( kNow + Duration::fromMilliseconds( 1000 ) ); // 점검 끝 시각부터 열린다(다시 읽지 않아도)
    SW_EXPECT_TRUE( admission.isAccepted( kPlayer ) );

    fixture.writeMaintenanceDirectly( makeSpan( MaintenanceSpan::kScopeAll, kNow + Duration::fromMilliseconds( 1000 ), kNow + Duration::fromMilliseconds( 5000 ) ) );
    fixture._service.notifyChanged();
    fixture.update( kNow + Duration::fromMilliseconds( 1001 ) );
    SW_EXPECT_FALSE( admission.isAccepted( kPlayer ) );
    SW_EXPECT_FALSE( admission.isAccepted( kTester ) ); // 허용 목록은 창마다다
}

/**
 * @brief [ServerDirectoryLogicTest] 기동 순서: 키트 `start` 의 `loadNow` 가 끝나면 첫 틱 전에도 게임 포트의 점검 정책이 표를 안다(거절 창이 없다). 표를 못 읽으면 false 라 키트가 기동을 멈춘다
 * @details 변이: 점검 표를 첫 틱의 다시 읽기에서야 읽어, 그 사이 게임 포트가 모든 접속을 거절하던 창이다.
 */
SW_TEST_CASE( ServerDirectoryLogicTest, LoadNowReadsMaintenanceBeforeTheGamePortAsks )
{
    {
        DirectoryServiceFixture fixture;
        MaintenanceSpan         window = makeSpan( "game" );
        window._listAllowedAccount.push_back( kTester );
        fixture.writeMaintenanceDirectly( window );
        SW_REQUIRE_TRUE( fixture._service.loadNow( kNow, Deadline::after( ClockReference::realTime(), Duration::fromMilliseconds( 10000 ) ) ) );
        const IConnectAdmission& admission = fixture._service.getConnectAdmission();
        SW_EXPECT_FALSE( admission.isAccepted( kPlayer ) );
        SW_EXPECT_TRUE( admission.isAccepted( kTester ) );
    }
    DirectoryServiceFixture failing;
    MemoryServiceDatabaseTestAccess::armFault( failing._database, ServiceStoreFault::RejectRead );
    SW_EXPECT_FALSE( failing._service.loadNow( kNow, Deadline::after( ClockReference::realTime(), Duration::fromMilliseconds( 10000 ) ) ) );
    SW_EXPECT_FALSE( failing._service.getConnectAdmission().isAccepted( kPlayer ) );
}

/** @brief [ServerDirectoryLogicTest] 다시 읽기: 다른 서버의 변경은 알림이나 주기로 들어온다 */
SW_TEST_CASE( ServerDirectoryLogicTest, ReloadOnNotifyAndPeriod )
{
    DirectoryServiceFixture fixture;
    const UnixMilliseconds  now{ kNow };
    fixture.update( kNow );

    fixture.writeMaintenanceDirectly( makeSpan( "game" ) );
    fixture.update( kNow + Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_FALSE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
    fixture._service.notifyChanged();
    fixture.update( kNow + Duration::fromMilliseconds( 2 ) );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );

    fixture.writeMaintenanceDirectly( makeSpan( "chat" ) );
    fixture.update( kNow + Duration::fromMilliseconds( 3 ) );
    SW_EXPECT_FALSE( fixture._service.isBlockedByMaintenance( "chat", kPlayer, now ) );
    fixture.update( kNow + Duration::fromMilliseconds( 2 + 30000 ) );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "chat", kPlayer, now ) );
}

/** @brief [ServerDirectoryLogicTest] 상태: 기간 안의 것만 우선순위 순서로 보인다 */
SW_TEST_CASE( ServerDirectoryLogicTest, StatusShowsActiveByPriority )
{
    DirectoryServiceFixture fixture;
    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 1, kNow - Duration::fromMilliseconds( 1 ), UnixMilliseconds{}, 1 ) ) == ServerDirectoryResult::Ok );
    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 2, kNow - Duration::fromMilliseconds( 1 ), UnixMilliseconds{}, 9 ) ) == ServerDirectoryResult::Ok );
    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 3, kNow + Duration::fromMilliseconds( 500 ), UnixMilliseconds{}, 99 ) ) == ServerDirectoryResult::Ok ); // 아직 시작 전이다
    SW_REQUIRE_TRUE( fixture.setMaintenance( makeSpan() ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );

    const ServerDirectoryStatus status = fixture._service.makeStatus( kNow );
    SW_REQUIRE_EQUAL( size_t( 2 ), status._listAnnouncement.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), status._listAnnouncement[0]._announcementID );
    SW_EXPECT_EQUAL( uint64( 1 ), status._listAnnouncement[1]._announcementID );
    SW_REQUIRE_EQUAL( size_t( 1 ), status._listMaintenance.size() );
    SW_EXPECT_EQUAL( string( "game" ), status._listMaintenance[0]._scope );
}

/** @brief [ServerDirectoryLogicTest] 바뀜 표시: 처음 읽은 빈 상태는 알리지 않고, 변경과 기간 경계에서 한 번씩 켜지며 읽으면 꺼진다 */
SW_TEST_CASE( ServerDirectoryLogicTest, StatusChangeMarksOnVisibleChange )
{
    DirectoryServiceFixture fixture;
    fixture.update( kNow );
    SW_EXPECT_FALSE( fixture._service.takeStatusChange() );

    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 1, kNow + Duration::fromMilliseconds( 100 ), kNow + Duration::fromMilliseconds( 200 ) ) ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );
    SW_EXPECT_FALSE( fixture._service.takeStatusChange() ); // 아직 기간 전이라 보이지 않는다

    fixture.update( kNow + Duration::fromMilliseconds( 100 ) );
    SW_EXPECT_TRUE( fixture._service.takeStatusChange() );
    SW_EXPECT_FALSE( fixture._service.takeStatusChange() );
    const uint64 revision = getStatusRevision( fixture._service );

    fixture.update( kNow + Duration::fromMilliseconds( 200 ) );
    SW_EXPECT_TRUE( fixture._service.takeStatusChange() );
    SW_EXPECT_EQUAL( revision + 1, getStatusRevision( fixture._service ) );
}

/** @brief [ServerDirectoryLogicTest] 바뀜 표시: 클라이언트가 받는 칸이면 시각이나 문구 방식만 바뀌어도 알린다 */
SW_TEST_CASE( ServerDirectoryLogicTest, StatusChangeCoversEveryVisibleField )
{
    DirectoryServiceFixture fixture;
    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 1, kNow - Duration::fromMilliseconds( 1 ), kNow + Duration::fromMilliseconds( 1000 ) ) ) == ServerDirectoryResult::Ok );
    SW_REQUIRE_TRUE( fixture.setMaintenance( makeSpan() ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.takeStatusChange() );

    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 1, kNow - Duration::fromMilliseconds( 1 ), kNow + Duration::fromMilliseconds( 2000 ) ) ) == ServerDirectoryResult::Ok ); // 끝 시각만 늘렸다
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.takeStatusChange() );

    SW_REQUIRE_TRUE( fixture.postAnnouncement( makeAnnouncement( 1, kNow - Duration::fromMilliseconds( 2 ), kNow + Duration::fromMilliseconds( 2000 ) ) ) == ServerDirectoryResult::Ok ); // 시작 시각만 바꿨다
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.takeStatusChange() );

    ServiceAnnouncement literal = makeAnnouncement( 1, kNow - Duration::fromMilliseconds( 2 ), kNow + Duration::fromMilliseconds( 2000 ) );
    literal._bLiteralText       = SW_TRUE;
    SW_REQUIRE_TRUE( fixture.postAnnouncement( literal ) == ServerDirectoryResult::Ok );
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.takeStatusChange() );

    SW_REQUIRE_TRUE( fixture.setMaintenance( makeSpan( "game", kNow - Duration::fromMilliseconds( 2 ) ) ) == ServerDirectoryResult::Ok ); // 점검 시작 시각만 바꿨다
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.takeStatusChange() );
}

/** @brief [ServerDirectoryLogicTest] GM 창구: 변경 값이 그대로 저장되고 결과가 창구의 형식으로 바뀐다 */
SW_TEST_CASE( ServerDirectoryLogicTest, ControlInterfaceMapsResults )
{
    DirectoryServiceFixture  fixture;
    IServerDirectoryControl& control = fixture._service;
    const UnixMilliseconds   now{ kNow };

    ServerDirectoryMaintenanceChange maintenance;
    maintenance._scope      = "game";
    maintenance._messageKey = "maint.key";
    maintenance._start      = kNow - Duration::fromMilliseconds( 1 );
    control.setMaintenance( maintenance, makeGM(), "memo", now, 11 );
    ServerDirectoryMaintenanceChange badScope;
    badScope._scope = "Bad.Scope";
    control.setMaintenance( badScope, makeGM(), "memo", now, 12 );
    control.removeAnnouncement( 77, makeGM(), now, 13 );
    ServerDirectoryAnnouncementChange announcement;
    announcement._text           = "literal";
    announcement._announcementID = 3;
    announcement._start          = kNow - Duration::fromMilliseconds( 1 );
    announcement._priority       = 2;
    announcement._bLiteralText   = SW_TRUE;
    control.postAnnouncement( announcement, makeGM(), now, 14 );
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    control.clearMaintenance( "game", makeGM(), "memo", now, 15 );
    fixture.poll();

    vector<ServiceControlCompletion> listCompletion;
    control.pollControlCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 5 ), listCompletion.size() );
    const auto getErrorOf = [&listCompletion]( uint64 requestTag ) -> uint16
    {
        for ( const ServiceControlCompletion& completion : listCompletion )
        {
            if ( completion._requestTag == requestTag )
                return completion._errorCode;
        }
        return OnlineError::kInternal; // 완료가 없으면 어느 기대와도 맞지 않는 값이다
    };
    SW_EXPECT_EQUAL( OnlineError::kOk, getErrorOf( 11 ) );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, getErrorOf( 12 ) );
    SW_EXPECT_EQUAL( OnlineError::kNotFound, getErrorOf( 13 ) );
    SW_EXPECT_EQUAL( OnlineError::kOk, getErrorOf( 14 ) );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, getErrorOf( 15 ) );

    fixture.update( kNow );
    const ServerDirectoryStatus status = fixture._service.makeStatus( now );
    SW_REQUIRE_EQUAL( size_t( 1 ), status._listAnnouncement.size() );
    SW_EXPECT_EQUAL( string( "literal" ), status._listAnnouncement[0]._text );
    SW_EXPECT_EQUAL( 2, status._listAnnouncement[0]._priority );
    SW_EXPECT_EQUAL( SW_TRUE, status._listAnnouncement[0]._bLiteralText );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
}

/** @brief [ServerDirectoryLogicTest] 점검 표는 첫 쪽(64 행) 뒤까지 다 읽는다 — 앞 범위의 점검이 많아도 뒤 범위(game)의 점검이 빠져 열리지 않는다(감사 O-18) */
SW_TEST_CASE( ServerDirectoryLogicTest, MaintenanceBeyondTheFirstPageStillBlocks )
{
    DirectoryServiceFixture fixture;
    const UnixMilliseconds  now{ kNow };
    for ( int32 index = 0; index < 70; ++index )
    {
        fixed_string<constant::buffer::kMax16> scope;
        formatstring( scope, "aa%#", 100 + index );
        fixture.writeMaintenanceDirectly( makeSpan( scope.view() ) ); // 키 순서로 game 앞에 온다
    }
    fixture.writeMaintenanceDirectly( makeSpan( "game" ) );
    fixture._service.notifyChanged();
    fixture.update( kNow );
    SW_EXPECT_TRUE( fixture._service.isBlockedByMaintenance( "game", kPlayer, now ) );
}

SW_TEST_FILE_END()
