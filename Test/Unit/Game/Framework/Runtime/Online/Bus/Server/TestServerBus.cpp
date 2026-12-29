#include "pch.h"

#include "Core/Time/IClock.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Runtime/Online/Bus/MixedBuildCodec.h"
#include "Game/Framework/Runtime/Online/Bus/Server/CacheServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/Server/LocalServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouterTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreTestAccess.h"

SW_TEST_FILE_BEGIN( TestServerBus )
using namespace sw;

namespace
{
    /** @struct ServerBusTopicFamilyTestAccess @brief `ServerBusTopicFamily` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServerBusTopicFamilyTestAccess
    {
        template <typename TFamily>
        static bool matchesTopic( const TFamily& self, string_view topic )
        {
            return self.matches( ServerBusMessage{ vector<uint8>{}, string( topic ), 0, 0 } );
        }
    };

    /** @struct ServerBusMessageTestAccess @brief `ServerBusMessage` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServerBusMessageTestAccess
    {
        static constexpr const utf8* kSequenceField = "_sequence";
        static constexpr const utf8* kBytesField = "_bytes";

        static uint64 getSequence( const ServerBusMessage& self ) { return test::ReflectedFieldRead::read<uint64>( self, kSequenceField ); }
        static int32  getByteCount( const ServerBusMessage& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<uint8>>( self, kBytesField ).size() ); }
    };
} // namespace

// ServerBusTest — 서버 간 버스: 주제 규칙, 프로세스 안 브로커(LocalServerBus)의 구독 · 배달 · 순번, 주제 정의(ServerBusTopic · ServerBusTopicFamily)의
// 쓰기 · 읽기와 거절(다른 주제 · 의미 버전 · 깨진 바이트), 캐시 발행/구독 위 버스(CacheServerBus)의 봉투와 라우터 묶기.
// 본문 타입은 실제 버스 본문인 `ServiceSanctionChanged` 를 쓴다(nogpu).

namespace
{
    constexpr uint64 kServerA = 11;
    constexpr uint64 kServerB = 22;

    /** @brief 버스의 반사 개발 칸을 읽습니다. */
    struct CacheServerBusTestAccess
    {
        static constexpr const utf8* kDroppedCountField = "_droppedCount";

        /** @brief 버린 봉투(깨진 것, 버전이 다른 것)의 수입니다. */
        static uint64 getDroppedCount( const sw::CacheServerBus& bus ) { return sw::test::ReflectedFieldRead::read<uint64>( bus, kDroppedCountField ); }
    };

    /** @brief 조립 레지스트리의 거절 지표 `server_bus_rejected_total` 값입니다(읽기 기록이 올린 카운터와 같은 것이다). */
    uint64 getRejectedCount( sw::MetricRegistry& registry )
    {
        return registry.registerCounter( "server_bus_rejected_total", "Server bus messages this process could not read (semantic version, unknown field, range)" )->getValue();
    }

    constexpr sw::ServerBusTopic<sw::ServiceSanctionChanged>       kTestTopic{ "test.bus.sanction" };
    constexpr sw::ServerBusTopic<sw::ServiceSanctionChanged>       kOtherTopic{ "test.bus.other" };
    constexpr sw::ServerBusTopicFamily<sw::ServiceSanctionChanged> kTestFamily{ "test.family." };

    sw::ServiceSanctionChanged makeChanged( uint64 accountID )
    {
        sw::ServiceSanctionChanged changed;
        changed._accountID = accountID;
        return changed;
    }

    /** @brief 버스 발행과 같이 받는 구독자마다 @p message 의 사본을 넣습니다. 받은 수입니다. */
    int32 deliverCopy( sw::LocalServerBusBroker& broker, const sw::ServerBusMessage& message )
    {
        return broker.deliver( message.getTopic(), [&message]()
        { return message; } );
    }
} // namespace

/**
 * @brief [ServerBusTest] 주제는 `[0-9a-z_.]` 1..200 B 이다 — 빈 글 · 대문자 · 공백 · 콜론 · 201 B 는 아니다
 */
