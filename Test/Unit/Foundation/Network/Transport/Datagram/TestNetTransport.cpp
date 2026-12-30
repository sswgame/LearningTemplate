#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Log/Logger.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Network/Transport/Datagram/UDPNetTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNetTransport )

// 전송 — 실제 UDP 소켓(포트 0 · 시한 있는 대기), 주소 풀기, 루프백 망의 배달 순서.

using namespace sw;

namespace
{
    /** @struct NetAddressTestAccess @brief `NetAddress` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetAddressTestAccess
    {
        static constexpr const utf8* kIsPrivate = "isPrivate";

        static constexpr bool isPrivate( const NetAddress& self ) { return test::ReflectedMethod<bool()>::call( self, kIsPrivate ); }
    };

    /** @brief @p tryReceive 가 참이 될 때까지 소켓이 읽을 것을 가질 때마다 다시 부릅니다(최대 5 초 — 고정 시간을 자지 않는다). */
    template <typename FTryReceive>
    bool receiveUDPTestDatagramWithin( INetTransport& transport, FTryReceive&& tryReceive )
    {
        const Deadline deadline = Deadline::after( ClockReference::realTime(), Duration::fromMilliseconds( 5000 ) );
        while ( tryReceive() == false )
        {
            if ( deadline.isExpired() )
                return false;
            (void)transport.waitForReceive( Duration::fromMilliseconds( 50 ) ); // 데이터그램이 오면 바로 깬다 — 결과는 다음 tryReceive 가 본다
        }
        return true;
    }

    /** @brief 제 대기 수단이 없는 전송입니다 — 기본 `waitForReceive` · `wake` 를 그대로 쓴다. */
    class IdleTestTransport final : public INetTransport
    {
    public:
        [[nodiscard]] bool send( const NetAddress& /*to*/, const uint8* /*pData*/, int32 /*size*/ ) override { return false; }
        [[nodiscard]] bool receive( NetAddress& /*outFrom*/, SecretBuffer& /*outBuffer*/ ) override { return false; }
        NetAddress         getLocalAddress() const override { return NetAddress{}; }
    };
} // namespace

