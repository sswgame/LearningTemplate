/**
 * @file TestNetEndpointBench.cpp
 * @brief 서버 엔드포인트의 갱신 · 받기, 같은 주소에서 오는 접속의 상한 확인, 붙잡은 비신뢰 메시지, 라우터 보류 줄의 비용입니다.
 *        시간 문턱은 두지 않고 값을 로그(`NetEndpointBenchTest.*`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=NetEndpointBenchTest.*` 5 번, 줄마다 중앙값.
 *          망은 프로세스 안 루프백이라 시스템 호출이 없다. 클라이언트의 갱신과 배달은 시계 밖에 두고 서버의 일만 잰다.
 */
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Connection/NetSlotTable.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/INetTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"

SW_TEST_FILE_BEGIN( TestNetEndpointBench )
using namespace sw;

namespace
{
    struct NetEndpointBenchInternal
    {
        static constexpr int32    kArrConnectionCount[] = { 10, 100, 1000 };
        static constexpr int32    kLargeCapacity        = 4096; ///< 정원만 크고 연결은 그대로인 서버. 받기가 정원을 따라 느는지 본다
        static constexpr int32    kStepCount            = 300;
        static constexpr int32    kMessageSize          = 32;
        static constexpr Duration kFrame                = Duration::fromSeconds( 1 ) / 60;
    };

    /** @brief 서버 하나와 클라이언트 여럿입니다. `step` 이 서버의 갱신만 시계로 잽니다. */
    struct EndpointBenchFixture
    {
        LoopbackNetwork                             _network{};
        NetEndpoint                                 _server{};
        PagedArray<NetEndpoint, PagedArraySequence> _listClient{};
        MonotonicNanoseconds                        _time{};
        int64                                       _updateNanos{ 0 };

        /** @brief 정원 @p capacity 의 서버에 클라이언트 @p clientCount 개를 잇습니다. 모두 이었으면 true 입니다. */
        [[nodiscard]] bool connectClients( int32 capacity, int32 clientCount )
        {
            NetEndpointDesc settings;
            settings._debugHold      = NetDebugHold::Off;
            settings._maxConnections = capacity;
            if ( _server.initialize( _network.createEndpoint( 4000 ), settings ) == false || _server.listen() == false )
                return false;
            for ( int32 index = 0; index < clientCount; ++index )
            {
                NetEndpoint& client = _listClient.emplace_back();
                if ( client.initialize( _network.createEndpoint( static_cast<uint16>( 5000 + index ) ), settings ) == false )
                    return false;
                if ( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) == false )
                    return false;
            }
            constexpr int32 kMaxHandshakeFrame = 240; // 연결 시한(5 초) 안이다
            for ( int32 frame = 0; frame < kMaxHandshakeFrame && _server.getConnectedCount() < clientCount; ++frame )
            {
                step();
            }
            return _server.getConnectedCount() == clientCount;
        }

        void step()
        {
            _time += NetEndpointBenchInternal::kFrame;
            for ( NetEndpoint& client : _listClient )
            {
                client.update( _time );
            }
            _network.deliverInFlight();
            const Stopwatch watch;
            _server.update( _time );
            _updateNanos += watch.getElapsed().toNanoseconds();
        }

        /** @brief 클라이언트마다 비신뢰 메시지를 하나씩 보냅니다. 보내기 간격(1/30 초)에 맞춰 두 프레임에 한 번 부릅니다. */
        void sendFromEveryClient()
        {
            const uint8 arrMessage[NetEndpointBenchInternal::kMessageSize] = { NetMessageRange::kGame };
            for ( NetEndpoint& client : _listClient )
            {
                (void)client.send( NetSendTarget::connection( 0 ), NetChannelType::Unreliable, arrMessage, NetEndpointBenchInternal::kMessageSize );
            }
        }
    };

    /** @brief 대상이 서지 않아 늘 미루는 처리기입니다. 메시지마다 열쇠가 달라 라우터가 앞의 보류를 끝까지 훑습니다. */
    class NotReadyHandler final : public INetMessageHandler
    {
    public:
        uint8                   getMessageRangeBase() const override { return NetMessageRange::kGame; }
        uint32                  getWireVersion() const override { return kNoMessageTable; }
        NetMessageDirectionMask getMessageDirectionMask() const override { return NetMessageDirectionMask{ 0xFFFFu, 0xFFFFu }; }
        uint32                  getMaxPerPoll( uint8 ) const override { return 1024u; }
        uint32                  getHoldLimit( uint8 ) const override { return 10000u; }
        uint64                  readMessageHoldKey( uint8, BitReader body ) const override { return body.readBits( 8 ); }

    protected:
        NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override
        {
            (void)context;
            (void)body;
            return NetHandleResult::NotReady;
        }
    };
} // namespace

/**
 * @brief [NetEndpointBenchTest] 연결 10 · 100 · 1000 의 서버 갱신 하나와 받기를 잽니다. 정원을 연결 수와 같게, 그리고 4096 으로 둔 값을 견줍니다.
 * @details 정원이 커도 값이 같아야 한다. 받기는 한꺼번에 꺼내기(`pollInbound`)와 하나씩 꺼내기(`receiveMessage`)를 따로 잰다.
 */