SW_TEST_CASE( ServerBusTest, TopicRuleAllowsOnlyLowerDigitUnderscoreDot )
{
    SW_EXPECT_TRUE( sw::IServerBusTransport::isValidTopic( "account.revoke" ) );
    SW_EXPECT_TRUE( sw::IServerBusTransport::isValidTopic( "chat.channel.room_7" ) );
    SW_EXPECT_TRUE( sw::IServerBusTransport::isValidTopic( sw::string( 200, 'a' ) ) );
    SW_EXPECT_FALSE( sw::IServerBusTransport::isValidTopic( sw::string( 201, 'a' ) ) );
    SW_EXPECT_FALSE( sw::IServerBusTransport::isValidTopic( "" ) );
    SW_EXPECT_FALSE( sw::IServerBusTransport::isValidTopic( "Account.revoke" ) );
    SW_EXPECT_FALSE( sw::IServerBusTransport::isValidTopic( "chat channel" ) );
    SW_EXPECT_FALSE( sw::IServerBusTransport::isValidTopic( "bus:chat" ) );
    SW_EXPECT_FALSE( sw::IServerBusTransport::isValidTopic( "chat-channel" ) );
}

/**
 * @brief [ServerBusTest] 브로커 위 버스 둘: 구독한 버스만 받고, 보낸 버스 자신도 받으며, 보낸 서버 id 와 1 부터 세는 순번이 실린다
 */
SW_TEST_CASE( ServerBusTest, LocalHubDeliversToSubscribersWithOriginAndSequence )
{
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    busA( &broker, kServerA );
    sw::LocalServerBus    busB( &broker, kServerB );
    busA.subscribe( "test.local" );
    busB.subscribe( "test.local" );
    busB.subscribe( "test.local" ); // 두 번 구독해도 한 번만 받는다

    const uint8 arrPayload[] = { 1, 2, 3 };
    busA.publish( "test.local", arrPayload, 3 );
    busA.publish( "test.unsubscribed", arrPayload, 3 ); // 아무도 구독하지 않은 주제
    busA.publish( "test.local", nullptr, 0 );           // 빈 본문도 된다

    sw::vector<sw::ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 2, busB.pollMessages( listMessage ) );
    SW_EXPECT_EQUAL( sw::string( "test.local" ), listMessage[0].getTopic() );
    SW_EXPECT_EQUAL( kServerA, listMessage[0].getOriginServerID() );
    SW_EXPECT_EQUAL( uint64( 1 ), ServerBusMessageTestAccess::getSequence( listMessage[0] ) );
    SW_EXPECT_EQUAL( 3, ServerBusMessageTestAccess::getByteCount( listMessage[0] ) );
    SW_EXPECT_EQUAL( uint64( 3 ), ServerBusMessageTestAccess::getSequence( listMessage[1] ) ); // 받는 이 없는 발행도 순번을 쓴다 — 빠짐 진단은 보낸 쪽 기준이다
    SW_EXPECT_EQUAL( 0, ServerBusMessageTestAccess::getByteCount( listMessage[1] ) );

    sw::vector<sw::ServerBusMessage> listSelf;
    SW_EXPECT_EQUAL( 2, busA.pollMessages( listSelf ) ); // 자기가 보낸 것도 온다(`getOriginServerID` 로 거른다)

    sw::vector<sw::ServerBusMessage> listAgain;
    SW_EXPECT_EQUAL( 0, busB.pollMessages( listAgain ) ); // 꺼낸 것은 다시 오지 않는다
}

/**
 * @brief [ServerBusTest] 구독을 풀거나 버스가 사라지면 더 받지 않는다 — 브로커의 배달 수가 줄어든다
 */
SW_TEST_CASE( ServerBusTest, LocalHubStopsDeliveringAfterUnsubscribeOrDestroy )
{
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    busA( &broker, kServerA );
    {
        sw::LocalServerBus busB( &broker, kServerB );
        busA.subscribe( "test.local" );
        busB.subscribe( "test.local" );
        const sw::ServerBusMessage message( {}, "test.local", kServerA, 1 );
        SW_EXPECT_EQUAL( 2, deliverCopy( broker, message ) );

        busA.unsubscribe( "test.local" );
        SW_EXPECT_EQUAL( 1, deliverCopy( broker, message ) );
        busA.unsubscribe( "test.never" ); // 구독하지 않은 주제를 풀어도 아무 일 없다
    }
    const sw::ServerBusMessage message( {}, "test.local", kServerA, 2 );
    SW_EXPECT_EQUAL( 0, deliverCopy( broker, message ) ); // busB 가 사라지며 구독자도 지워졌다

    sw::vector<sw::ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 1, busA.pollMessages( listMessage ) ); // 구독 중에 받은 첫 메시지만 남고, 푼 뒤의 메시지는 오지 않았다
    SW_EXPECT_EQUAL( 1u, ServerBusMessageTestAccess::getSequence( listMessage[0] ) );
}

