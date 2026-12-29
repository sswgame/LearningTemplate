#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/String/DebugReplyLine.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNetEmulationTransport )

// 네트워크 흉내 — 지연 · 흔들림, 손실 · 중복 비율, 일부러 늦춘 패킷이 앞지르기를 당함, 대역폭 줄과 큐 넘침, 연결별 덮어쓰기, 깨짐(한 바이트), 꺼지면 그대로.
// 전역 변수(-gv_netEmu*)로 조건을 만드는 것은 EngineTest 의 NetClientServerTest 가 본다(전역 변수 표가 엔진에 있다).

using namespace sw;

namespace
{
    /** @brief 안을 보는 테스트 창구입니다(반사 개발 칸 · 개발 메서드). */
    struct NetEmulationTransportTestAccess
    {
        static constexpr const utf8* kEditLink = "editLink";
        static constexpr const utf8* kFindLink = "findLink";

        static constexpr const utf8* kMutexField             = "_mutex";
        static constexpr const utf8* kMapLinkField           = "_mapLink";
        static constexpr const utf8* kDefaultConditionsField = "_defaultConditions";
        static constexpr const utf8* kRemoveIdleLinkLocked   = "removeIdleLinkLocked";
        static constexpr const utf8* kListPendingField       = "_listPending";

        /** @brief 회선 상태를 들고 있는 목적지 수입니다. 덮어쓴 조건이 있거나 줄 선 패킷이 있는 곳만 든다. */
        static size_t getLinkCount( const NetEmulationTransport& transport )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( transport, kMutexField ) ) };
            return test::ReflectedFieldRead::readReference<unordered_map<NetAddress, NetEmulationTransport::LinkState>>( transport, kMapLinkField ).size();
        }
        static void clearConditions( NetEmulationTransport& self, const NetAddress& to )
        {
            scoped_lock<mutex>                       lock{ test::ReflectedFieldRead::edit<mutex>( self, kMutexField ) };
            NetEmulationTransport::LinkState* const pLink = test::ReflectedMethod<NetEmulationTransport::LinkState*( const NetAddress& )>::call( self, kEditLink, to );
            if ( pLink == nullptr )
                return; // 덮어쓴 적이 없다 — 이미 기본 조건이다
            pLink->_conditions = test::ReflectedFieldRead::edit<NetEmulationConditions>( self, kDefaultConditionsField );
            pLink->_bOverride  = SW_FALSE;
            test::ReflectedMethod<void( const NetAddress& )>::call( self, kRemoveIdleLinkLocked, to );
        }

        static NetEmulationConditions findConditions( const NetEmulationTransport& self, const NetAddress& to )
        {
            scoped_lock<mutex>                             lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            const NetEmulationTransport::LinkState* const pLink = test::ReflectedMethod<const NetEmulationTransport::LinkState*( const NetAddress& )>::call( self, kFindLink, to );
            return pLink != nullptr ? pLink->_conditions : test::ReflectedFieldRead::readReference<NetEmulationConditions>( self, kDefaultConditionsField );
        }

        static size_t getQueuedCount( const NetEmulationTransport& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            return test::ReflectedFieldRead::readReference<vector<NetEmulationTransport::Delayed>>( self, kListPendingField ).size();
        }
    };

    constexpr MonotonicNanoseconds kStart{}; ///< 테스트 시계의 기준점

    /** @brief 완벽한 루프백 위에 흉내를 씌운 보내는 쪽 · 받는 쪽입니다. */
    struct NetEmulationTestLink
    {
        LoopbackNetwork       _network;
        LoopbackNetwork::Transport*    _pSenderEndpoint{ _network.createEndpoint( 7000 ) };
        LoopbackNetwork::Transport*    _pReceiver{ _network.createEndpoint( 7001 ) };
        NetEmulationTransport _sender{ _pSenderEndpoint, 17u };

        /** @brief 시간을 넘기고 받은 패킷의 첫 바이트(일련번호)를 모읍니다. */
        void advance( MonotonicNanoseconds time, vector<int32>& outListReceived )
        {
            _sender.update( time );
            _network.deliverInFlight();
            NetAddress   from{};
            SecretBuffer buffer;
            while ( _pReceiver->receive( from, buffer ) )
            {
                const uint8* const pBytes = buffer.data();
                outListReceived.push_back( buffer.empty() ? -1 : static_cast<int32>( pBytes[0] ) | ( buffer.size() > 1 ? static_cast<int32>( pBytes[1] ) << 8 : 0 ) );
            }
        }

        bool sendNumbered( int32 number, int32 size = 2 )
        {
            vector<uint8> buffer( static_cast<size_t>( size ), 0 );
            buffer[0] = static_cast<uint8>( number & 0xFF );
            if ( size > 1 )
                buffer[1] = static_cast<uint8>( ( number >> 8 ) & 0xFF );
            return _sender.send( NetAddress::makeLoopback( 7001 ), buffer.data(), size );
        }
    };

    /** @brief @p buffer 에서 @p fill 과 다른 바이트 수입니다. */
    int32 countChangedBytes( const SecretBuffer& buffer, uint8 fill )
    {
        int32 count = 0;
        for ( size_t index = 0; index < buffer.size(); ++index )
        {
            count += buffer.data()[index] != fill ? 1 : 0;
        }
        return count;
    }
} // namespace

