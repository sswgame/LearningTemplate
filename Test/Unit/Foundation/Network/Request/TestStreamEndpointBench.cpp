/**
 * @file TestStreamEndpointBench.cpp
 * @brief 스트림 엔드포인트가 연결을 훑고 핑을 보내고 연결을 열고 닫는 비용과, 요청 서버가 처리 중 요청을 훑는 비용입니다. 시간 문턱은 두지 않고 값을 로그(`StreamEndpointBenchTest.*`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=StreamEndpointBenchTest.*` 5 번, 줄마다 중앙값.
 *          전송은 받은 바이트를 버리는 것을 쓰고 열림 · 닫힘 콜백은 벤치가 바로 부른다. 루프백 망은 `pollIO` 가 모든 연결을 훑어 엔드포인트의 값이 묻힌다.
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Network/Request/NetRequestServer.h"
#include "Foundation/Network/Request/StreamMessageEndpoint.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStreamEndpointBench )
using namespace sw;

namespace
{
    struct StreamEndpointBenchInternal
    {
        static constexpr int32 kArrConnectionCount[] = { 1000, 10000 };
    };

    /** @brief 보낸 바이트를 세고 버리는 전송입니다. 상대가 없어 콜백도 부르지 않습니다. */
    class DiscardStreamTransport final : public IStreamTransport
    {
    public:
        int64 _sendCount{ 0 };

        [[nodiscard]] bool     initialize( IStreamHandler*, const StreamTransportDesc& ) override { return true; }
        void                   shutdown() override {}
        [[nodiscard]] bool     listen( const NetAddress& ) override { return true; }
        uint16                 getListenPort() const override { return 0; }
        StreamConnectionHandle connect( const NetAddress& ) override { return StreamConnectionHandle{}; }
        StreamSendResult       send( StreamConnectionHandle, const uint8*, int32 ) override
        {
            ++_sendCount;
            return StreamSendResult::Queued;
        }
        void                 close( StreamConnectionHandle, StreamCloseMode ) override {}
        void                 setReceivePaused( StreamConnectionHandle, bool ) override {}
        void                 markHandshakeComplete( StreamConnectionHandle ) override {}
        [[nodiscard]] bool   setRemoteAddress( StreamConnectionHandle, const NetAddress& ) override { return true; }
        int32                pollIO( int32 ) override { return 0; }
        NetAddress           getRemoteAddress( StreamConnectionHandle ) const override { return NetAddress{}; }
        StreamTransportStats getStats() const override { return StreamTransportStats{}; }
    };

    /** @brief 열림 · 닫힘을 세기만 하는 리스너입니다. */
    struct CountingListener final : public IStreamEndpointListener
    {
        int32 _openedCount{ 0 };
        int32 _closedCount{ 0 };

        void onEndpointOpened( StreamConnectionHandle, const NetAddress&, StreamOpenOrigin ) override { ++_openedCount; }
        void onEndpointFrame( StreamConnectionHandle, StreamFrameType, const uint8*, int32 ) override {}
        void onEndpointClosed( StreamConnectionHandle, StreamCloseReason ) override { ++_closedCount; }
    };

    /** @brief 버리는 전송 위의 엔드포인트입니다. 전송의 콜백을 벤치가 대신 부릅니다. */
    struct StreamEndpointBenchFixture
    {
        DiscardStreamTransport         _transport{};
        CountingListener               _listener{};
        StreamMessageEndpoint          _endpoint{};
        vector<StreamConnectionHandle> _listHandle{};

        void openAll( int32 connectionCount )
        {
            _listHandle.clear();
            for ( int32 index = 0; index < connectionCount; ++index )
            {
                _listHandle.push_back( StreamConnectionHandle::make( static_cast<uint32>( index ), 1u ) );
            }
            for ( const StreamConnectionHandle handle : _listHandle )
            {
                _endpoint.onStreamOpened( handle, NetAddress::makeLoopback( 5000 ), StreamOpenOrigin::Accepted );
            }
        }

        /** @brief 나중에 연 것부터 모두 닫습니다(서버를 내리거나 망이 끊긴 때). */
        void closeAll()
        {
            for ( size_t index = _listHandle.size(); index > 0; --index )
            {
                _endpoint.onStreamClosed( _listHandle[index - 1], StreamCloseReason::Reset );
            }
        }
    };
} // namespace

/**
 * @brief [StreamEndpointBenchTest] 조용한 연결 1 천 · 1 만에서 `poll` 하나의 비용(ns)을 잽니다. 기본 설정(핑 15 초)과 `poll` 마다 모든 연결에 핑을 보내는 설정을 견줍니다.
 */
SW_TEST_CASE( StreamEndpointBenchTest, SweepAndPingCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kIdlePollCount = 2000;
    static constexpr int32 kPingPollCount = 50;
    for ( const int32 connectionCount : StreamEndpointBenchInternal::kArrConnectionCount )
    {
        for ( const bool bPingEveryPoll : { false, true } )
        {
            StreamEndpointDesc settings;
            if ( bPingEveryPoll )
            {
                settings._pingInterval        = Duration::fromNanoseconds( 1 );
                settings._maxOutstandingPings = kPingPollCount + 1; // 퐁이 오지 않는 전송이라 핑 수만큼 둔다
            }
            StreamEndpointBenchFixture fixture;
            SW_REQUIRE_TRUE( fixture._endpoint.initialize( &fixture._transport, settings ) );
            fixture.openAll( connectionCount );
            (void)fixture._endpoint.poll( fixture._listener ); // 열림을 알리고 핸드셰이크 표를 비운다
            SW_REQUIRE_EQUAL( connectionCount, fixture._listener._openedCount );

            fixture._transport._sendCount = 0;
            const int32     pollCount = bPingEveryPoll ? kPingPollCount - 1 : kIdlePollCount; // 앞의 poll 도 핑을 보냈을 수 있다
            const Stopwatch watch;
            for ( int32 index = 0; index < pollCount; ++index )
            {
                (void)fixture._endpoint.poll( fixture._listener );
            }
            const int64 pollNanos = watch.getElapsed().toNanoseconds() / pollCount;
            if ( bPingEveryPoll )
                SW_EXPECT_EQUAL( static_cast<int64>( pollCount ) * connectionCount, fixture._transport._sendCount );
            SW_LOG_INFO_ID( "StreamEndpointBenchTest.SweepAndPingCost", "%# connections, %#: %# ns per poll (%# pings sent)", connectionCount, bPingEveryPoll ? "ping every poll" : "idle", pollNanos,
                            fixture._transport._sendCount );
        }
    }
}