/**
 * @brief [ServerBusTest] 틀린 주제 · 크기의 발행과 틀린 주제의 구독은 경고를 남기고 버린다(순번도 쓰지 않는다)
 */
SW_TEST_CASE( ServerBusTest, LocalBusDropsInvalidPublishAndSubscription )
{
    SW_EXPECT_LOG( "ServerBus.InvalidMessage" );
    SW_EXPECT_LOG( "ServerBus.InvalidTopic" );
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    bus( &broker, kServerA );
    bus.subscribe( "Bad Topic" );
    bus.subscribe( "test.ok" );

    const uint8 arrPayload[] = { 7 };
    bus.publish( "Bad Topic", arrPayload, 1 );
    bus.publish( "test.ok", arrPayload, -1 );
    bus.publish( "test.ok", nullptr, 1 ); // 크기가 있는데 바이트가 없다
    sw::vector<uint8> listOversize( static_cast<size_t>( sw::IServerBusTransport::kMaxMessageSize ) + 1, 0 );
    bus.publish( "test.ok", listOversize.data(), static_cast<int32>( listOversize.size() ) );

    sw::vector<sw::ServerBusMessage> listMessage;
    SW_EXPECT_EQUAL( 0, bus.pollMessages( listMessage ) );

    bus.publish( "test.ok", arrPayload, 1 );
    SW_REQUIRE_EQUAL( 1, bus.pollMessages( listMessage ) );
    SW_EXPECT_EQUAL( uint64( 1 ), ServerBusMessageTestAccess::getSequence( listMessage[0] ) ); // 버린 발행은 순번을 쓰지 않았다
}

/**
 * @brief [ServerBusTest] 주제 정의로 쓰고 읽으면 값이 그대로 오고, 다른 주제의 메시지는 로그 없이 OtherTopic 이며 값을 바꾸지 않는다
 */
SW_TEST_CASE( ServerBusTest, TopicPublishReadRoundTripsAndIgnoresOtherTopic )
{
    sw::MetricRegistry    registry;
    sw::ServerBusReadLog  readLog( registry );
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    transport( &broker, kServerA );
    sw::ServerBus         bus( transport, readLog );
    SW_EXPECT_EQUAL( kServerA, bus.getServerID() );
    transport.subscribe( kTestTopic.getName() );
    transport.subscribe( kOtherTopic.getName() );

    SW_REQUIRE_TRUE( kTestTopic.publish( bus, makeChanged( 4242 ) ) );
    SW_REQUIRE_TRUE( kOtherTopic.publish( bus, makeChanged( 7 ) ) );
    sw::vector<sw::ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 2, transport.pollMessages( listMessage ) );

    SW_EXPECT_TRUE( kTestTopic.matches( listMessage[0] ) );
    sw::ServiceSanctionChanged read = makeChanged( 0 );
    SW_REQUIRE_TRUE( kTestTopic.read( bus, listMessage[0], read ) == sw::ServerBusReadResult::Read );
    SW_EXPECT_EQUAL( uint64( 4242 ), read._accountID );

    SW_EXPECT_FALSE( kTestTopic.matches( listMessage[1] ) );
    SW_EXPECT_TRUE( kTestTopic.read( bus, listMessage[1], read ) == sw::ServerBusReadResult::OtherTopic );
    SW_EXPECT_EQUAL( uint64( 4242 ), read._accountID );
    SW_EXPECT_EQUAL( uint64( 0 ), getRejectedCount( registry ) ); // 다른 주제는 거절이 아니다
}

/**
 * @brief [ServerBusTest] 의미 버전이 다르거나 바이트가 깨진 메시지는 거절하고(값 그대로) 조립 레지스트리의 거절 지표를 올리며 오류를 남긴다
 */