SW_TEST_CASE( NetTransportTest, UDPTransportSendsDatagramsOverLocalhost )
{
    UDPNetTransport server;
    UDPNetTransport client;
    SW_REQUIRE_TRUE( server.open( 0, true ) );
    SW_REQUIRE_TRUE( client.open( 0, true ) );
    const NetAddress serverAddress = server.getLocalAddress();
    SW_EXPECT_TRUE( serverAddress._port != 0 );
    const uint8 arrData[5] = { 1, 2, 3, 4, 5 };
    SW_REQUIRE_TRUE( client.send( serverAddress, arrData, 5 ) );
    NetAddress   from{};
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( receiveUDPTestDatagramWithin( server, [&]()
    { return server.receive( from, buffer ); } ) );
    SW_EXPECT_EQUAL( 5, static_cast<int32>( buffer.size() ) );
    SW_EXPECT_EQUAL( 5, buffer.data()[4] );
    SW_EXPECT_EQUAL( static_cast<int32>( client.getLocalAddress()._port ), static_cast<int32>( from._port ) );
    SW_EXPECT_FALSE( server.receive( from, buffer ) );

    // 닫힌 포트로 보낸 뒤에도 받기가 계속된다 — Windows 는 돌아온 ICMP "포트 닿지 않음" 을 다음 recvfrom 의 WSAECONNRESET 으로 알린다.
    NetAddress closedAddress{};
    {
        UDPNetTransport closed;
        SW_REQUIRE_TRUE( closed.open( 0, true ) );
        closedAddress = closed.getLocalAddress();
    }
    SW_REQUIRE_TRUE( client.send( closedAddress, arrData, 5 ) );
    (void)client.waitForReceive( Duration::fromMilliseconds( 20 ) ); // 돌아올 ICMP 를 잠깐 기다린다(오면 바로 깬다) — 와도 안 와도 아래 받기는 성공해야 한다
    SW_REQUIRE_TRUE( server.send( client.getLocalAddress(), arrData, 3 ) );
    SW_REQUIRE_TRUE( receiveUDPTestDatagramWithin( client, [&]()
    { return client.receive( from, buffer ); } ) );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( buffer.size() ) );
    SW_EXPECT_EQUAL( static_cast<int32>( serverAddress._port ), static_cast<int32>( from._port ) );

    // 일괄 보내기 · 받기 — 크기가 맞지 않는 데이터그램은 손실로 세고, 나머지는 보낸 순서대로 도착한다.
    NetDatagramView arrView[3];
    const uint8     arrBig[kNetMaxPacketSize + 1]{};
    arrView[0] = NetDatagramView{ serverAddress, 5, arrData };
    arrView[1] = NetDatagramView{ serverAddress, kNetMaxPacketSize + 1, arrBig }; // 한도 초과 — 손실
    arrView[2] = NetDatagramView{ serverAddress, 3, arrData };
    SW_EXPECT_EQUAL( 2, client.sendBatch( arrView, 3 ) );
    NetReceivedDatagram arrReceived[8];
    int32               batchReceived = 0;
    (void)receiveUDPTestDatagramWithin( server, [&]()
    {
        batchReceived += server.receiveBatch( arrReceived + batchReceived, 8 - batchReceived );
        return batchReceived >= 2;
    } ); // 결과는 아래 단언이 본다
    SW_REQUIRE_EQUAL( 2, batchReceived );
    SW_EXPECT_EQUAL( 5, static_cast<int32>( arrReceived[0]._buffer.size() ) );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( arrReceived[1]._buffer.size() ) );
    SW_EXPECT_EQUAL( static_cast<int32>( client.getLocalAddress()._port ), static_cast<int32>( arrReceived[1]._from._port ) );
    SW_EXPECT_EQUAL( 0, server.receiveBatch( arrReceived, 8 ) );

    // 묶음 가운데 하나를 운영체제가 거절해도 그것만 손실이고 뒤의 데이터그램은 간다. 거절은 SO_BROADCAST 없는 소켓의 브로드캐스트다(Windows WSAEACCES, Linux EACCES).
    // 포트 0 은 Windows sendto 가 받아 버려 거절 경로를 지나지 않는다.
    arrView[1] = NetDatagramView{ NetAddress::make( 255, 255, 255, 255, serverAddress._port ), 4, arrData };
    SW_EXPECT_EQUAL( 2, client.sendBatch( arrView, 3 ) );
    batchReceived = 0;
    (void)receiveUDPTestDatagramWithin( server, [&]()
    {
        batchReceived += server.receiveBatch( arrReceived + batchReceived, 8 - batchReceived );
        return batchReceived >= 2;
    } ); // 결과는 아래 단언이 본다
    SW_REQUIRE_EQUAL( 2, batchReceived );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( arrReceived[1]._buffer.size() ) );

    NetAddress parsed{};
    SW_EXPECT_TRUE( NetAddress::parse( "10.0.0.7:7777", 1, parsed ) );
    SW_EXPECT_TRUE( parsed == NetAddress::make( 10, 0, 0, 7, 7777 ) );
    SW_EXPECT_TRUE( parsed.toString() == "10.0.0.7:7777" );
    SW_EXPECT_TRUE( NetAddress::make( 203, 0, 113, 77, 7777 ).toMaskedString() == "203.0.113.x" ); // 로그용 — 마지막 옥텟과 포트를 가린다
    SW_EXPECT_TRUE( NetAddress::parse( "192.168.1.2", 3000, parsed ) && parsed._port == 3000 );
    SW_EXPECT_FALSE( NetAddress::parse( "300.1.1.1:5", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( "1.2.3", 1, parsed ) );
}