/**
 * @brief [StreamEndpointBenchTest] 연결 1 천 · 1 만을 한꺼번에 열고 `poll` 없이 한꺼번에 닫을 때 연결 하나의 비용(ns)을 잽니다.
 * @details 닫힘은 열림을 아직 알리지 않은 연결의 표에서도 빠진다. 그 표를 훑어 찾으면 연결 하나의 값이 연결 수를 따라 는다.
 */
SW_TEST_CASE( StreamEndpointBenchTest, OpenCloseCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kRoundCount = 5;
    for ( const int32 connectionCount : StreamEndpointBenchInternal::kArrConnectionCount )
    {
        StreamEndpointBenchFixture fixture;
        SW_REQUIRE_TRUE( fixture._endpoint.initialize( &fixture._transport, StreamEndpointDesc{} ) );
        int64 openNanos  = 0;
        int64 closeNanos = 0;
        int64 pollNanos  = 0;
        for ( int32 round = 0; round < kRoundCount; ++round )
        {
            const Stopwatch openWatch;
            fixture.openAll( connectionCount );
            openNanos += openWatch.getElapsed().toNanoseconds();
            const Stopwatch closeWatch;
            fixture.closeAll();
            closeNanos += closeWatch.getElapsed().toNanoseconds();
            const Stopwatch pollWatch;
            (void)fixture._endpoint.poll( fixture._listener );
            pollNanos += pollWatch.getElapsed().toNanoseconds();
        }
        const int64 totalCount = static_cast<int64>( kRoundCount ) * connectionCount;
        SW_EXPECT_EQUAL( totalCount, static_cast<int64>( fixture._listener._openedCount ) );
        SW_EXPECT_EQUAL( totalCount, static_cast<int64>( fixture._listener._closedCount ) );
        SW_LOG_INFO_ID( "StreamEndpointBenchTest.OpenCloseCost", "%# connections: open %# / close %# / poll open and close events %# ns per connection", connectionCount, openNanos / totalCount,
                        closeNanos / totalCount, pollNanos / totalCount );
    }
}

/**
 * @brief [StreamEndpointBenchTest] 처리기가 아직 답하지 않은 요청이 100 · 1 천 · 1 만 · 10 만 개일 때 `NetRequestServer::update` 하나의 비용(ns)을 잽니다.
 */
SW_TEST_CASE( StreamEndpointBenchTest, RequestServerUpdateCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32  kArrInFlightCount[] = { 100, 1000, 10000, 100000 };
    static constexpr int32  kUpdateCount        = 200;
    static constexpr int32  kInFlightPerClient  = 10;
    static constexpr uint16 kMethod             = 2;
    for ( const int32 inFlightCount : kArrInFlightCount )
    {
        StreamEndpointBenchFixture fixture;
        SW_REQUIRE_TRUE( fixture._endpoint.initialize( &fixture._transport, StreamEndpointDesc{} ) );
        const ManualClock clock{ MonotonicMilliseconds{ 1000 } }; // 시한이 지나지 않는다
        NetRequestServer  server{ clock };
        server.initialize( &fixture._endpoint, NetRequestServerDesc{} );
        int32 dispatchedCount = 0;
        SW_REQUIRE_TRUE( server.registerMethod( kMethod, SW_DELEGATE_LAMBDA( NetRequestFunction, [&dispatchedCount]( NetRequestServer&, const NetRequestContext& )
        { ++dispatchedCount; } ) ) );

        for ( int32 index = 0; index < inFlightCount; ++index )
        {
            BitWriter request;
            request.writeVarUint( static_cast<uint64>( index + 1 ) );
            request.writeBits( kMethod, 16 );
            request.writeVarUint( uint64{ 60000 } ); // 시한(밀리초)
            request.writeBool( false );              // 멱등 키 없음
            request.writeBool( false );              // 추적 id 없음
            request.alignToByte();
            const StreamConnectionHandle handle = StreamConnectionHandle::make( static_cast<uint32>( index / kInFlightPerClient ), 1u );
            SW_EXPECT_TRUE( server.handleFrame( handle, StreamFrameType::Request, request.getBytes().data(), request.getByteCount() ) );
        }
        SW_REQUIRE_EQUAL( inFlightCount, dispatchedCount );

        const Stopwatch watch;
        for ( int32 index = 0; index < kUpdateCount; ++index )
        {
            server.update();
        }
        const int64 updateNanos = watch.getElapsed().toNanoseconds() / kUpdateCount;
        SW_LOG_INFO_ID( "StreamEndpointBenchTest.RequestServerUpdateCost", "%# requests in flight: %# ns per update", inFlightCount, updateNanos );
    }
}

SW_TEST_FILE_END()