SW_TEST_CASE( ServerBusTest, TopicRejectsVersionMismatchAndBrokenBytes )
{
    SW_EXPECT_LOG( "ServerBus.MessageRejected" );
    sw::MetricRegistry    registry;
    sw::ServerBusReadLog  readLog( registry );
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    transport( &broker, kServerA );
    sw::ServerBus         bus( transport, readLog );
    sw::vector<uint8>     listNewerBytes;
    SW_REQUIRE_TRUE( sw::MixedBuildCodec::encode( sw::ServiceSanctionChanged::kBusVersion + 1, makeChanged( 99 ), listNewerBytes ) );
    const sw::ServerBusMessage newer( listNewerBytes, kTestTopic.getName(), kServerB, 1 );
    const sw::ServerBusMessage broken( { 1, 0 }, kTestTopic.getName(), kServerB, 2 ); // 버전 머리(4 B)도 다 없다

    sw::ServiceSanctionChanged read = makeChanged( 5 );
    SW_EXPECT_TRUE( kTestTopic.read( bus, newer, read ) == sw::ServerBusReadResult::VersionMismatch );
    SW_EXPECT_TRUE( kTestTopic.read( bus, newer, read ) == sw::ServerBusReadResult::VersionMismatch ); // 로그는 한 번, 셈은 매번
    SW_EXPECT_TRUE( kTestTopic.read( bus, broken, read ) == sw::ServerBusReadResult::Unreadable );
    SW_EXPECT_EQUAL( uint64( 5 ), read._accountID );
    SW_EXPECT_EQUAL( uint64( 3 ), getRejectedCount( registry ) ); // 로그 백엔드와 상관없이 레지스트리의 카운터가 센다

    // 같은 바이트를 맞는 버전으로 쓰면 읽힌다 — 거절은 버전 머리 때문이다
    sw::vector<uint8> listCurrentBytes;
    SW_REQUIRE_TRUE( sw::MixedBuildCodec::encode( sw::ServiceSanctionChanged::kBusVersion, makeChanged( 99 ), listCurrentBytes ) );
    const sw::ServerBusMessage current( listCurrentBytes, kTestTopic.getName(), kServerB, 3 );
    SW_REQUIRE_TRUE( kTestTopic.read( bus, current, read ) == sw::ServerBusReadResult::Read );
    SW_EXPECT_EQUAL( uint64( 99 ), read._accountID );
}

/**
 * @brief [ServerBusTest] readFromPeer 는 다른 서버가 낸 이 주제 메시지만 읽는다. 자기 서버가 낸 것 · 다른 주제는 읽지 않고(거절로 세지 않는다), 깨진 바이트는 거절로 센다
 */
SW_TEST_CASE( ServerBusTest, ReadFromPeerSkipsOwnMessagesAndOtherTopics )
{
    SW_EXPECT_LOG( "ServerBus.MessageRejected" );
    sw::MetricRegistry    registry;
    sw::ServerBusReadLog  readLog( registry );
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    transport( &broker, kServerA );
    sw::ServerBus         bus( transport, readLog );
    sw::vector<uint8>     listBytes;
    SW_REQUIRE_TRUE( sw::MixedBuildCodec::encode( sw::ServiceSanctionChanged::kBusVersion, makeChanged( 11 ), listBytes ) );
    const sw::ServerBusMessage fromPeer( listBytes, kTestTopic.getName(), kServerB, 1 );
    const sw::ServerBusMessage fromSelf( listBytes, kTestTopic.getName(), kServerA, 2 );
    const sw::ServerBusMessage otherTopic( listBytes, kOtherTopic.getName(), kServerB, 3 );
    const sw::ServerBusMessage broken( { 1, 0 }, kTestTopic.getName(), kServerB, 4 );

    sw::ServiceSanctionChanged read = makeChanged( 0 );
    SW_EXPECT_FALSE( kTestTopic.readFromPeer( bus, fromSelf, read ) );
    SW_EXPECT_FALSE( kTestTopic.readFromPeer( bus, otherTopic, read ) );
    SW_EXPECT_EQUAL( uint64( 0 ), read._accountID );
    SW_EXPECT_EQUAL( uint64( 0 ), getRejectedCount( registry ) );
    SW_EXPECT_FALSE( kTestTopic.readFromPeer( bus, broken, read ) );
    SW_EXPECT_EQUAL( uint64( 1 ), getRejectedCount( registry ) );
    SW_REQUIRE_TRUE( kTestTopic.readFromPeer( bus, fromPeer, read ) );
    SW_EXPECT_EQUAL( uint64( 11 ), read._accountID );
}

/**
 * @brief [ServerBusTest] 주제 가족: 접두사 + 빈 아닌 접미사만 제 주제이고, 접미사를 돌려주며, 가족으로 쓴 것을 가족으로 읽는다
 */
