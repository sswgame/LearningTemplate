#include "pch.h"

#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServerDirectoryReader.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Directory/Server/ServerRegistration.h"
#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouterTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestServerDirectory )
using namespace sw;

namespace
{
    /** @struct ServerRegistrationTestAccess @brief `ServerRegistration` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServerRegistrationTestAccess
    {
        static constexpr const utf8* kTryMakeValue = "tryMakeValue";

        static bool tryMakeValue( const ServerStatus& status, CacheValue& outValue ) { return test::ReflectedMethod<bool( const ServerStatus&, CacheValue& )>::callStatic<ServerRegistration>( kTryMakeValue, status, outValue ); }
    };

    /** @struct ServerSelectionQueryTestAccess @brief `ServerDirectoryReader::SelectionQuery` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServerSelectionQueryTestAccess
    {
        static constexpr const utf8* kIsCandidate = "isCandidate";

        static bool isCandidate( const ServerStatus& status, const ServerDirectoryReader::SelectionQuery& query, UnixMilliseconds now ) { return test::ReflectedMethod<bool( const ServerStatus&, const ServerDirectoryReader::SelectionQuery&, UnixMilliseconds )>::callStatic<ServerDirectoryReader::SelectionQuery>( kIsCandidate, status, query, now ); }
    };
} // namespace

// ServerDirectoryTest — 서버 디렉터리의 기반: 기록의 키 · 이름 규칙 · 와이어 형식(판 · 포트 수 · 상태 거절), 포트 샤딩, 접속 분배(후보 조건 · 지역 우선 ·
// 찬 비율 · 서버 id 동률), 등록의 하트비트 · 즉시 쓰기, 읽는 쪽의 스냅숏 · 고른 인원 더하기 · 죽은 멤버 정리. 캐시는 메모리 구현이다(nogpu).

namespace
{
    constexpr sw::UnixMilliseconds kNow{ 1700000000000ll };
    constexpr sw::Duration         kSeatReservation = sw::Duration::fromMilliseconds( 30000 ); ///< 서버 사이 좌석 예약 창(서버 설정 값)
    constexpr sw::Duration         kRefreshPeriod   = sw::Duration::fromMilliseconds( 2000 );

    sw::ServerStatus makeStatus( uint64 serverID, sw::string_view region, int32 load, int32 capacity )
    {
        sw::ServerStatus status;
        status._descriptor._serverID     = serverID;
        status._descriptor._type         = "game";
        status._descriptor._region       = sw::string( region );
        status._descriptor._address      = "10.0.0.1";
        status._descriptor._buildVersion = 7;
        status._descriptor._capacity     = capacity;
        status._descriptor._port         = 7000;
        status._descriptor._portCount    = 4;
        status._heartbeat                = kNow;
        status._load                     = load;
        status._state                    = sw::ServerState::Open;
        return status;
    }

    sw::ServerDirectoryReader::SelectionQuery makeQuery( sw::string_view region )
    {
        sw::ServerDirectoryReader::SelectionQuery query;
        query._type   = "game";
        query._region = sw::string( region );
        return query;
    }

    constexpr const utf8* kRefreshCountField = "_refreshCount";     ///< `ServerDirectoryReader` 의 `PROPERTY( NoSave )` 칸
    constexpr const utf8* kOutstandingField  = "_outstandingCount"; ///< 같은 형식의 `PROPERTY( NoSave )` 칸

    /** @brief 읽는 중(답을 기다리는 요청이 있음)이면 true 입니다. */
    bool isRefreshing( const sw::ServerDirectoryReader& reader ) { return sw::test::ReflectedFieldRead::read<int32>( reader, kOutstandingField ) > 0; }
    uint64 getRefreshCount( const sw::ServerDirectoryReader& reader ) { return sw::test::ReflectedFieldRead::readReference<sw::DevCounter>( reader, kRefreshCountField ).get(); }

    /** @brief 메모리 캐시 + 라우터입니다. 등록(쓰기)과 읽는 쪽(읽기)이 같은 라우터를 쓴다. */
    struct DirectoryFixture : sw::test::MemoryCacheFixture
    {
        DirectoryFixture()
            : MemoryCacheFixture{ sw::MonotonicMilliseconds{ 0 } }
        {
        }

        /** @brief 답이 답을 낳는(색인 → 기록) 사슬이 끝날 때까지 나눠 줍니다. */
        void pollAll()
        {
            for ( int32 round = 0; round < 8; ++round )
            {
                if ( _router.poll() == 0 && _store.getPendingCount() == 0 )
                    return;
            }
        }
    };
} // namespace

/**
 * @brief [ServerDirectoryTest] 키는 서버 id 를 소문자 16 진 16 자로 싣고(사전순 = 수 순서), 멤버는 되읽히며, 이름은 `[0-9a-z_-]` 1..16 B 다
 */