SW_TEST_CASE( NetEndpointBenchTest, StepCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = NetEndpointBenchInternal;
    for ( const int32 connectionCount : Internal::kArrConnectionCount )
    {
        for ( const int32 capacity : { connectionCount, Internal::kLargeCapacity } )
        {
            EndpointBenchFixture fixture;
            SW_REQUIRE_TRUE( fixture.connectClients( capacity, connectionCount ) );
            NetInbound inbound;
            fixture._server.pollInbound( inbound ); // 연결 사건을 비운다

            fixture._updateNanos = 0;
            int64 pollNanos  = 0;
            int64 pollCount  = 0;
            for ( int32 frame = 0; frame < Internal::kStepCount; ++frame )
            {
                if ( frame % 2 == 0 )
                    fixture.sendFromEveryClient();
                fixture.step();
                const Stopwatch watch;
                fixture._server.pollInbound( inbound );
                pollNanos += watch.getElapsed().toNanoseconds();
                pollCount += static_cast<int64>( inbound._listMessage.size() );
            }

            int64          receiveNanos = 0;
            int64          receiveCount = 0;
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            SecretBuffer   buffer;
            for ( int32 frame = 0; frame < Internal::kStepCount; ++frame )
            {
                if ( frame % 2 == 0 )
                    fixture.sendFromEveryClient();
                fixture.step();
                const Stopwatch watch;
                while ( fixture._server.receiveMessage( connectionID, channel, buffer ) )
                {
                    ++receiveCount;
                }
                receiveNanos += watch.getElapsed().toNanoseconds();
            }
            SW_REQUIRE_TRUE( pollCount > 0 && receiveCount > 0 );
            SW_LOG_INFO_ID( "NetEndpointBenchTest.StepCost", "%# connections of %#: update %# ns per step, pollInbound %# ns per step (%# messages), receiveMessage %# ns per message (%# messages)",
                            connectionCount, capacity, fixture._updateNanos / ( 2 * Internal::kStepCount ), pollNanos / Internal::kStepCount, pollCount, receiveNanos / receiveCount, receiveCount );
        }
    }
}

/**
 * @brief [NetEndpointBenchTest] 한 주소가 연결 10 · 100 · 1000 개를 연 표에서 접속 응답마다 하는 주소당 상한 확인과, 연결 하나를 열고 닫는 비용(ns)을 잽니다.
 * @details 엔드포인트는 루프백 주소를 상한에서 빼므로(`NetEndpointDesc::_maxConnectionsPerRemote`) 바깥 주소를 줄 수 있는 표를 바로 부른다.
 */
SW_TEST_CASE( NetEndpointBenchTest, SameRemoteLimitCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kCheckCount  = 200000;
    static constexpr int32 kReopenCount = 2000;
    for ( const int32 connectionCount : NetEndpointBenchInternal::kArrConnectionCount )
    {
        NetSlotTable table;
        table.reset( connectionCount + 1 );
        for ( int32 index = 0; index < connectionCount; ++index )
        {
            table.bindAddress( index, NetAddress::make( 10, 0, 0, 1, static_cast<uint16>( 5000 + index ) ) );
            table.open( index, NetConnectionState::Connected );
        }
        const NetAddress attempt = NetAddress::make( 10, 0, 0, 1, 4999 );
        int64            sum     = 0;
        const Stopwatch  checkWatch;
        for ( int32 index = 0; index < kCheckCount; ++index )
        {
            sum += table.countLiveFromRemote( attempt );
        }
        const int64 checkNanos = checkWatch.getElapsed().toNanoseconds() / kCheckCount;
        SW_EXPECT_EQUAL( static_cast<int64>( kCheckCount ) * connectionCount, sum );

        const Stopwatch reopenWatch;
        for ( int32 index = 0; index < kReopenCount; ++index )
        {
            table.bindAddress( connectionCount, attempt );
            table.open( connectionCount, NetConnectionState::Connected );
            table.unbindAddress( connectionCount );
            table.close( connectionCount, false );
        }
        const int64 reopenNanos = reopenWatch.getElapsed().toNanoseconds() / kReopenCount;
        SW_LOG_INFO_ID( "NetEndpointBenchTest.SameRemoteLimitCost", "%# connections from one address: limit check %# / open + close %# ns", connectionCount, checkNanos, reopenNanos );
    }
}

/**
 * @brief [NetEndpointBenchTest] 오지 않을 신뢰 메시지를 기다리는 비신뢰 메시지가 0 · 1 천 · 1 만 · 3 만 개 쌓인 연결이 그 뒤의 패킷 하나를 읽는 비용(ns)을 잽니다.
 */