/**
 * @brief [NetEmulationTest] 조건이 꺼져 있으면 바로 넘기고, 지연이 있으면 그 시간이 지나야 닿는다(흔들림 범위 안)
 */
SW_TEST_CASE( NetEmulationTest, LatencyHoldsPacketsUntilTheirTime )
{
    NetEmulationTestLink link;
    vector<int32>        listReceived;
    SW_REQUIRE_TRUE( link.sendNumbered( 1 ) );
    link.advance( kStart, listReceived );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReceived.size() ); // 꺼져 있으면 그대로

    NetEmulationConditions conditions;
    conditions._latency = Duration::fromSeconds( 0.1 );
    conditions._jitter  = Duration::fromSeconds( 0.02 );
    link._sender.setDefaultConditions( conditions );
    listReceived.clear();
    for ( int32 number = 0; number < 20; ++number )
    {
        SW_REQUIRE_TRUE( link.sendNumbered( number ) );
    }
    link.advance( kStart + Duration::fromMilliseconds( 79 ), listReceived );
    SW_EXPECT_TRUE( listReceived.empty() ); // 지연 − 흔들림 전에는 아무것도 없다
    link.advance( kStart + Duration::fromMilliseconds( 121 ), listReceived );
    SW_EXPECT_EQUAL( size_t( 20 ), listReceived.size() );
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getQueuedCount( link._sender ) );
}

/**
 * @brief [NetEmulationTest] 손실 · 중복은 정한 비율 근처로 일어나고(씨앗 고정), 순서를 뒤바꾼 패킷은 뒤 패킷에게 앞지르기를 당한다
 */
SW_TEST_CASE( NetEmulationTest, LossDuplicationAndReorderingFollowTheRates )
{
    NetEmulationTestLink   link;
    NetEmulationConditions conditions;
    conditions._latency       = Duration::fromSeconds( 0.01 );
    conditions._lossRate      = 0.2f;
    conditions._duplicateRate = 0.1f;
    conditions._reorderRate   = 0.1f;
    conditions._reorderDelay  = Duration::fromSeconds( 0.05 );
    link._sender.setDefaultConditions( conditions );

    vector<int32>        listReceived;
    MonotonicNanoseconds time = kStart;
    for ( int32 number = 0; number < 2000; ++number )
    {
        SW_REQUIRE_TRUE( link.sendNumbered( number ) );
        time += Duration::fromMilliseconds( 1 );
        link.advance( time, listReceived );
    }
    link.advance( time + Duration::fromSeconds( 1 ), listReceived );

    const NetEmulationTransport::Stats stats = link._sender.getStats();
    SW_EXPECT_TRUE( 300u <= stats._droppedCount && stats._droppedCount <= 500u );       // 20 % ± 5 %
    SW_EXPECT_TRUE( 110u <= stats._duplicatedCount && stats._duplicatedCount <= 210u ); // 남은 1600 의 10 %
    SW_EXPECT_TRUE( stats._reorderedCount > 100u );
    SW_EXPECT_EQUAL( size_t( stats._sentCount ), listReceived.size() );
    int32 inversionCount = 0;
    for ( size_t index = 1; index < listReceived.size(); ++index )
    {
        inversionCount += listReceived[index] < listReceived[index - 1] ? 1 : 0;
    }
    SW_EXPECT_TRUE( inversionCount > 50 ); // 늦춘 패킷이 뒤에 닿는다
}