SW_TEST_CASE( ServerDirectoryTest, RecordKeysAndNameRule )
{
    SW_EXPECT_EQUAL( sw::string( "sd/srv/00000000000000ab" ), sw::ServerRecord::RecordKey{ uint64( 0xAB ) }.str() );
    SW_EXPECT_EQUAL( sw::string( "sd/seat/00000000000000ab" ), sw::ServerRecord::SeatKey{ uint64( 0xAB ) }.str() );
    SW_EXPECT_EQUAL( sw::string( "sd/idx/game" ), sw::ServerRecord::IndexKey{ "game" }.str() );
    SW_EXPECT_TRUE( sw::CacheRequest::isValidKey( sw::ServerRecord::RecordKey{ ~uint64( 0 ) }.view() ) );

    uint64 parsed = 0;
    SW_REQUIRE_TRUE( sw::ServerRecord::parseMember( sw::ServerRecord::makeMember( 0x123456789abcdef0ull ), parsed ) );
    SW_EXPECT_EQUAL( uint64( 0x123456789abcdef0ull ), parsed );
    SW_EXPECT_FALSE( sw::ServerRecord::parseMember( "12", parsed ) );
    SW_EXPECT_FALSE( sw::ServerRecord::parseMember( "zzzzzzzzzzzzzzzz", parsed ) );

    SW_EXPECT_TRUE( sw::ServerRecord::isValidName( "eu-west" ) );
    SW_EXPECT_TRUE( sw::ServerRecord::isValidName( "match_2" ) );
    SW_EXPECT_TRUE( sw::ServerRecord::isValidName( sw::string( 16, 'a' ) ) );
    SW_EXPECT_FALSE( sw::ServerRecord::isValidName( sw::string( 17, 'a' ) ) );
    SW_EXPECT_FALSE( sw::ServerRecord::isValidName( "" ) );
    SW_EXPECT_FALSE( sw::ServerRecord::isValidName( "EU" ) );
    SW_EXPECT_FALSE( sw::ServerRecord::isValidName( "eu.west" ) );
}

/**
 * @brief [ServerDirectoryTest] 기록은 모든 칸을 되읽고, 포트 수 0 이나 상한 밖은 짓지 않으며, 모르는 상태 · 잘린 바이트 · 빈 값은 읽지 않는다
 */
SW_TEST_CASE( ServerDirectoryTest, RecordRoundTripsAndRejectsBadProperties )
{
    SW_EXPECT_LOG( "ServiceRecordUtil.RecordVersionNotWritten" ); // 선언 범위 밖 포트 수는 짓지 않는다
    sw::ServerStatus status = makeStatus( 0xBEEF, "kr", 12, 100 );
    status._state           = sw::ServerState::Maintenance;
    sw::CacheValue value;
    SW_REQUIRE_TRUE( ServerRegistrationTestAccess::tryMakeValue( status, value ) );
    const sw::vector<uint8> listBytes = sw::CacheStoreTestAccess::getBytes( value );
    SW_REQUIRE_TRUE( listBytes.empty() == false );

    sw::ServerStatus read;
    SW_REQUIRE_TRUE( sw::ServerRegistration::decode( sw::CacheStoreTestAccess::makeReply( listBytes ), read ) );
    SW_EXPECT_EQUAL( uint64( 0xBEEF ), read._descriptor._serverID );
    SW_EXPECT_EQUAL( sw::string( "game" ), read._descriptor._type );
    SW_EXPECT_EQUAL( sw::string( "kr" ), read._descriptor._region );
    SW_EXPECT_EQUAL( sw::string( "10.0.0.1" ), read._descriptor._address );
    SW_EXPECT_EQUAL( uint32( 7 ), read._descriptor._buildVersion );
    SW_EXPECT_EQUAL( 100, read._descriptor._capacity );
    SW_EXPECT_EQUAL( uint16( 7000 ), read._descriptor._port );
    SW_EXPECT_EQUAL( uint8( 4 ), read._descriptor._portCount );
    SW_EXPECT_EQUAL( kNow.count(), read._heartbeat.count() );
    SW_EXPECT_EQUAL( 12, read._load );
    SW_EXPECT_TRUE( read._state == sw::ServerState::Maintenance );

    sw::CacheValue   rejected;
    sw::ServerStatus noPort       = status;
    noPort._descriptor._portCount = 0;
    SW_EXPECT_FALSE( ServerRegistrationTestAccess::tryMakeValue( noPort, rejected ) );
    sw::ServerStatus tooManyPorts       = status;
    tooManyPorts._descriptor._portCount = static_cast<uint8>( sw::ServerDescriptor::kMaxPortCount + 1 );
    SW_EXPECT_FALSE( ServerRegistrationTestAccess::tryMakeValue( tooManyPorts, rejected ) );
    sw::ServerStatus maxPorts       = status;
    maxPorts._descriptor._portCount = static_cast<uint8>( sw::ServerDescriptor::kMaxPortCount );
    SW_REQUIRE_TRUE( ServerRegistrationTestAccess::tryMakeValue( maxPorts, value ) );
    SW_EXPECT_TRUE( sw::ServerRegistration::decode( sw::CacheStoreTestAccess::makeReply( sw::CacheStoreTestAccess::getBytes( value ) ), read ) );
    // 칸마다는 범위 안이어도 끝 포트가 65535 를 넘으면 읽지 않는다 — 읽으면 `pickShardPort` 가 낮은 포트로 감긴다
    sw::ServerStatus pastPortRange = maxPorts;
    pastPortRange._descriptor._port = static_cast<uint16>( sw::constant::network::kMaxPort - sw::ServerDescriptor::kMaxPortCount + 2 );
    SW_REQUIRE_TRUE( ServerRegistrationTestAccess::tryMakeValue( pastPortRange, value ) );
    SW_EXPECT_FALSE( sw::ServerRegistration::decode( sw::CacheStoreTestAccess::makeReply( sw::CacheStoreTestAccess::getBytes( value ) ), read ) );
    pastPortRange._descriptor._port = static_cast<uint16>( sw::constant::network::kMaxPort - sw::ServerDescriptor::kMaxPortCount + 1 ); // 끝이 65535 이면 읽는다
    SW_REQUIRE_TRUE( ServerRegistrationTestAccess::tryMakeValue( pastPortRange, value ) );
    SW_EXPECT_TRUE( sw::ServerRegistration::decode( sw::CacheStoreTestAccess::makeReply( sw::CacheStoreTestAccess::getBytes( value ) ), read ) );
    SW_EXPECT_FALSE( sw::ServerDescriptor::isValidPortRange( 0, 0 ) );

    sw::ServerStatus unknownState = status;
    unknownState._state           = sw::ServerState::Count;
    if ( ServerRegistrationTestAccess::tryMakeValue( unknownState, value ) ) // 열거 끝 값은 짓더라도 읽지 않는다
        SW_EXPECT_FALSE( sw::ServerRegistration::decode( sw::CacheStoreTestAccess::makeReply( sw::CacheStoreTestAccess::getBytes( value ) ), read ) );

    sw::vector<uint8> listTruncated = listBytes;
    listTruncated.resize( listTruncated.size() - 2 );
    SW_EXPECT_FALSE( sw::ServerRegistration::decode( sw::CacheStoreTestAccess::makeReply( listTruncated ), read ) );
    SW_EXPECT_FALSE( sw::ServerRegistration::decode( sw::CacheStoreTestAccess::makeReply( {} ), read ) );
    SW_EXPECT_FALSE( sw::ServerRegistration::decode( sw::CacheReply{}, read ) );
}

