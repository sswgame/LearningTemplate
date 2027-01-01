// DebugChannelTest — 디버그 채널은 토큰이 있는 루프백 주소에서만 선다. 값을 쓰는 개발 명령(`object.set`)이 이 채널로 불리므로 다른 기계에 열리면 안 된다(nogpu).
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/Diagnostics/Observability/DebugChannel.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDebugChannel )

using namespace sw;

namespace
{
    /** @brief @p bindAddress 와 @p token 으로 채널을 세워 보고 섰는지 답합니다. */
    bool tryStart( const NetAddress& bindAddress, string_view token )
    {
        const unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
        DebugChannel                       channel;
        DebugChannel::Desc                 settings;
        settings._bindAddress = bindAddress;
        settings._token       = SecretText( token );
        const bool bStarted   = channel.initialize( transport.get(), StreamTransportDesc{}, settings, SW_DELEGATE_LAMBDA( DebugChannelExecuteDelegate, []( string_view line ) -> DebugChannelReply
        { return string( line ); } ) );
        channel.shutdown();
        return bStarted;
    }

    /** @brief 무엇을 받든 몸 크기를 uint64 끝으로 적은 답을 보내고 닫는 가짜 서버입니다. */
    class FakeSizeServer final : public IStreamHandler
    {
    public:
        unique_ptr<IStreamTransport> _transport{ StreamTransportFactory::createPlatformTransport() };

        ~FakeSizeServer() override { _transport->shutdown(); }

        void onStreamOpened( StreamConnectionHandle /*handle*/, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ ) override {}
        void onStreamReceived( StreamConnectionHandle handle, const uint8* /*pData*/, int32 /*size*/ ) override
        {
            constexpr string_view kReply = "OK 18446744073709551615\nhi";
            (void)_transport->send( handle, reinterpret_cast<const uint8*>( kReply.data() ), static_cast<int32>( kReply.size() ) );
            _transport->close( handle, StreamCloseMode::Graceful );
        }
        void onStreamClosed( StreamConnectionHandle /*handle*/, StreamCloseReason /*reason*/ ) override {}
    };
} // namespace

/** @brief [DebugChannelTest] 루프백이 아닌 주소에 묶으라고 하면 서지 않는다 */
SW_TEST_CASE( DebugChannelTest, RefusesANonLoopbackAddress )
{
    NetAddress remote;
    SW_REQUIRE_TRUE( NetAddress::parse( "192.168.0.10", 0, remote ) );
    SW_EXPECT_LOG( "DebugChannel.DebugChannelBindsLoopback" );
    SW_EXPECT_FALSE( tryStart( remote, "debug-channel-test" ) );
    SW_EXPECT_TRUE( tryStart( NetAddress::makeLoopback( 0 ), "debug-channel-test" ) );
}

/** @brief [DebugChannelTest] 토큰이 비면 루프백이어도 서지 않는다 */
SW_TEST_CASE( DebugChannelTest, RefusesAnEmptyToken )
{
    SW_EXPECT_LOG( "DebugChannel.DebugChannelNeedsToken" );
    SW_EXPECT_FALSE( tryStart( NetAddress::makeLoopback( 0 ), "" ) );
}

/** @brief [DebugChannelTest] 붙는 쪽도 루프백 주소만 읽는다 */
SW_TEST_CASE( DebugChannelTest, ClientParsesOnlyLoopback )
{
    SW_EXPECT_TRUE( DebugChannelClient::parseLoopbackAddress( "127.0.0.1:7777" ).has_value() );
    SW_EXPECT_FALSE( DebugChannelClient::parseLoopbackAddress( "192.168.0.10:7777" ).has_value() );
    SW_EXPECT_FALSE( DebugChannelClient::parseLoopbackAddress( "not an address" ).has_value() );
}

/** @brief [DebugChannelTest] 머리에 적힌 몸 크기가 받은 것보다 크면 답이 아니다 — uint64 끝의 크기가 더하다 넘쳐 다 온 답으로 읽히지 않는다 */
SW_TEST_CASE( DebugChannelTest, FakeBodySizeIsNotACompleteReply )
{
    FakeSizeServer server;
    SW_REQUIRE_TRUE( server._transport->initialize( &server, StreamTransportDesc{} ) );
    SW_REQUIRE_TRUE( server._transport->listen( NetAddress::makeLoopback( 0 ) ) );

    DebugChannelClient client;
    SW_REQUIRE_TRUE( client.connect( NetAddress::makeLoopback( server._transport->getListenPort() ), "debug-channel-test", Duration::fromSeconds( 10 ) ) );
    SW_EXPECT_FALSE( client.request( "status", Duration::fromSeconds( 10 ) ).has_value() );
}

SW_TEST_FILE_END()