SW_TEST_CASE( ServerBusTest, TopicFamilyMatchesPrefixWithNonEmptySuffix )
{
    SW_EXPECT_EQUAL( sw::string( "test.family.room1" ), kTestFamily.makeTopic( "room1" ) );
    SW_EXPECT_TRUE( ServerBusTopicFamilyTestAccess::matchesTopic( kTestFamily, "test.family.room1" ) );
    SW_EXPECT_FALSE( ServerBusTopicFamilyTestAccess::matchesTopic( kTestFamily, "test.family." ) ); // 접미사가 비었다
    SW_EXPECT_FALSE( ServerBusTopicFamilyTestAccess::matchesTopic( kTestFamily, "test.familyx" ) );
    SW_EXPECT_FALSE( ServerBusTopicFamilyTestAccess::matchesTopic( kTestFamily, "test.bus.sanction" ) );

    sw::MetricRegistry    registry;
    sw::ServerBusReadLog  readLog( registry );
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    transport( &broker, kServerA );
    sw::ServerBus         bus( transport, readLog );
    transport.subscribe( kTestFamily.makeTopic( "room1" ) );
    transport.subscribe( kTestTopic.getName() );
    SW_REQUIRE_TRUE( kTestFamily.publish( bus, "room1", makeChanged( 31 ) ) );
    SW_REQUIRE_TRUE( kTestTopic.publish( bus, makeChanged( 32 ) ) );

    sw::vector<sw::ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 2, transport.pollMessages( listMessage ) );
    SW_EXPECT_EQUAL( sw::string_view( "room1" ), kTestFamily.findSuffix( listMessage[0] ) );
    SW_EXPECT_TRUE( kTestFamily.findSuffix( listMessage[1] ).empty() );

    sw::ServiceSanctionChanged read = makeChanged( 0 );
    SW_REQUIRE_TRUE( kTestFamily.read( bus, listMessage[0], read ) == sw::ServerBusReadResult::Read );
    SW_EXPECT_EQUAL( uint64( 31 ), read._accountID );
    SW_EXPECT_TRUE( kTestFamily.read( bus, listMessage[1], read ) == sw::ServerBusReadResult::OtherTopic );
    SW_EXPECT_EQUAL( uint64( 31 ), read._accountID );
}

/**
 * @brief [ServerBusTest] 주제 규칙 밖의 접미사로 낸 가족 발행은 false 이고 아무것도 보내지 않는다(전송이 경고만 남기고 버리는 것을 성공으로 알리지 않는다)
 */
SW_TEST_CASE( ServerBusTest, TopicFamilyPublishRefusesAnInvalidSuffix )
{
    // 틀리면: 발행이 주제를 보지 않으면 전송이 버린 발행이 true 라 첫 단언이 지고, 전송 경고(ServerBus.InvalidMessage)가 기대하지 않은 로그로 남는다.
    SW_EXPECT_LOG( "ServerBus.PublishTopicInvalid" );
    sw::MetricRegistry    registry;
    sw::ServerBusReadLog  readLog( registry );
    sw::LocalServerBusBroker broker;
    sw::LocalServerBus    transport( &broker, kServerA );
    sw::ServerBus         bus( transport, readLog );
    transport.subscribe( kTestFamily.makeTopic( "room1" ) );
    SW_EXPECT_FALSE( kTestFamily.publish( bus, "Room 1", makeChanged( 31 ) ) );
    SW_EXPECT_FALSE( kTestFamily.publish( bus, sw::string( sw::IServerBusTransport::kMaxTopicSize, 'a' ), makeChanged( 31 ) ) ); // 접두사를 더하면 상한을 넘는다
    SW_REQUIRE_TRUE( kTestFamily.publish( bus, "room1", makeChanged( 32 ) ) );

    sw::vector<sw::ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 1, transport.pollMessages( listMessage ) );
    SW_EXPECT_EQUAL( uint64( 1 ), ServerBusMessageTestAccess::getSequence( listMessage[0] ) ); // 거절한 발행은 전송에 닿지 않아 순번을 쓰지 않았다
}

/**
 * @brief [ServerBusTest] 캐시 위 버스 둘(앞 둘이 데이터 하나): 봉투를 벗겨 보낸 서버 id · 순번 · 본문을 되살리고, 봉투가 아닌 채널 메시지는 버린 수로만 센다
 */