/**
 * @brief [ServerDirectoryTest] 포트 샤딩: 계정마다 늘 같은 포트이고, 나머지로 첫 포트부터 포트 수 안에 고르게 퍼지며, 포트 하나면 늘 첫 포트다
 */
SW_TEST_CASE( ServerDirectoryTest, PortShardIsStablePerAccountAndInRange )
{
    const sw::ServerDescriptor descriptor = makeStatus( 1, "kr", 0, 10 )._descriptor;
    SW_EXPECT_EQUAL( descriptor.pickPort( 12345 ), descriptor.pickPort( 12345 ) );
    SW_EXPECT_EQUAL( uint16( 7000 ), descriptor.pickPort( 8 ) );
    SW_EXPECT_EQUAL( uint16( 7003 ), descriptor.pickPort( 7 ) );
    int32 arrHit[4] = {};
    for ( uint64 accountID = 1; accountID <= 400; ++accountID )
    {
        const uint16 port = descriptor.pickPort( accountID );
        SW_REQUIRE_TRUE( 7000 <= port && port < 7004 );
        ++arrHit[port - 7000];
    }
    for ( const int32 hit : arrHit )
    {
        SW_EXPECT_EQUAL( 100, hit );
    }
    SW_EXPECT_EQUAL( uint16( 9000 ), sw::ServerDescriptor::pickShardPort( 9000, 1, 987654321 ) );
}

/**
 * @brief [ServerDirectoryTest] 후보 조건: Open(점검 허용이면 Maintenance 도) · 같은 종류 · 빌드 일치(0 이면 무관) · 하트비트 신선 · 부하 + 좌석 ≤ 정원 > 0
 */