/**
 * @brief [NetEmulationTest] 대역폭 상한은 큰 패킷 줄을 회선 속도대로 흘리고 큐가 넘치면 버린다 · 연결 하나만 덮어쓸 수 있다
 */
SW_TEST_CASE( NetEmulationTest, BandwidthQueuesPerLinkAndOverridesOneConnection )
{
    NetEmulationTestLink   link;
    NetEmulationConditions slow;
    slow._bandwidthBytesPerSecond = 5000;
    slow._maxQueuedBytes          = 8000;
    link._sender.setConditions( NetAddress::makeLoopback( 7001 ), slow );
    SW_EXPECT_EQUAL( 5000, NetEmulationTransportTestAccess::findConditions( link._sender, NetAddress::makeLoopback( 7001 ) )._bandwidthBytesPerSecond );
    SW_EXPECT_EQUAL( 0, NetEmulationTransportTestAccess::findConditions( link._sender, NetAddress::makeLoopback( 7999 ) )._bandwidthBytesPerSecond );

    for ( int32 number = 0; number < 10; ++number )
    {
        SW_REQUIRE_TRUE( link.sendNumbered( number, 1000 ) );
    }
    // 8000 바이트가 큐 상한 — 여덟이 줄을 서고 둘은 버린다.
    SW_EXPECT_EQUAL( uint64( 2 ), link._sender.getStats()._queueDropCount );
    vector<int32> listReceived;
    link.advance( kStart + Duration::fromMilliseconds( 950 ), listReceived );
    SW_EXPECT_EQUAL( size_t( 4 ), listReceived.size() ); // 1000 바이트 / 5000 B/s = 0.2 s 마다 하나
    link.advance( kStart + Duration::fromMilliseconds( 1610 ), listReceived );
    SW_EXPECT_EQUAL( size_t( 8 ), listReceived.size() );

    // 덮어쓰기를 풀면 기본(꺼짐)이다.
    NetEmulationTransportTestAccess::clearConditions( link._sender, NetAddress::makeLoopback( 7001 ) );
    SW_EXPECT_FALSE( NetEmulationTransportTestAccess::findConditions( link._sender, NetAddress::makeLoopback( 7001 ) ).isActive() );
}

/**
 * @brief [NetEmulationTest] 회선 상태는 덮어쓴 조건이나 줄 선 패킷이 있는 목적지만 든다 — 그대로 넘긴 목적지와 줄이 빈 목적지는 남기지 않는다
 * @details 남기면 한 번이라도 보낸 주소(위조 주소로 가는 답 포함)가 모두 쌓이고, 목록이던 때는 보낼 때마다 그 수만큼 훑었다.
 */