SW_TEST_CASE( ServerBusTest, CacheBusCarriesEnvelopeAcrossServers )
{
    sw::ManualClock         clock( sw::MonotonicMilliseconds{ 1000 } );
    sw::MemoryCacheDatabase database( clock );
    sw::MemoryCacheStore    storeA( &database );
    sw::MemoryCacheStore    storeB( &database );
    sw::CacheStoreRouter    routerA;
    sw::CacheStoreRouter    routerB;
    routerA.initialize( storeA );
    routerB.initialize( storeB );
    sw::CacheServerBus busA( &routerA, kServerA );
    sw::CacheServerBus busB( &routerB, kServerB );
    busB.subscribe( "test.cache" );

    sw::MetricRegistry   registry;
    sw::ServerBusReadLog readLog( registry );
    sw::ServerBus        bus( busA, readLog );
    SW_REQUIRE_TRUE( sw::ServerBusTopic<sw::ServiceSanctionChanged>( "test.cache" ).publish( bus, makeChanged( 77 ) ) );
    (void)routerA.poll(); // 발행 답(받은 수)은 주인 없이 버린다
    SW_EXPECT_EQUAL( 0, sw::CacheStoreRouterTestAccess::getPendingCount( routerA ) );
    (void)routerB.poll();

    sw::vector<sw::ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 1, busB.pollMessages( listMessage ) );
    SW_EXPECT_EQUAL( sw::string( "test.cache" ), listMessage[0].getTopic() ); // 채널 접두 `bus:` 는 벗긴다
    SW_EXPECT_EQUAL( kServerA, listMessage[0].getOriginServerID() );
    SW_EXPECT_EQUAL( uint64( 1 ), ServerBusMessageTestAccess::getSequence( listMessage[0] ) );
    sw::ServiceSanctionChanged read = makeChanged( 0 );
    SW_REQUIRE_TRUE( sw::ServerBusTopic<sw::ServiceSanctionChanged>( "test.cache" ).read( bus, listMessage[0], read ) == sw::ServerBusReadResult::Read );
    SW_EXPECT_EQUAL( uint64( 77 ), read._accountID );

    // 같은 채널에 봉투가 아닌 바이트(짧다, 봉투 판이 다르다)가 오면 버린다
    (void)storeA.submit( sw::CacheStoreTestAccess::makePublish( "bus:test.cache", { 1, 2, 3 } ) );
    sw::vector<uint8> listWrongVersion( 17, 0 );
    listWrongVersion[0] = 2;
    (void)storeA.submit( sw::CacheStoreTestAccess::makePublish( "bus:test.cache", listWrongVersion ) );
    (void)routerB.poll();
    SW_EXPECT_EQUAL( uint64( 2 ), CacheServerBusTestAccess::getDroppedCount( busB ) );
    sw::vector<sw::ServerBusMessage> listAfterDrop;
    SW_EXPECT_EQUAL( 0, busB.pollMessages( listAfterDrop ) );

    busB.unsubscribe( "test.cache" );
    SW_REQUIRE_TRUE( sw::ServerBusTopic<sw::ServiceSanctionChanged>( "test.cache" ).publish( bus, makeChanged( 78 ) ) );
    (void)routerB.poll();
    SW_EXPECT_EQUAL( 0, busB.pollMessages( listAfterDrop ) );
}

/**
 * @brief [ServerBusTest] 라우터 없이 만든 캐시 버스: 구독 · 발행은 경고로 버리고, 구독이 없을 때만 라우터를 묶으며 묶은 뒤에는 바꾸지 않는다
 */
SW_TEST_CASE( ServerBusTest, CacheBusBindsRouterOnlyBeforeSubscribing )
{
    SW_EXPECT_LOG( "ServerBus.NoRouter" );
    sw::ManualClock         clock( sw::MonotonicMilliseconds{ 1000 } );
    sw::MemoryCacheDatabase database( clock );
    sw::MemoryCacheStore    store( &database );
    sw::CacheStoreRouter    router;
    router.initialize( store );
    sw::CacheStoreRouter otherRouter; // 묶기 거절만 본다(앞에 붙이지 않는다 — 앞 하나는 라우터 하나가 꺼낸다)

    sw::CacheServerBus bus( nullptr, kServerA );
    bus.subscribe( "test.late" );
    const uint8 arrPayload[] = { 1 };
    bus.publish( "test.late", arrPayload, 1 );

    SW_REQUIRE_TRUE( bus.linkRouter( &router ) );
    bus.subscribe( "test.late" );
    SW_EXPECT_FALSE( bus.linkRouter( &otherRouter ) ); // 구독이 라우터에 걸려 있다
    bus.publish( "test.late", arrPayload, 1 );
    (void)router.poll();

    sw::vector<sw::ServerBusMessage> listMessage;
    SW_REQUIRE_EQUAL( 1, bus.pollMessages( listMessage ) );
    SW_EXPECT_EQUAL( uint64( 1 ), ServerBusMessageTestAccess::getSequence( listMessage[0] ) ); // 라우터 없이 버린 발행은 순번을 쓰지 않았다
}

SW_TEST_FILE_END()