SW_TEST_CASE( ServerDirectoryTest, CandidateRequiresOpenTypeBuildFreshAndSeats )
{
    const sw::ServerDirectoryReader::SelectionQuery query = makeQuery( "kr" );
    SW_EXPECT_TRUE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 0, 10 ), query, kNow ) );

    sw::ServerStatus draining = makeStatus( 1, "kr", 0, 10 );
    draining._state           = sw::ServerState::Draining;
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( draining, query, kNow ) );
    sw::ServerStatus starting = makeStatus( 1, "kr", 0, 10 );
    starting._state           = sw::ServerState::Starting;
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( starting, query, kNow ) );

    sw::ServerStatus maintenance = makeStatus( 1, "kr", 0, 10 );
    maintenance._state           = sw::ServerState::Maintenance;
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( maintenance, query, kNow ) );
    sw::ServerDirectoryReader::SelectionQuery allowedQuery = query;
    allowedQuery._bIncludeMaintenance     = SW_TRUE;
    SW_EXPECT_TRUE( ServerSelectionQueryTestAccess::isCandidate( maintenance, allowedQuery, kNow ) );

    sw::ServerStatus chat  = makeStatus( 1, "kr", 0, 10 );
    chat._descriptor._type = "chat";
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( chat, query, kNow ) );

    sw::ServerDirectoryReader::SelectionQuery buildQuery = query;
    buildQuery._buildVersion            = 8;
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 0, 10 ), buildQuery, kNow ) );
    buildQuery._buildVersion = 7;
    SW_EXPECT_TRUE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 0, 10 ), buildQuery, kNow ) );

    SW_EXPECT_TRUE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 0, 10 ), query, kNow + query._stale ) );
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 0, 10 ), query, kNow + query._stale + sw::Duration::fromMilliseconds( 1 ) ) );

    sw::ServerDirectoryReader::SelectionQuery partyQuery = query;
    partyQuery._seatCount               = 3;
    SW_EXPECT_TRUE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 7, 10 ), partyQuery, kNow ) );
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 8, 10 ), partyQuery, kNow ) );
    SW_EXPECT_FALSE( ServerSelectionQueryTestAccess::isCandidate( makeStatus( 1, "kr", 0, 0 ), query, kNow ) ); // 정원 0 은 받지 않는다(나눗셈도 하지 않는다)
}

/**
 * @brief [ServerDirectoryTest] 고르기: 같은 지역이 더 차 있어도 먼저, 같은 지역이 없으면 다른 지역(허용할 때만), 같은 쪽 안에서는 찬 비율 → 서버 id 순
 */
SW_TEST_CASE( ServerDirectoryTest, PickPrefersSameRegionThenFillThenServerID )
{
    sw::vector<sw::ServerStatus> listStatus;
    listStatus.push_back( makeStatus( 30, "eu", 0, 100 ) );  // 0: 다른 지역, 비었다
    listStatus.push_back( makeStatus( 20, "kr", 50, 100 ) ); // 1: 같은 지역, 절반
    listStatus.push_back( makeStatus( 10, "kr", 25, 50 ) );  // 2: 같은 지역, 절반(찬 비율이 같다 — id 가 작다)
    listStatus.push_back( makeStatus( 40, "kr", 90, 100 ) ); // 3: 같은 지역, 거의 찼다

    int32 index = -1;
    SW_REQUIRE_TRUE( sw::ServerDirectoryReader::SelectionQuery::pickServer( listStatus, makeQuery( "kr" ), kNow, index ) );
    SW_EXPECT_EQUAL( 2, index );

    listStatus[2]._load = 26; // 이제 2 가 조금 더 찼다
    SW_REQUIRE_TRUE( sw::ServerDirectoryReader::SelectionQuery::pickServer( listStatus, makeQuery( "kr" ), kNow, index ) );
    SW_EXPECT_EQUAL( 1, index );

    SW_REQUIRE_TRUE( sw::ServerDirectoryReader::SelectionQuery::pickServer( listStatus, makeQuery( "us" ), kNow, index ) );
    SW_EXPECT_EQUAL( 0, index ); // 같은 지역이 없다 — 전체에서 가장 빈 것

    sw::ServerDirectoryReader::SelectionQuery localOnly = makeQuery( "us" );
    localOnly._bAllowOtherRegion       = SW_FALSE;
    SW_EXPECT_FALSE( sw::ServerDirectoryReader::SelectionQuery::pickServer( listStatus, localOnly, kNow, index ) );
    SW_EXPECT_EQUAL( -1, index );

    SW_EXPECT_FALSE( sw::ServerDirectoryReader::SelectionQuery::pickServer( {}, makeQuery( "kr" ), kNow, index ) );
    SW_EXPECT_EQUAL( -1, index );
}

/**
 * @brief [ServerDirectoryTest] 등록: 종류 · 지역 이름 · 서버 id · 라우터 · 주소 길이가 틀리면 오류와 함께 false 이고 아무것도 쓰지 않는다
 */
