// DebugChannelTest — 디버그 채널은 토큰이 있는 루프백 주소에서만 선다. 값을 쓰는 개발 명령(`object.set`)이 이 채널로 불리므로 다른 기계에 열리면 안 된다(nogpu).
#include "pch.h"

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
} // namespace

/** @brief [DebugChannelTest] 루프백이 아닌 주소에 묶으라고 하면 서지 않는다 */
SW_TEST_CASE( DebugChannelTest, RefusesANonLoopbackAddress )
{
    NetAddress remote;
    SW_REQUIRE_TRUE( NetAddress::parse( "192.168.0.10:0", 0, remote ) );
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

SW_TEST_FILE_END()