SW_TEST_CASE( NetEmulationTest, LinkStateIsKeptOnlyWhileADestinationNeedsIt )
{
    NetEmulationTestLink link;
    const uint8          byte = 1;
    for ( uint16 port = 8000; port < 8100; ++port ) // 조건이 꺼져 있으면 목적지가 몇이든 칸을 만들지 않는다
    {
        SW_REQUIRE_TRUE( link._sender.send( NetAddress::makeLoopback( port ), &byte, 1 ) );
    }
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) );

    NetEmulationConditions conditions;
    conditions._latency = Duration::fromMilliseconds( 50 );
    link._sender.setDefaultConditions( conditions );
    for ( uint16 port = 8000; port < 8100; ++port )
    {
        SW_REQUIRE_TRUE( link._sender.send( NetAddress::makeLoopback( port ), &byte, 1 ) );
    }
    SW_EXPECT_EQUAL( size_t( 100 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) ); // 줄 선 동안은 든다
    SW_EXPECT_EQUAL( size_t( 100 ), NetEmulationTransportTestAccess::getQueuedCount( link._sender ) );
    link._sender.update( kStart + Duration::fromMilliseconds( 60 ) );
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getQueuedCount( link._sender ) );
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) ); // 줄이 비면 지운다

    // 덮어쓴 목적지는 줄이 비어도 남는다. 덮어쓰기를 풀면 기본 조건으로 돌아가고, 줄 선 패킷이 나간 뒤에 지운다.
    const NetAddress       slowAddress = NetAddress::makeLoopback( 8000 );
    NetEmulationConditions slow;
    slow._latency = Duration::fromMilliseconds( 200 );
    link._sender.setConditions( slowAddress, slow );
    SW_EXPECT_EQUAL( size_t( 1 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) );
    SW_REQUIRE_TRUE( link._sender.send( slowAddress, &byte, 1 ) );
    NetEmulationTransportTestAccess::clearConditions( link._sender, slowAddress );
    SW_EXPECT_EQUAL( size_t( 1 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) );
    SW_EXPECT_TRUE( NetEmulationTransportTestAccess::findConditions( link._sender, slowAddress )._latency == conditions._latency );
    link._sender.update( kStart + Duration::fromMilliseconds( 300 ) );
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getQueuedCount( link._sender ) );
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) );

    NetEmulationTransportTestAccess::clearConditions( link._sender, NetAddress::makeLoopback( 8001 ) ); // 덮어쓴 적 없는 목적지를 풀어도 칸을 만들지 않는다
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) );

    // 큐 상한이 패킷을 버리면 줄 선 것이 없다 — 칸도 남기지 않는다.
    conditions._maxQueuedBytes = 1;
    link._sender.setDefaultConditions( conditions );
    const uint8 arrTwoBytes[2]{ 1, 2 };
    SW_REQUIRE_TRUE( link._sender.send( NetAddress::makeLoopback( 8002 ), arrTwoBytes, 2 ) );
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getQueuedCount( link._sender ) );
    SW_EXPECT_EQUAL( size_t( 0 ), NetEmulationTransportTestAccess::getLinkCount( link._sender ) );
}

/**
 * @brief [NetEmulationTest] 깨짐은 정한 비율 근처로 패킷마다 한 바이트를 뒤집어 넘기고(버리지 않는다) 그 수를 센다 — 받는 쪽 체크섬 테스트가 이것을 쓴다
 */
SW_TEST_CASE( NetEmulationTest, CorruptionFlipsOneBytePerPacket )
{
    constexpr int32        kPacketCount = 2000;
    constexpr int32        kPacketSize  = 16;
    constexpr uint8        kFill        = 0x11;
    NetEmulationTestLink   link;
    NetEmulationConditions conditions;
    conditions._latency     = Duration::fromSeconds( 0.01 );
    conditions._corruptRate = 0.1f;
    SW_EXPECT_TRUE( conditions.isActive() );
    link._sender.setDefaultConditions( conditions );

    const vector<uint8>  packet( static_cast<size_t>( kPacketSize ), kFill );
    SecretBuffer         received;
    NetAddress           from{};
    int32                receivedCount  = 0;
    int32                corruptedCount = 0;
    int32                manyByteCount  = 0;
    MonotonicNanoseconds time           = kStart;
    for ( int32 frame = 0; frame < kPacketCount + 20; ++frame )
    {
        if ( frame < kPacketCount )
            SW_REQUIRE_TRUE( link._sender.send( NetAddress::makeLoopback( 7001 ), packet.data(), kPacketSize ) );
        time += Duration::fromMilliseconds( 1 );
        link._sender.update( time );
        while ( link._pReceiver->receive( from, received ) )
        {
            const int32 changedCount = countChangedBytes( received, kFill );
            ++receivedCount;
            corruptedCount += changedCount == 1 ? 1 : 0;
            manyByteCount += changedCount > 1 ? 1 : 0;
        }
    }
    const NetEmulationTransport::Stats stats = link._sender.getStats();
    SW_EXPECT_EQUAL( kPacketCount, receivedCount ); // 깨진 패킷도 버리지 않는다
    SW_EXPECT_EQUAL( uint64( 0 ), stats._droppedCount );
    SW_EXPECT_TRUE( 150u <= stats._corruptedCount && stats._corruptedCount <= 250u ); // 10 % ± 2.5 %
    SW_EXPECT_EQUAL( static_cast<int32>( stats._corruptedCount ), corruptedCount );
    SW_EXPECT_EQUAL( 0, manyByteCount ); // 한 패킷에 한 바이트만
}