SW_TEST_CASE( NetTransportTest, ResolveAddressReadsNumbersAndAsksTheResolverForNames )
{
    // 점 넷 숫자는 해석기를 거치지 않고, 이름은 운영체제 해석기(hosts 파일 포함)로 푼다. 풀리지 않거나 포트가 깨지면 false — 다른 주소로 대신하지 않는다.
    NetAddress resolved{};
    SW_EXPECT_TRUE( PlatformSocketUtil::tryResolveAddress( "10.0.0.7:7777", 1, resolved ) );
    SW_EXPECT_TRUE( resolved == NetAddress::make( 10, 0, 0, 7, 7777 ) );
    SW_EXPECT_TRUE( PlatformSocketUtil::tryResolveAddress( "localhost:6380", 1, resolved ) );
    SW_EXPECT_TRUE( resolved == NetAddress::makeLoopback( 6380 ) );
    SW_EXPECT_TRUE( PlatformSocketUtil::tryResolveAddress( "localhost", 6379, resolved ) && resolved._port == 6379 );
    SW_EXPECT_FALSE( PlatformSocketUtil::tryResolveAddress( "localhost:70000", 1, resolved ) );
    SW_EXPECT_FALSE( PlatformSocketUtil::tryResolveAddress( ":7777", 1, resolved ) );
    SW_EXPECT_FALSE( PlatformSocketUtil::tryResolveAddress( "no-such-host.invalid:7777", 1, resolved ) );
}

/**
 * @brief [NetTransportTest] 루프백 망은 회선을 나쁘게 하지 않는다 — 보낸 순서대로 다음 `update` 에 배달하고, 받을 엔드포인트가 없는 패킷은 버린 수로 센다
 */
SW_TEST_CASE( NetTransportTest, LoopbackDeliversInSendOrderOnNextUpdate )
{
    LoopbackNetwork    network;
    LoopbackNetwork::Transport* pSender   = network.createEndpoint( 7000 );
    LoopbackNetwork::Transport* pReceiver = network.createEndpoint( 7001 );
    SW_REQUIRE_NOT_NULL( pSender );
    SW_REQUIRE_NOT_NULL( pReceiver );
    SW_EXPECT_NULL( network.createEndpoint( 7001 ) ); // 한 포트에 엔드포인트 하나
    for ( uint8 number = 0; number < 5; ++number )
    {
        SW_REQUIRE_TRUE( pSender->send( NetAddress::makeLoopback( 7001 ), &number, 1 ) );
    }
    const uint8 orphan = 9;
    SW_REQUIRE_TRUE( pSender->send( NetAddress::makeLoopback( 7999 ), &orphan, 1 ) ); // 받을 엔드포인트가 없다

    NetAddress   from{};
    SecretBuffer buffer;
    SW_EXPECT_FALSE( pReceiver->receive( from, buffer ) ); // 다음 update 까지는 날아가는 중
    pReceiver->update( MonotonicNanoseconds{} );           // 어느 엔드포인트의 update 든 망 전체를 배달한다
    for ( uint8 number = 0; number < 5; ++number )
    {
        SW_REQUIRE_TRUE( pReceiver->receive( from, buffer ) );
        SW_EXPECT_TRUE( from == NetAddress::makeLoopback( 7000 ) );
        SW_EXPECT_EQUAL( static_cast<int32>( number ), static_cast<int32>( buffer.data()[0] ) );
    }
    SW_EXPECT_FALSE( pReceiver->receive( from, buffer ) ); // 닫힌 포트로 보낸 것은 버려졌다
}

/**
 * @brief [NetTransportTest] 루프백 엔드포인트의 대기는 그 주소로 보낸 패킷 · `wake` 로 돌아오고, 잠들기 전에 온 것도 잃지 않는다
 * @details 시한은 한 시간이다. 변이: 보낸 패킷 · 깨움을 보지 않고 시한만큼 자면 케이스 시한에 진다. 남의 주소로 간 패킷은 이 엔드포인트를 깨우지 않아도 된다
 *          (받을 것이 없어 깨움만 본다). 다른 스레드가 잠든 엔드포인트를 깨우는 길은 `NetEndpointThreadTest` 가 루프백 망 위에서 지난다.
 */