SW_TEST_CASE( ServerDirectoryTest, RegistrationRejectsInvalidDescriptor )
{
    SW_EXPECT_LOG( "ServerRegistration.InvalidDescriptor" );
    DirectoryFixture           fixture;
    const sw::ServerDescriptor valid = makeStatus( 5, "kr", 0, 10 )._descriptor;

    sw::ServerRegistration registration;
    sw::ServerDescriptor   badType = valid;
    badType._type                  = "Game";
    SW_EXPECT_FALSE( registration.initialize( &fixture._router, badType ) );
    sw::ServerDescriptor badRegion = valid;
    badRegion._region              = "";
    SW_EXPECT_FALSE( registration.initialize( &fixture._router, badRegion ) );
    sw::ServerDescriptor noID = valid;
    noID._serverID            = 0;
    SW_EXPECT_FALSE( registration.initialize( &fixture._router, noID ) );
    sw::ServerDescriptor longAddress = valid;
    longAddress._address             = sw::string( static_cast<size_t>( sw::ServerRecord::kMaxAddressSize ) + 1, 'a' );
    SW_EXPECT_FALSE( registration.initialize( &fixture._router, longAddress ) );
    SW_EXPECT_FALSE( registration.initialize( nullptr, valid ) );
    sw::ServerDescriptor noPort = valid;
    noPort._portCount           = 0; // 읽는 쪽이 모두 거절할 기록이다
    SW_EXPECT_FALSE( registration.initialize( &fixture._router, noPort ) );
    sw::ServerDescriptor tooManyPorts = valid;
    tooManyPorts._portCount           = static_cast<uint8>( sw::ServerDescriptor::kMaxPortCount + 1 );
    SW_EXPECT_FALSE( registration.initialize( &fixture._router, tooManyPorts ) );
    sw::ServerDescriptor portWraps = valid;
    portWraps._port                = 65534;
    portWraps._portCount           = 3; // 65534 · 65535 · 0 — 끝 포트가 넘친다
    SW_EXPECT_FALSE( registration.initialize( &fixture._router, portWraps ) );

    registration.update( kNow );
    SW_EXPECT_EQUAL( 0, fixture._store.getPendingCount() ); // 초기화하지 못한 등록은 쓰지 않는다
    SW_EXPECT_FALSE( registration.isActive() );          // 런타임은 이것으로 하트비트 · 부하 알림을 고른다

    SW_REQUIRE_TRUE( registration.initialize( &fixture._router, valid ) );
    SW_EXPECT_TRUE( registration.isActive() );
    registration.shutdown();
    SW_EXPECT_FALSE( registration.isActive() );
}

/**
 * @brief [ServerDirectoryTest] 등록의 쓰기: 처음 · 상태나 부하가 바뀐 즉시 · 하트비트 주기마다 쓰고, 그 사이에는 쓰지 않으며, 같은 값으로 바꾸는 것은 바뀜이 아니다
 */
SW_TEST_CASE( ServerDirectoryTest, RegistrationWritesOnChangeAndHeartbeatOnly )
{
    DirectoryFixture       fixture;
    sw::ServerRegistration registration;
    SW_REQUIRE_TRUE( registration.initialize( &fixture._router, makeStatus( 5, "kr", 0, 10 )._descriptor ) );
    SW_EXPECT_TRUE( registration.getStatus()._state == sw::ServerState::Starting );

    const sw::UnixMilliseconds start{ kNow };
    registration.update( start );
    SW_EXPECT_EQUAL( kNow.count(), registration.getStatus()._heartbeat.count() );

    registration.update( start + sw::Duration::fromMilliseconds( 100 ) );
    SW_EXPECT_EQUAL( kNow.count(), registration.getStatus()._heartbeat.count() ); // 주기 전이고 바뀐 것이 없다

    registration.setState( sw::ServerState::Open );
    registration.update( start + sw::Duration::fromMilliseconds( 200 ) );
    SW_EXPECT_EQUAL( ( kNow + sw::Duration::fromMilliseconds( 200 ) ).count(), registration.getStatus()._heartbeat.count() );

    registration.setLoad( 0 );                      // 같은 값
    registration.setState( sw::ServerState::Open ); // 같은 값
    registration.update( start + sw::Duration::fromMilliseconds( 300 ) );
    SW_EXPECT_EQUAL( ( kNow + sw::Duration::fromMilliseconds( 200 ) ).count(), registration.getStatus()._heartbeat.count() );

    registration.setLoad( 3 );
    registration.update( start + sw::Duration::fromMilliseconds( 400 ) );
    SW_EXPECT_EQUAL( ( kNow + sw::Duration::fromMilliseconds( 400 ) ).count(), registration.getStatus()._heartbeat.count() );

    registration.update( start + sw::Duration::fromMilliseconds( 400 ) + sw::ServerRegistration::kHeartbeatPeriod - sw::Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_EQUAL( ( kNow + sw::Duration::fromMilliseconds( 400 ) ).count(), registration.getStatus()._heartbeat.count() );
    registration.update( start + sw::Duration::fromMilliseconds( 400 ) + sw::ServerRegistration::kHeartbeatPeriod );
    SW_EXPECT_EQUAL( ( start + sw::Duration::fromMilliseconds( 400 ) + sw::ServerRegistration::kHeartbeatPeriod ).count(), registration.getStatus()._heartbeat.count() );

    // 캐시에 쓴 기록은 마지막 상태다(쓰기 답을 라우터가 먼저 비운 뒤 앞에서 직접 읽는다)
    fixture.pollAll();
    (void)fixture._store.submit( sw::CacheRequest::makeGet( sw::ServerRecord::RecordKey{ uint64( 5 ) }.view() ) );
    sw::vector<sw::CacheReply> listReply;
    (void)fixture._store.pollReplies( listReply );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReply.size() );
    sw::ServerStatus stored;
    SW_REQUIRE_TRUE( sw::ServerRegistration::decode( listReply[0], stored ) );
    SW_EXPECT_EQUAL( 3, stored._load );
    SW_EXPECT_TRUE( stored._state == sw::ServerState::Open );
}

