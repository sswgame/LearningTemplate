// FrameBarrierClientTest — 프레임 장벽 참가자의 이름 검사와 조정자 프로토콜(nogpu): 보고 줄 `done <이름> <ns>`, 나뉘어 온 `go`, 조정자가 끊으면 멈춤.
// 조정자(`Scripts/network_sessions/process_session.py`) 대신 이 플랫폼의 스트림 전송이 루프백에서 듣는다.
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Diagnostics/FrameBarrierClient.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Network/Transport/Stream/StreamTransportPair.h"

SW_TEST_FILE_BEGIN( TestFrameBarrierClient )

using namespace sw;

namespace
{
    /** @brief 조정자 자리입니다 — 루프백에서 듣고 참가자 하나를 받습니다. `connect` 가 거짓이면 뒤의 단언은 뜻이 없다. */
    struct BarrierServerFixture
    {
        test::StreamTestRecorder     _recorder{}; ///< 전송보다 먼저 선언한다 — 전송이 내려가며 닫힘을 알린다
        unique_ptr<IStreamTransport> _transport{};
        FrameBarrierClient           _client{};

        BarrierServerFixture() = default;
        ~BarrierServerFixture()
        {
            if ( _transport != nullptr )
                _transport->shutdown();
        }
        BarrierServerFixture( const BarrierServerFixture& )            = delete;
        BarrierServerFixture& operator=( const BarrierServerFixture& ) = delete;

        [[nodiscard]] bool connect( string_view name )
        {
            test::StreamTransportTestUtil::listenPlatform( _recorder, _transport );
            if ( _transport == nullptr || _transport->getListenPort() == 0 )
                return false;
            StringBuilder<> address;
            address.appendFormat( "127.0.0.1:%#", _transport->getListenPort() );
            return _client.initialize( address.view(), name ) && test::TestRunner::waitUntil( [this]()
            { return _recorder.getOpenedCount() == 1; } );
        }

        [[nodiscard]] bool send( string_view text )
        {
            return IStreamTransport::isQueued( _transport->send( _recorder.getOpened( 0 ), reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) ) );
        }
    };
} // namespace

/** @brief [FrameBarrierClientTest] 빈 이름 · 공백이나 줄바꿈이 든 이름 · 64 자를 넘는 이름은 붙지 않고 거절한다 — 보고 줄(`done <이름> <ns>`)의 칸이 어긋나지 않는다 */
SW_TEST_CASE( FrameBarrierClientTest, InvalidNamesAreRejectedBeforeConnecting )
{
    // 주소는 읽히지 않는다 — 이름 검사가 먼저라 소켓을 열지 않는다.
    constexpr const utf8* kAddress = "127.0.0.1:1";
    FrameBarrierClient    client;
    SW_EXPECT_FALSE( client.initialize( kAddress, "" ) );
    SW_EXPECT_FALSE( client.initialize( kAddress, "client one" ) );
    SW_EXPECT_FALSE( client.initialize( kAddress, "client\none" ) );
    SW_EXPECT_FALSE( client.initialize( kAddress, string( 65, 'a' ) ) );
}

/** @brief [FrameBarrierClientTest] 프레임 보고는 `done <이름> <나노초>` 한 줄이다 — 조정자가 공백으로 나눠 읽는다 */
SW_TEST_CASE( FrameBarrierClientTest, ReportsOneLinePerFrame )
{
    constexpr string_view kExpected = "done client1 1500000\n";
    BarrierServerFixture  fixture;
    SW_REQUIRE_TRUE( fixture.connect( "client1" ) );
    fixture._client.reportFrame( Duration::fromMicroseconds( 1500 ) );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&fixture, kExpected]()
    { return fixture._recorder.getReceivedCount() >= static_cast<int32>( kExpected.size() ); } ) );
    const vector<uint8> listReceived = fixture._recorder.copyReceived();
    SW_EXPECT_EQUAL( string( kExpected ), string( reinterpret_cast<const utf8*>( listReceived.data() ), listReceived.size() ) );
}

/** @brief [FrameBarrierClientTest] `go` 줄이 바이트마다 나뉘어 와도 다 받은 때 한 번만 풀린다 — 앞 바이트에서 풀리면 프레임이 서로 어긋난다 */
SW_TEST_CASE( FrameBarrierClientTest, SplitReleaseCompletesOnce )
{
    constexpr Duration   kWait = Duration::fromSeconds( 10 ); // 멈춘 실행을 잡는 그물이다 — 바이트가 오면 바로 돌아온다
    BarrierServerFixture fixture;
    SW_REQUIRE_TRUE( fixture.connect( "client1" ) );
    SW_REQUIRE_TRUE( fixture.send( "g" ) );
    SW_EXPECT_FALSE( fixture._client.tryWaitForRelease( kWait ) );
    SW_REQUIRE_TRUE( fixture.send( "o" ) );
    SW_EXPECT_FALSE( fixture._client.tryWaitForRelease( kWait ) );
    SW_REQUIRE_TRUE( fixture.send( "\n" ) );
    SW_EXPECT_TRUE( fixture._client.tryWaitForRelease( kWait ) );
    SW_EXPECT_FALSE( fixture._client.tryWaitForRelease( Duration::zero() ) ); // 다음 `go` 는 아직 오지 않았다
}

/** @brief [FrameBarrierClientTest] 자식 역할: 조정자가 연결을 닫은 뒤 `go` 를 기다린다. 기다리는 자리에서 멈춰야 한다. */
SW_TEST_CHILD_ROLE( FrameBarrierClientTest, ClosedBarrierChild )
{
    BarrierServerFixture fixture;
    SW_REQUIRE_TRUE( fixture.connect( "client1" ) );
    fixture._transport->close( fixture._recorder.getOpened( 0 ), StreamCloseMode::Graceful );
    (void)fixture._client.tryWaitForRelease( Duration::fromSeconds( 10 ) );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [FrameBarrierClientTest] 조정자가 끊으면 까닭을 남기고 프로세스를 멈춘다 — 풀리지 않을 장벽을 기다리며 매달리지 않는다 */
SW_TEST_CASE( FrameBarrierClientTest, ClosedBarrierStopsTheProcess, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "FrameBarrierClientTest.ClosedBarrierChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "the coordinator closed the connection of 'client1'" ), child.getOutputTail() );
}

SW_TEST_FILE_END()