SW_TEST_CASE( NetEndpointBenchTest, HeldUnreliableCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kArrHeldCount[]    = { 0, 1000, 10000, 30000 }; ///< 상한(1 MiB, 빈 메시지 하나가 32 바이트)보다 작다
    static constexpr int32 kMessagesPerPacket = 100;
    static constexpr int32 kReadCount         = 2000;

    // 보내는 쪽 연결은 장벽을 다시 보내 붙잡은 것을 풀어 준다. 와이어 꼴대로 손으로 쓰면 앞선 신뢰 메시지가 끝까지 오지 않는다.
    const auto makePacket = []( uint16 sequence, int32 messageCount, bool bAfterReliable )
    {
        BitWriter packet;
        packet.writeBits( sequence, 16 );
        packet.writeBits( 0xFFFFu, 16 ); // 확인
        packet.writeBits( 0u, 32 );      // 확인 비트
        for ( int32 index = 0; index < messageCount; ++index )
        {
            packet.writeBool( true );
            packet.writeBits( static_cast<uint32>( NetChannelType::Unreliable ), 2 );
            packet.writeBool( bAfterReliable );
            if ( bAfterReliable )
                packet.writeBits( 1u, 16 ); // 신뢰 메시지 0 이 닿은 뒤에 넘긴다
            packet.writeBits( 0u, NetConnection::kMessageSizeBits );
        }
        packet.writeBool( false ); // 메시지 끝
        packet.writeBool( false ); // 확인 요청
        return vector<uint8>( packet.getBytes().data(), packet.getBytes().data() + packet.getByteCount() );
    };

    for ( const int32 heldCount : kArrHeldCount )
    {
        constexpr MonotonicNanoseconds kNow{};
        NetConnection                  receiver;
        uint16                         sequence = 0;
        for ( int32 count = 0; count < heldCount; count += kMessagesPerPacket )
        {
            const vector<uint8> packet = makePacket( sequence++, kMessagesPerPacket, true );
            BitReader           reader( packet.data(), static_cast<int32>( packet.size() ) );
            SW_REQUIRE_TRUE( receiver.readPacket( kNow, reader ) );
        }
        vector<vector<uint8>> listPacket;
        for ( int32 index = 0; index < kReadCount; ++index )
        {
            listPacket.push_back( makePacket( sequence++, 1, false ) );
        }

        int32           acceptedCount = 0;
        const Stopwatch watch;
        for ( const vector<uint8>& packet : listPacket )
        {
            BitReader reader( packet.data(), static_cast<int32>( packet.size() ) );
            acceptedCount += receiver.readPacket( kNow, reader ) ? 1 : 0;
        }
        const int64 readNanos = watch.getElapsed().toNanoseconds() / kReadCount;
        SW_EXPECT_EQUAL( kReadCount, acceptedCount );
        SW_EXPECT_FALSE( receiver.hasReceiveOverflowed() );
        SW_LOG_INFO_ID( "NetEndpointBenchTest.HeldUnreliableCost", "%# held messages: %# ns per packet", heldCount, readNanos );
    }
}

/**
 * @brief [NetEndpointBenchTest] 연결 10 · 100 · 1000 이 모두 보류 줄을 상한(64)까지 채운 라우터의 `poll` 하나를 잽니다. 처리기가 없을 때와 처리기가 미룰 때를 따로 잽니다.
 */
SW_TEST_CASE( NetEndpointBenchTest, RouterHoldLimitCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kPollCount = 100;
    for ( const int32 connectionCount : NetEndpointBenchInternal::kArrConnectionCount )
    {
        for ( const bool bHasHandler : { false, true } )
        {
            NotReadyHandler  handler;
            ManualClock      holdClock{ MonotonicMilliseconds{ 0 } };
            NetMessageRouter router;
            router.setClock( holdClock ); // 보류 시한이 지나지 않는다
            Subscription subscription;
            if ( bHasHandler )
            {
                subscription = router.registerHandler( &handler );
                SW_REQUIRE_TRUE( subscription.isActive() );
            }
            test::FakeNetPeers peers( NetPeerRole::Server );
            for ( int32 connectionID = 0; connectionID < connectionCount; ++connectionID )
            {
                peers.connect( connectionID );
                for ( int32 index = 0; index < NetMessageRouter::kMaxHeldMessages; ++index )
                {
                    const uint8 arrMessage[] = { NetMessageRange::kGame, static_cast<uint8>( index ) }; // 둘째 바이트가 열쇠다
                    peers.receive( connectionID, NetChannelType::ReliableOrdered, arrMessage, static_cast<int32>( sizeof( arrMessage ) ) );
                }
            }
            SW_EXPECT_EQUAL( connectionCount * NetMessageRouter::kMaxHeldMessages, router.poll( peers ) );

            const Stopwatch watch;
            for ( int32 index = 0; index < kPollCount; ++index )
            {
                (void)router.poll( peers );
            }
            const int64 pollNanos = watch.getElapsed().toNanoseconds() / kPollCount;
            SW_LOG_INFO_ID( "NetEndpointBenchTest.RouterHoldLimitCost", "%# connections, %#: %# ns per poll (%# per held message)", connectionCount, bHasHandler ? "handler not ready" : "no handler", pollNanos,
                            pollNanos / ( static_cast<int64>( connectionCount ) * NetMessageRouter::kMaxHeldMessages ) );
        }
    }
}

SW_TEST_FILE_END()