/**
 * @brief [NetEmulationTest] 키-값 덮어쓰기는 틀리면 아무것도 바꾸지 않는다(회선 조절의 개발 명령 · 에디터 패널이 쓴다). 이름 있는 프리셋은 Engine 의 표다(`NetEmulationPresetTableTest`)
 */
SW_TEST_CASE( NetEmulationTest, OverridesMakeConditions )
{
    const expected<NetEmulationConditions> overridden = NetEmulationConditions::parseOverrides( "latency=80  jitter=20 lossPercent=5 bandwidthKBps=256", NetEmulationConditions{} );
    SW_REQUIRE_TRUE( overridden.has_value() );
    SW_EXPECT_NEAR( overridden->_latency.toSeconds(), 0.08, 1.0e-9 );
    SW_EXPECT_NEAR( overridden->_jitter.toSeconds(), 0.02, 1.0e-9 );
    SW_EXPECT_NEAR( overridden->_lossRate, 0.05f, 1.0e-6f );
    SW_EXPECT_EQUAL( overridden->_bandwidthBytesPerSecond, 256 * 1024 );
    const expected<NetEmulationConditions> unknownKey = NetEmulationConditions::parseOverrides( "latency=10 pingMs=5", *overridden );
    SW_REQUIRE_FALSE( unknownKey.has_value() );
    SW_EXPECT_TRUE( unknownKey.error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( StringUtil::startsWith( unknownKey.error().detail(), "pingMs (" ) );        // 대상은 그 키
    SW_EXPECT_TRUE( unknownKey.error().detail().find( "bandwidthKBps" ) != string_view::npos ); // 받는 키는 칸 표에서 적는다
    SW_EXPECT_FALSE( NetEmulationConditions::parseOverrides( "lossPercent=-1", *overridden ).has_value() );
}

/**
 * @brief [NetEmulationTest] 칸의 범위를 넘는 덮어쓰기(int32 바이트를 넘는 회선 속도 · 무한 · 나노초를 넘는 지연)는 거절한다
 * @details 고치기 전에는 3000000 KB/s 를 int32 로 바꿔(정의되지 않은 동작) 받아들였고 `inf` 도 0 이상이라 통과했다.
 */
SW_TEST_CASE( NetEmulationTest, OverridesOutOfRangeAreRefused )
{
    const NetEmulationConditions base;
    SW_EXPECT_FALSE( NetEmulationConditions::parseOverrides( "bandwidthKBps=3000000", base ).has_value() );
    SW_EXPECT_FALSE( NetEmulationConditions::parseOverrides( "latency=inf", base ).has_value() );
    SW_EXPECT_FALSE( NetEmulationConditions::parseOverrides( "jitter=1e30", base ).has_value() );
    const expected<NetEmulationConditions> fastest = NetEmulationConditions::parseOverrides( "bandwidthKBps=2097151", base ); // int32 안의 가장 큰 KB/s
    SW_REQUIRE_TRUE( fastest.has_value() );
    SW_EXPECT_EQUAL( fastest->_bandwidthBytesPerSecond, 2097151 * 1024 );
}

/**
 * @brief [NetEmulationTest] 덮어쓰기 글을 만들어 다시 읽으면 같은 조건이다 — 에디터 회선 조절이 보내는 글과 개발 명령이 읽는 글이 한 정의를 쓴다
 */
SW_TEST_CASE( NetEmulationTest, OverrideTextRoundTrips )
{
    NetEmulationConditions lte;
    lte._latency                 = Duration::fromSeconds( 0.035 );
    lte._jitter                  = Duration::fromSeconds( 0.015 );
    lte._lossRate                = 0.01f;
    lte._reorderRate             = 0.005f;
    lte._bandwidthBytesPerSecond = 1024 * 1024;
    NetEmulationConditions lossy;
    lossy._latency       = Duration::fromSeconds( 0.08 );
    lossy._lossRate      = 0.05f;
    lossy._duplicateRate = 0.01f;
    for ( const NetEmulationConditions& preset : { NetEmulationConditions{}, lte, lossy } )
    {
        const string           text = preset.makeOverrideText();
        NetEmulationConditions base;
        base._latency                                 = Duration::fromSeconds( 9.0 ); // 글이 모든 키를 써서 앞 상태를 덮는지 본다
        const expected<NetEmulationConditions> result = NetEmulationConditions::parseOverrides( text, base );
        SW_REQUIRE_TRUE_MSG( result.has_value(), text.c_str() );
        const NetEmulationConditions& parsed = *result;
        SW_EXPECT_NEAR( parsed._latency.toSeconds(), preset._latency.toSeconds(), 1.0e-6 );
        SW_EXPECT_NEAR( parsed._jitter.toSeconds(), preset._jitter.toSeconds(), 1.0e-6 );
        SW_EXPECT_NEAR( parsed._lossRate, preset._lossRate, 1.0e-5f );
        SW_EXPECT_NEAR( parsed._duplicateRate, preset._duplicateRate, 1.0e-5f );
        SW_EXPECT_NEAR( parsed._reorderRate, preset._reorderRate, 1.0e-5f );
        SW_EXPECT_EQUAL( parsed._bandwidthBytesPerSecond, preset._bandwidthBytesPerSecond );
    }
    SW_EXPECT_EQUAL( lte.makeOverrideText(), string( "latency=35 jitter=15 lossPercent=1 duplicatePercent=0 reorderPercent=0.5 bandwidthKBps=1024" ) );
}

/**
 * @brief [NetEmulationTest] 보고 줄은 로그 꼬리표 · 명령 메아리 뒤에 있어도 읽히고, 머리가 없거나 값이 숫자가 아니면 읽지 않는다
 */
SW_TEST_CASE( NetEmulationTest, ReportLineRoundTripsThroughALogLine )
{
    NetEmulationReport report;
    report._connectionCount     = 2;
    report._sentPacketCount     = 1200;
    report._droppedPacketCount  = 360;
    report._resentMessageCount  = 41;
    report._measuredLossPercent = 29.5f;
    report._rttMilliseconds     = 12.25f;
    StringBuilder<constant::buffer::kMax1024> lineBuilder;
    lineBuilder.appendFormat( "[12:00:01.234] [Info] [DevConsole] > net.emulation stats : %#", report.makeLine() );
    const string_view line = lineBuilder.view();

    NetEmulationReport parsed;
    SW_REQUIRE_TRUE( NetEmulationReport::tryParseLine( line, parsed ) );
    SW_EXPECT_EQUAL( parsed._connectionCount, 2 );
    SW_EXPECT_EQUAL( parsed._sentPacketCount, uint64{ 1200 } );
    SW_EXPECT_EQUAL( parsed._droppedPacketCount, uint64{ 360 } );
    SW_EXPECT_EQUAL( parsed._resentMessageCount, uint64{ 41 } );
    SW_EXPECT_NEAR( parsed._measuredLossPercent, 29.5f, 1.0e-4f );
    SW_EXPECT_NEAR( parsed._rttMilliseconds, 12.25f, 1.0e-4f );

    NetEmulationReport untouched;
    untouched._resentMessageCount = 7;
    SW_EXPECT_FALSE( NetEmulationReport::tryParseLine( "net session: Client, connected 1", untouched ) );
    fixed_string<constant::buffer::kMax128> brokenLine;
    formatstring( brokenLine, "%# resent=many", NetEmulationReport::kLinePrefix );
    SW_EXPECT_FALSE( NetEmulationReport::tryParseLine( brokenLine.view(), untouched ) );
    SW_EXPECT_EQUAL( untouched._resentMessageCount, uint64{ 7 } );
}

/**
 * @brief [NetEmulationTest] 끊김(스파이크)은 그 시간 동안 보내는 것을 모두 버리고, 끝나면 다시 그대로 보낸다
 */
SW_TEST_CASE( NetEmulationTest, OutageDropsEverythingUntilItEnds )
{
    NetEmulationTestLink link;
    vector<int32>        listReceived;
    link._sender.update( kStart + Duration::fromSeconds( 1 ) );
    link._sender.startOutage( Duration::fromMilliseconds( 500 ) );
    SW_EXPECT_TRUE( link._sender.isInOutage() );
    for ( int32 number = 0; number < 10; ++number )
    {
        SW_REQUIRE_TRUE( link.sendNumbered( number ) ); // 보내는 쪽은 모른다
    }
    link.advance( kStart + Duration::fromMilliseconds( 1200 ), listReceived );
    SW_EXPECT_TRUE( listReceived.empty() );
    link.advance( kStart + Duration::fromMilliseconds( 1500 ), listReceived ); // 끊김이 끝났다
    SW_EXPECT_FALSE( link._sender.isInOutage() );
    SW_REQUIRE_TRUE( link.sendNumbered( 42 ) );
    link.advance( kStart + Duration::fromMilliseconds( 1500 ), listReceived );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReceived.size() );
    SW_EXPECT_EQUAL( 42, listReceived[0] );
    SW_EXPECT_EQUAL( uint64( 10 ), link._sender.getStats()._outageDroppedCount );
}