/**
 * @brief [ServerDirectoryTest] 읽는 쪽: 등록한 서버들의 스냅숏을 만들고, 고른 인원을 다음 읽기까지 더하며, 정상 종료한 서버는 다음 읽기에서 빠진다
 */
SW_TEST_CASE( ServerDirectoryTest, ReaderSnapshotsRegisteredServersAndCountsPicks )
{
    DirectoryFixture           fixture;
    const sw::UnixMilliseconds now{ kNow };
    sw::ServerRegistration     first;
    sw::ServerRegistration     second;
    SW_REQUIRE_TRUE( first.initialize( &fixture._router, makeStatus( 1, "kr", 0, 10 )._descriptor ) );
    SW_REQUIRE_TRUE( second.initialize( &fixture._router, makeStatus( 2, "kr", 0, 10 )._descriptor ) );
    first.setState( sw::ServerState::Open );
    second.setState( sw::ServerState::Open );
    second.setLoad( 1 );
    first.update( now );
    second.update( now );
    fixture.pollAll();

    sw::ServerDirectoryReader reader;
    reader.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
    reader.update( now );
    SW_EXPECT_TRUE( isRefreshing( reader ) );
    fixture.pollAll();
    SW_EXPECT_FALSE( isRefreshing( reader ) );
    SW_EXPECT_EQUAL( uint64( 1 ), getRefreshCount( reader ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), reader.getSnapshot().size() );

    sw::ServerStatus picked;
    SW_REQUIRE_TRUE( reader.pickServer( makeQuery( "kr" ), now, picked ) );
    SW_EXPECT_EQUAL( uint64( 1 ), picked._descriptor._serverID ); // 1 이 비었다
    SW_EXPECT_EQUAL( 1, picked._load );                           // 고른 인원을 더했다
    SW_REQUIRE_TRUE( reader.pickServer( makeQuery( "kr" ), now, picked ) );
    SW_EXPECT_EQUAL( uint64( 1 ), picked._descriptor._serverID ); // 둘 다 1 — 동률은 id 가 작은 쪽
    SW_REQUIRE_TRUE( reader.pickServer( makeQuery( "kr" ), now, picked ) );
    SW_EXPECT_EQUAL( uint64( 2 ), picked._descriptor._serverID );

    // 주기 전에는 다시 읽지 않는다
    reader.update( now + sw::Duration::fromMilliseconds( 1999 ) );
    SW_EXPECT_FALSE( isRefreshing( reader ) );

    second.shutdown();
    reader.requestRefresh();
    reader.update( now + sw::Duration::fromMilliseconds( 2000 ) );
    SW_REQUIRE_TRUE( isRefreshing( reader ) );
    // 읽는 중에 청한 읽기는 그 읽기 다음 것이다 — 읽던 것이 끝나도 청한 읽기의 목록은 아직 오지 않았다(결함: 새 판이 요청 앞의 읽기인지 몰라 로비 시작이 읽기를 한 번 더 했다)
    const uint32 awaitedRead = reader.requestRefresh();
    fixture.pollAll();
    SW_EXPECT_EQUAL( uint64( 2 ), getRefreshCount( reader ) );
    SW_EXPECT_FALSE( reader.hasSnapshotOfRead( awaitedRead ) );
    SW_EXPECT_EQUAL( awaitedRead, reader.requestRefresh() ); // 읽지 않는 동안 다시 청해도 같은 다음 읽기다
    reader.update( now + sw::Duration::fromMilliseconds( 2000 ) );
    fixture.pollAll();
    SW_EXPECT_TRUE( reader.hasSnapshotOfRead( awaitedRead ) );
    SW_EXPECT_EQUAL( uint64( 3 ), getRefreshCount( reader ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), reader.getSnapshot().size() );
    SW_EXPECT_EQUAL( uint64( 1 ), reader.getSnapshot()[0]._descriptor._serverID );
    SW_EXPECT_EQUAL( 2, reader.getSnapshot()[0]._load ); // 새 스냅숏은 기록의 부하에 서버 사이의 좌석 예약(1 에 고른 둘)을 더한다
}