SW_TEST_CASE( NetTransportTest, LoopbackWaitReturnsOnDatagramAndWake )
{
    const Duration     longWait = Duration::fromSeconds( constant::time::kSecondsPerHour );
    LoopbackNetwork    network;
    LoopbackNetwork::Transport* pSender   = network.createEndpoint( 7000 );
    LoopbackNetwork::Transport* pReceiver = network.createEndpoint( 7001 );
    SW_REQUIRE_NOT_NULL( pSender );
    SW_REQUIRE_NOT_NULL( pReceiver );

    pReceiver->wake();
    SW_EXPECT_FALSE( pReceiver->waitForReceive( longWait ) ); // 깨움 — 받을 것은 없다

    const uint8 number = 3;
    SW_REQUIRE_TRUE( pSender->send( NetAddress::makeLoopback( 7001 ), &number, 1 ) );
    SW_EXPECT_TRUE( pReceiver->waitForReceive( longWait ) ); // 날아가는 패킷을 배달하고 돌아온다
    NetAddress   from{};
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( pReceiver->receive( from, buffer ) );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( buffer.data()[0] ) );
}

/**
 * @brief [NetTransportTest] 받을 것을 알릴 수단이 없는 전송의 기본 대기도 `wake` 로 돌아온다(잠들기 전에 온 깨움 포함)
 * @details 변이: 기본 대기가 시한만큼 자기만 하면(예전 모양) 한 시간 서서 케이스 시한에 진다. 깨움은 한 번의 대기만 돌려보낸다 — 0 시한의 다음 대기는 그냥 false 다.
 */
SW_TEST_CASE( NetTransportTest, DefaultWaitReturnsOnWake )
{
    IdleTestTransport transport;
    transport.wake();
    SW_EXPECT_FALSE( transport.waitForReceive( Duration::fromSeconds( constant::time::kSecondsPerHour ) ) );
    SW_EXPECT_FALSE( transport.waitForReceive( Duration::zero() ) );
}

/**
 * @brief [NetTransportBenchTest] 루프백 망으로 1200 바이트 데이터그램 10 만 개를 보내고 일괄로 받는(`receiveBatch`) 비용입니다. 받는 버퍼를 다시 채울 때 앞 데이터그램을 지우는 값이 들어간다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=NetTransportBenchTest.*` 5 번, 중앙값. 값은 데이터그램 하나의 ns 다(`NetTransportBenchTest.LoopbackDatagramCost`).
 */
SW_TEST_CASE( NetTransportBenchTest, LoopbackDatagramCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kDatagramCount = 100000;
    static constexpr int32 kBatchCount    = 50;
    LoopbackNetwork        network;
    LoopbackNetwork::Transport*     pSender   = network.createEndpoint( 7000 );
    LoopbackNetwork::Transport*     pReceiver = network.createEndpoint( 7001 );
    SW_REQUIRE_NOT_NULL( pSender );
    SW_REQUIRE_NOT_NULL( pReceiver );
    uint8 arrPayload[kNetMaxPacketSize];
    for ( int32 index = 0; index < kNetMaxPacketSize; ++index )
    {
        arrPayload[index] = static_cast<uint8>( index );
    }
    NetReceivedDatagram arrReceived[kBatchCount];
    int32               receivedCount = 0;
    uint64              checksum      = 0;
    const Stopwatch     watch;
    for ( int32 round = 0; round < kDatagramCount / kBatchCount; ++round )
    {
        for ( int32 index = 0; index < kBatchCount; ++index )
        {
            (void)pSender->send( NetAddress::makeLoopback( 7001 ), arrPayload, kNetMaxPacketSize );
        }
        pReceiver->update( MonotonicNanoseconds{} );
        const int32 gotCount = pReceiver->receiveBatch( arrReceived, kBatchCount );
        for ( int32 index = 0; index < gotCount; ++index )
        {
            checksum += static_cast<uint64>( arrReceived[index]._buffer.size() );
        }
        receivedCount += gotCount;
    }
    SW_LOG_INFO_ID( "NetTransportBenchTest.LoopbackDatagramCost", "Loopback transport: send + receiveBatch of one %# B datagram %# ns (checksum %#)", kNetMaxPacketSize,
                    watch.getElapsed().toNanoseconds() / kDatagramCount, checksum );
    SW_EXPECT_EQUAL( kDatagramCount, receivedCount );
    SW_EXPECT_EQUAL( checksum, static_cast<uint64>( kDatagramCount ) * static_cast<uint64>( kNetMaxPacketSize ) );
}