/**
 * @brief [NetEmulationTest] 받는 쪽 조건은 받은 패킷을 그 지연만큼 붙잡았다 넘기고, 손실 비율만큼 버린다(올림 · 내림을 따로 나쁘게 한다)
 */
SW_TEST_CASE( NetEmulationTest, IncomingConditionsDelayAndDropReceivedPackets )
{
    NetEmulationTestLink   link;
    NetEmulationTransport  receiver{ link._pReceiver, 29u };
    NetEmulationConditions incoming;
    incoming._latency = Duration::fromSeconds( 0.1 );
    receiver.setIncomingConditions( incoming );
    for ( int32 number = 0; number < 5; ++number )
    {
        SW_REQUIRE_TRUE( link.sendNumbered( number ) );
    }
    link._sender.update( kStart );
    link._network.deliverInFlight();
    NetAddress   from{};
    SecretBuffer buffer;
    receiver.update( kStart );
    SW_EXPECT_FALSE( receiver.receive( from, buffer ) ); // 받았지만 붙잡고 있다
    receiver.update( kStart + Duration::fromMilliseconds( 99 ) );
    SW_EXPECT_FALSE( receiver.receive( from, buffer ) );
    receiver.update( kStart + Duration::fromMilliseconds( 100 ) );
    int32 receivedCount = 0;
    int32 lastNumber    = -1;
    while ( receiver.receive( from, buffer ) )
    {
        SW_EXPECT_TRUE( buffer.data()[0] > lastNumber || lastNumber < 0 ); // 흔들림이 없으면 도착 순서 그대로
        lastNumber = buffer.data()[0];
        ++receivedCount;
    }
    SW_EXPECT_EQUAL( 5, receivedCount );

    incoming           = NetEmulationConditions{};
    incoming._lossRate = 0.5f;
    receiver.setIncomingConditions( incoming );
    constexpr int32 kPacketCount = 1000;
    for ( int32 number = 0; number < kPacketCount; ++number )
    {
        SW_REQUIRE_TRUE( link.sendNumbered( number ) );
    }
    link._sender.update( kStart + Duration::fromSeconds( 1 ) );
    link._network.deliverInFlight();
    receiver.update( kStart + Duration::fromSeconds( 1 ) );
    receivedCount = 0;
    while ( receiver.receive( from, buffer ) )
    {
        ++receivedCount;
    }
    SW_EXPECT_TRUE( 400 <= receivedCount && receivedCount <= 600 ); // 50 % ± 10 %
    SW_EXPECT_EQUAL( static_cast<uint64>( kPacketCount - receivedCount ), receiver.getStats()._incomingDroppedCount );
}