/** @brief [ServerDirectoryTest] 벽시계가 되돌아가도 목록 읽기가 되돌린 시간만큼 서지 않는다 */
SW_TEST_CASE( ServerDirectoryTest, ReaderRefreshesAfterTheClockStepsBack )
{
    DirectoryFixture           fixture;
    const sw::UnixMilliseconds now{ kNow };
    sw::ServerDirectoryReader  reader;
    reader.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
    reader.update( now );
    fixture.pollAll();
    reader.update( now );
    SW_EXPECT_FALSE( isRefreshing( reader ) ); // 같은 시각은 주기 전이다
    reader.update( now - sw::Duration::fromSeconds( 60 ) );
    SW_EXPECT_TRUE( isRefreshing( reader ) );
    fixture.pollAll();
}

/**
 * @brief [ServerDirectoryTest] 하트비트가 멈춰 기록이 시한으로 사라진 서버: 스냅숏에서 빠지고, 읽는 쪽이 색인의 낡은 멤버를 지운다
 */
SW_TEST_CASE( ServerDirectoryTest, ReaderDropsExpiredServerAndCleansIndex )
{
    DirectoryFixture           fixture;
    const sw::UnixMilliseconds now{ kNow };
    sw::ServerRegistration     alive;
    sw::ServerRegistration     dead;
    SW_REQUIRE_TRUE( alive.initialize( &fixture._router, makeStatus( 1, "kr", 0, 10 )._descriptor ) );
    SW_REQUIRE_TRUE( dead.initialize( &fixture._router, makeStatus( 2, "kr", 0, 10 )._descriptor ) );
    alive.update( now );
    dead.update( now );
    fixture.pollAll();

    fixture._clock.advance( sw::ServerRegistration::kRecordTTL );
    alive.update( now + sw::ServerRegistration::kRecordTTL ); // 살아 있는 쪽만 하트비트를 썼다
    fixture.pollAll();

    sw::ServerDirectoryReader reader;
    reader.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
    reader.update( now + sw::ServerRegistration::kRecordTTL );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t( 1 ), reader.getSnapshot().size() );
    SW_EXPECT_EQUAL( uint64( 1 ), reader.getSnapshot()[0]._descriptor._serverID );

    (void)fixture._store.submit( sw::CacheRequest::makeScoreRank( sw::ServerRecord::IndexKey{ "game" }.view(), sw::ServerRecord::makeMember( 2 ) ) );
    (void)fixture._store.submit( sw::CacheRequest::makeScoreRank( sw::ServerRecord::IndexKey{ "game" }.view(), sw::ServerRecord::makeMember( 1 ) ) );
    sw::vector<sw::CacheReply> listReply;
    (void)fixture._store.pollReplies( listReply );
    SW_REQUIRE_EQUAL( size_t( 2 ), listReply.size() );
    SW_EXPECT_TRUE( listReply[0]._result == sw::ServiceStoreResult::NotFound );
    SW_EXPECT_TRUE( listReply[1]._result == sw::ServiceStoreResult::Ok );
}

/**
 * @brief [ServerDirectoryTest] 읽는 쪽을 먼저 내리면 기다리던 답이 사라진 읽기를 부르지 않고(라우터의 주인 몫), 스냅숏을 비운다
 */
SW_TEST_CASE( ServerDirectoryTest, ReaderShutdownCancelsPendingReads )
{
    DirectoryFixture           fixture;
    const sw::UnixMilliseconds now{ kNow };
    sw::ServerRegistration     registration;
    SW_REQUIRE_TRUE( registration.initialize( &fixture._router, makeStatus( 1, "kr", 0, 10 )._descriptor ) );
    registration.update( now );
    fixture.pollAll();

    {
        sw::ServerDirectoryReader reader;
        reader.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
        reader.update( now );
        SW_EXPECT_EQUAL( 1, sw::CacheStoreRouterTestAccess::getPendingCount( fixture._router ) );
        reader.shutdown();
        SW_EXPECT_EQUAL( 0, sw::CacheStoreRouterTestAccess::getPendingCount( fixture._router ) );
        SW_EXPECT_TRUE( reader.getSnapshot().empty() );
        SW_EXPECT_FALSE( isRefreshing( reader ) );
        reader.update( now + sw::Duration::fromMilliseconds( 10000 ) ); // 내린 뒤에는 읽지 않는다
        SW_EXPECT_EQUAL( 0, sw::CacheStoreRouterTestAccess::getPendingCount( fixture._router ) );
    }
    fixture.pollAll(); // 지워진 읽는 쪽의 답이 와도 부르지 않는다
    SW_EXPECT_EQUAL( 0, sw::CacheStoreRouterTestAccess::getPendingCount( fixture._router ) );
}

/**
 * @brief [ServerDirectoryTest] 좌석 예약은 배정하는 서버 사이에 나눈다 — A 가 고른 좌석을 B 의 다음 읽기가 보아 넘치게 채우지 않는다. 게임 서버가 확정하면 빠지고, 확정이 없으면 창이 끝나 풀린다(감사 O-18)
 */