/**
 * @brief [NetTransportTest] IPv6 루프백(`::1`)으로 실제 UDP 데이터그램이 오가고, 받은 주소는 IPv6 그대로다(감사 N-14)
 * @details IPv6 를 끈 기계에서는 소켓이 열리지 않아 건너뜀으로 보고한다(`SW_TEST_SKIP`) — IPv4 로 대신 열지 않는다(`PlatformSocketUtil::openUDPSocket`).
 */
SW_TEST_CASE( NetTransportTest, UDPTransportSendsDatagramsOverIpv6Loopback )
{
    UDPNetTransport server;
    UDPNetTransport client;
    // IPv6 를 끈 기계(WSL · 컨테이너)는 `::1` 소켓을 열지 못한다 — 통과도 실패도 아닌 건너뜀으로 보고한다(요약 줄 · 보고에 까닭이 남는다).
    if ( server.open( 0, true, UDPPortSharing::Exclusive, NetAddressFamily::Ipv6 ) == false )
        SW_TEST_SKIP( "this machine cannot open an IPv6 loopback (::1) UDP socket - IPv6 is off (WSL, containers)" );
    SW_REQUIRE_TRUE( client.open( 0, true, UDPPortSharing::Exclusive, NetAddressFamily::Ipv6 ) );
    const NetAddress serverAddress = server.getLocalAddress();
    SW_EXPECT_TRUE( serverAddress.isIpv6() && serverAddress.isLoopback() && serverAddress._port != 0 );
    const uint8 arrData[4] = { 6, 7, 8, 9 };
    SW_REQUIRE_TRUE( client.send( serverAddress, arrData, 4 ) );
    NetAddress   from{};
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( receiveUDPTestDatagramWithin( server, [&]()
    { return server.receive( from, buffer ); } ) );
    SW_EXPECT_EQUAL( 4, static_cast<int32>( buffer.size() ) );
    SW_EXPECT_TRUE( from == client.getLocalAddress() ); // ::1 과 보낸 포트

    // IPv4 소켓은 IPv6 상대에게 보내지 못한다 — 다른 주소군으로 바꿔 보내지 않는다.
    UDPNetTransport ipv4Only;
    SW_REQUIRE_TRUE( ipv4Only.open( 0, true ) );
    SW_EXPECT_FALSE( ipv4Only.send( serverAddress, arrData, 4 ) );
}

/**
 * @brief [NetTransportTest] IPv6 주소 글은 RFC 4291 로 읽고 RFC 5952 로 쓴다. IPv4 사상 주소는 IPv4 로 되돌린다. 깨진 글은 false 다(감사 N-14)
 */