/**
 * @brief [NetEmulationTest] 받는 줄은 도착 순서가 아니라 전할 때 순서로 넘긴다(뒤에 왔어도 지연이 짧으면 먼저 나온다)
 */
SW_TEST_CASE( NetEmulationTest, IncomingDeliversByDueTimeNotArrival )
{
    NetEmulationTestLink   link;
    NetEmulationTransport  receiver{ link._pReceiver, 31u };
    NetEmulationConditions incoming;
    NetAddress             from{};
    SecretBuffer           buffer;
    receiver.update( kStart );
    const int32 arrLatencyMilliseconds[] = { 100, 10, 50 };
    for ( int32 number = 0; number < 3; ++number )
    {
        incoming._latency = Duration::fromMilliseconds( arrLatencyMilliseconds[number] );
        receiver.setIncomingConditions( incoming );
        SW_REQUIRE_TRUE( link.sendNumbered( number ) );
        link._sender.update( kStart );
        link._network.deliverInFlight();
        SW_EXPECT_FALSE( receiver.receive( from, buffer ) ); // 줄에 세운다
    }
    receiver.update( kStart + Duration::fromMilliseconds( 100 ) );
    for ( const int32 expected : { 1, 2, 0 } )
    {
        SW_REQUIRE_TRUE( receiver.receive( from, buffer ) );
        SW_EXPECT_EQUAL( expected, static_cast<int32>( buffer.data()[0] ) );
    }
    SW_EXPECT_FALSE( receiver.receive( from, buffer ) );
}