SW_TEST_CASE( ServerDirectoryTest, SeatReservationsAreSharedConfirmedAndExpire )
{
    DirectoryFixture           fixture;
    const sw::UnixMilliseconds now{ kNow };
    sw::ServerRegistration     game;
    SW_REQUIRE_TRUE( game.initialize( &fixture._router, makeStatus( 1, "kr", 0, 2 )._descriptor ) );
    game.setState( sw::ServerState::Open );
    game.update( now );
    fixture.pollAll();

    sw::ServerDirectoryReader readerA; // 배정하는 서버 둘
    sw::ServerDirectoryReader readerB;
    readerA.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
    readerB.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
    readerA.update( now );
    fixture.pollAll();
    sw::ServerDirectoryReader::SelectionQuery query = makeQuery( "kr" );
    query._seatCount               = 2;
    sw::ServerStatus picked;
    SW_REQUIRE_TRUE( readerA.pickServer( query, now, picked ) ); // 정원 2 를 모두 잡았다
    fixture.pollAll();

    readerB.update( now );
    fixture.pollAll();
    SW_EXPECT_FALSE( readerB.pickServer( query, now, picked ) ); // 예약이 서버 사이에 보인다 — 예전에는 B 도 같은 서버를 골랐다

    game.setLoad( 2 ); // 들어와 부하로 잡혔다
    game.update( now );
    game.confirmSeats( 2 );
    fixture.pollAll();
    readerB.requestRefresh();
    readerB.update( now );
    fixture.pollAll();
    SW_REQUIRE_EQUAL( size_t( 1 ), readerB.getSnapshot().size() );
    SW_EXPECT_EQUAL( 2, readerB.getSnapshot()[0]._load ); // 부하와 예약을 두 번 세지 않는다

    game.setLoad( 0 ); // 다시 비었다 — 이번에는 확정하지 않는 예약
    game.update( now );
    fixture.pollAll();
    readerB.requestRefresh();
    readerB.update( now );
    fixture.pollAll();
    SW_REQUIRE_TRUE( readerB.pickServer( query, now, picked ) );
    fixture.pollAll();
    readerA.requestRefresh();
    readerA.update( now );
    fixture.pollAll();
    SW_EXPECT_FALSE( readerA.pickServer( query, now, picked ) );
    fixture._clock.advance( kSeatReservation );                     // 예약 창이 끝났다 — 확정하지 않은 좌석이 풀린다
    const sw::UnixMilliseconds later = kNow + kSeatReservation; // 저장소 시계와 읽는 쪽에 넘기는 시각이 같이 간다
    game.update( later );
    fixture.pollAll();
    readerA.requestRefresh();
    readerA.update( later );
    fixture.pollAll();
    SW_EXPECT_TRUE( readerA.pickServer( query, later, picked ) );
}

/**
 * @brief [ServerDirectoryTest] 예약 없이 들어온 부하를 확정해도 예약 셈이 음수가 되지 않는다 — 뒤에 다른 배정 서버가 더한 예약이 그대로 보인다(감사 6D-3)
 * @details 변이: 확정이 `makeIncrement( -n )` 이면 없는 셈이 -1 로 생겨 A 의 예약 1 이 0 이 되고, B 가 찬 서버를 한 번 더 고른다.
 */
SW_TEST_CASE( ServerDirectoryTest, ConfirmWithoutReservationDoesNotSwallowLaterReservations )
{
    DirectoryFixture           fixture;
    const sw::UnixMilliseconds now{ kNow };
    sw::ServerRegistration     game;
    SW_REQUIRE_TRUE( game.initialize( &fixture._router, makeStatus( 1, "kr", 0, 2 )._descriptor ) );
    game.setState( sw::ServerState::Open );
    game.setLoad( 1 ); // 배정을 거치지 않고 들어온 사람
    game.update( now );
    game.confirmSeats( 1 );
    fixture.pollAll();
    SW_EXPECT_TRUE( fixture._store.submit( sw::CacheRequest::makeGet( sw::ServerRecord::SeatKey{ uint64( 1 ) }.view() ) ) != 0 );
    sw::vector<sw::CacheReply> listReply;
    (void)fixture._store.pollReplies( listReply );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReply.size() );
    SW_EXPECT_TRUE( listReply[0]._result == sw::ServiceStoreResult::NotFound ); // 뺄 셈이 없으면 키를 만들지 않는다

    sw::ServerDirectoryReader readerA;
    sw::ServerDirectoryReader readerB;
    readerA.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
    readerB.initialize( &fixture._router, "game", kRefreshPeriod, kSeatReservation );
    readerA.update( now );
    fixture.pollAll();
    sw::ServerDirectoryReader::SelectionQuery query = makeQuery( "kr" );
    query._seatCount               = 1;
    sw::ServerStatus picked;
    SW_REQUIRE_TRUE( readerA.pickServer( query, now, picked ) ); // 남은 한 자리를 잡았다
    fixture.pollAll();

    readerB.update( now );
    fixture.pollAll();
    SW_EXPECT_FALSE( readerB.pickServer( query, now, picked ) );
}

SW_TEST_FILE_END()