SW_TEST_CASE( NetTransportTest, Ipv6AddressTextRoundTrips )
{
    NetAddress parsed{};
    SW_REQUIRE_TRUE( NetAddress::parse( "[::1]:7777", 1, parsed ) );
    SW_EXPECT_TRUE( parsed == NetAddress::makeIpv6Loopback( 7777 ) );
    SW_EXPECT_TRUE( parsed.toString() == "[::1]:7777" );
    SW_REQUIRE_TRUE( NetAddress::parse( "2001:DB8:0:0:1:0:0:1", 3000, parsed ) ); // 대괄호가 없으면 포트도 없다
    SW_EXPECT_EQUAL( 3000, static_cast<int32>( parsed._port ) );
    SW_EXPECT_TRUE( parsed.toString() == "[2001:db8::1:0:0:1]:3000" ); // 같은 길이의 0 구간은 앞의 것을 줄인다
    SW_EXPECT_TRUE( parsed.toMaskedString() == "2001:db8::x" );        // 앞 48 비트 — 포트와 사람을 가린다
    SW_REQUIRE_TRUE( NetAddress::parse( "[::]:5", 1, parsed ) );
    SW_EXPECT_TRUE( parsed.isAnyInterface() && parsed.isIpv6() );
    SW_REQUIRE_TRUE( NetAddress::parse( "[fd12:3456::7]:9", 1, parsed ) );
    SW_EXPECT_TRUE( NetAddressTestAccess::isPrivate( parsed ) && parsed.isLoopbackOrPrivate() );
    SW_REQUIRE_TRUE( NetAddress::parse( "[::ffff:c000:280]:80", 1, parsed ) ); // 192.0.2.128 의 사상 주소
    SW_EXPECT_TRUE( parsed == NetAddress::make( 192, 0, 2, 128, 80 ) );
    SW_EXPECT_TRUE( NetAddress::make( 192, 0, 2, 128, 80 ).toIpv4Mapped().toUnmapped() == NetAddress::make( 192, 0, 2, 128, 80 ) );

    SW_EXPECT_FALSE( NetAddress::parse( "[::1", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( "[::1]7777", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( "[::1]:0", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( "1::2::3", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( ":::", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( "12345::1", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( "1:2:3:4:5:6:7:8:9", 1, parsed ) );
    SW_EXPECT_FALSE( NetAddress::parse( "1:2:3:4:5:6:7::8", 1, parsed ) ); // `::` 는 묶음 하나 이상이다
    SW_EXPECT_FALSE( NetAddress::parse( "1.2.3.4.5", 1, parsed ) );
    SW_EXPECT_TRUE( NetAddress::makeLoopback( 1 ) != NetAddress::makeIpv6Loopback( 1 ) );
}

/**
 * @brief [NetTransportTest] `hasSameHost` 는 주소군과 주소만 견주고 포트는 보지 않는다(LiveLinkFace 송신자 고정, 감사 033-9)
 */
SW_TEST_CASE( NetTransportTest, SameHostIgnoresThePortOnly )
{
    const NetAddress sender = NetAddress::make( 10, 0, 0, 7, 7777 );
    SW_EXPECT_TRUE( sender.hasSameHost( NetAddress::make( 10, 0, 0, 7, 50000 ) ) );
    SW_EXPECT_FALSE( sender.hasSameHost( NetAddress::make( 10, 0, 0, 8, 7777 ) ) );
    SW_EXPECT_FALSE( NetAddress::makeLoopback( 1 ).hasSameHost( NetAddress::makeIpv6Loopback( 1 ) ) );
}

/**
 * @brief [NetTransportTest] `host[:port]` 가르기는 주소 읽기 · URL 권한부 · 캐시 엔드포인트가 함께 쓴다. 대괄호 밖 쌍점이 둘 이상이면 포트가 없다
 */
SW_TEST_CASE( NetTransportTest, HostPortTextSplitsLikeAddressParse )
{
    NetAddress::HostPortText parts;
    SW_REQUIRE_TRUE( NetAddress::splitHostPort( "cache.local:6380", parts ) );
    SW_EXPECT_TRUE( parts._host == "cache.local" && parts._port == "6380" && parts._bHasPort && parts._bIpv6Literal == false );
    SW_REQUIRE_TRUE( NetAddress::splitHostPort( "[::1]:7777", parts ) );
    SW_EXPECT_TRUE( parts._host == "::1" && parts._port == "7777" && parts._bHasPort && parts._bIpv6Literal );
    SW_REQUIRE_TRUE( NetAddress::splitHostPort( "[::1]", parts ) );
    SW_EXPECT_TRUE( parts._host == "::1" && parts._bHasPort == false );
    SW_REQUIRE_TRUE( NetAddress::splitHostPort( "2001:db8::1", parts ) );
    SW_EXPECT_TRUE( parts._host == "2001:db8::1" && parts._bHasPort == false && parts._bIpv6Literal == false );
    SW_REQUIRE_TRUE( NetAddress::splitHostPort( "host:", parts ) );
    SW_EXPECT_TRUE( parts._host == "host" && parts._port.empty() && parts._bHasPort ); // 빈 포트는 부르는 쪽의 포트 검사가 거절한다
    SW_EXPECT_FALSE( NetAddress::splitHostPort( "[::1", parts ) );
    SW_EXPECT_FALSE( NetAddress::splitHostPort( "[::1]x", parts ) );
}

SW_TEST_FILE_END()