/**
 * @brief [NetEmulationBenchTest] 받는 쪽 조건으로 늦춘 데이터그램 N 개를 비우는 비용입니다. 값을 로그(`NetEmulationBenchTest.IncomingReceiveCost`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=NetEmulationBenchTest.*` 5 번, 중앙값. 받는 줄은 전할 때 최소 힙이라 N 이 두 배면 비용은 두 배 남짓이어야 한다.
 */
SW_TEST_CASE( NetEmulationBenchTest, IncomingReceiveCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    for ( const int32 packetCount : { 500, 1000, 2000, 4000 } )
    {
        NetEmulationTestLink   link;
        NetEmulationTransport  receiver{ link._pReceiver, 31u };
        NetEmulationConditions incoming;
        incoming._latency = Duration::fromMilliseconds( 50 );
        incoming._jitter  = Duration::fromMilliseconds( 40 ); // 순서가 섞여 줄의 가운데에서 꺼낸다
        receiver.setIncomingConditions( incoming );
        for ( int32 number = 0; number < packetCount; ++number )
        {
            SW_REQUIRE_TRUE( link.sendNumbered( number ) );
        }
        link._sender.update( kStart );
        link._network.deliverInFlight();
        receiver.update( kStart );
        NetAddress   from{};
        SecretBuffer buffer;
        SW_EXPECT_FALSE( receiver.receive( from, buffer ) ); // 모두 받아 줄에 세운다
        receiver.update( kStart + Duration::fromSeconds( 1 ) );
        const Stopwatch receiveWatch;
        int32           receivedCount = 0;
        while ( receiver.receive( from, buffer ) )
        {
            ++receivedCount;
        }
        SW_LOG_INFO_ID( "NetEmulationBenchTest.IncomingReceiveCost", "NetEmulationTransport 받는 줄 비우기: 데이터그램 %# 개에 %# ns", packetCount, receiveWatch.getElapsed().toNanoseconds() );
        SW_EXPECT_EQUAL( packetCount, receivedCount );
    }
}

/**
 * @brief [NetEmulationTransportTest] 회선 흉내 보고 줄은 값이 커도 상한 안이고 잘림 표시 없이 되읽힌다
 */
SW_TEST_CASE( NetEmulationTransportTest, TheEmulationReportLineStaysWithinTheLimit )
{
    NetEmulationReport report;
    report._sentPacketCount     = std::numeric_limits<uint64>::max();
    report._droppedPacketCount  = std::numeric_limits<uint64>::max();
    report._resentMessageCount  = std::numeric_limits<uint64>::max();
    report._measuredLossPercent = 100.0f;
    report._rttMilliseconds     = 1.0e9f;
    report._connectionCount     = 1000;
    const string line           = report.makeLine();
    SW_EXPECT_TRUE( DebugReplyLine::canFit( line.size() ) );
    SW_EXPECT_TRUE( line.find( DebugReplyLine::kTruncatedMarker ) == string::npos );
    NetEmulationReport parsed;
    SW_EXPECT_TRUE( NetEmulationReport::tryParseLine( line, parsed ) );
}

SW_TEST_FILE_END()
