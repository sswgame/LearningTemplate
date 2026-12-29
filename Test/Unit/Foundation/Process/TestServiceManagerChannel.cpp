// ServiceManagerChannel — systemd 가 준 환경을 읽고, 준비됨 · 생존 · 내려감을 그 소켓에 보낸다. 실제 소켓에 닿는지는 `LinuxKernel/TestServiceManagerChannelSocket.cpp` 가 본다.
#include "pch.h"

#include "Foundation/Process/ServiceManagerChannel.h"
#include "Framework/ScopedEnvironmentVariable.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestServiceManagerChannel )

using namespace sw;

namespace
{
    /** @struct ServiceManagerChannelTestAccess @brief `ServiceManagerChannel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceManagerChannelTestAccess
    {
        static constexpr const utf8* kWatchdogIntervalField = "_watchdogInterval";

        static Duration getWatchdogInterval( const ServiceManagerChannel& self ) { return test::ReflectedFieldRead::readReference<Duration>( self, kWatchdogIntervalField ); }
    };

    /** @brief 이 케이스 동안 systemd 가 준 환경입니다. 빈 글은 없는 변수와 같이 읽힌다. */
    struct ServiceEnvironment
    {
        test::ScopedEnvironmentVariable _address;
        test::ScopedEnvironmentVariable _timeout;
        test::ScopedEnvironmentVariable _process;

        ServiceEnvironment( string_view address, string_view timeout, string_view process )
            : _address{ "NOTIFY_SOCKET", address }
            , _timeout{ "WATCHDOG_USEC", timeout }
            , _process{ "WATCHDOG_PID", process }
        {
        }
    };
} // namespace

/** @brief systemd 가 띄우지 않은 서버는 알리지 않고 그대로 돈다. */
SW_TEST_CASE( ServiceManagerChannelTest, WithoutASocketNothingIsSent )
{
    const ServiceEnvironment environment{ "", "20000000", "" };
    ServiceManagerChannel   channel;
    SW_REQUIRE_TRUE( channel.initialize() );
    SW_EXPECT_TRUE( channel.notifyReady() );
    SW_EXPECT_TRUE( ServiceManagerChannelTestAccess::getWatchdogInterval( channel ) == Duration::zero() );
    channel.updateWatchdog( MonotonicNanoseconds{ 1 } );
    channel.notifyStopping();
}

/** @brief 생존 알림은 시한의 1/4 마다 나가고, 다른 프로세스의 감시(`WATCHDOG_PID`)는 따르지 않는다. */
SW_TEST_CASE( ServiceManagerChannelTest, WatchdogIntervalFollowsTheTimeout )
{
    {
        const ServiceEnvironment environment{ "/run/systemd/notify", "20000000", to_string( Process::getCurrentProcessID() ) };
        ServiceManagerChannel   channel;
        SW_REQUIRE_TRUE( channel.initialize() );
        SW_EXPECT_TRUE( ServiceManagerChannelTestAccess::getWatchdogInterval( channel ) == Duration::fromSeconds( 5 ) );
    }
    const ServiceEnvironment environment{ "@sw/notify", "20000000", to_string( Process::getCurrentProcessID() + 1 ) };
    ServiceManagerChannel   channel;
    SW_REQUIRE_TRUE( channel.initialize() );
    SW_EXPECT_TRUE( ServiceManagerChannelTestAccess::getWatchdogInterval( channel ) == Duration::zero() );
}

/** @brief 보낼 수 없는 주소는 기동을 멈춘다: 상대 경로 · 이름 없는 추상 주소 · `vsock:` · `sun_path` 를 넘는 길이. */
SW_TEST_CASE( ServiceManagerChannelTest, UnusableAddressStopsTheStart )
{
    string tooLong{ "/" };
    tooLong.append( string( 200, 'a' ) );
    SW_EXPECT_LOG( "ServiceManager.BadSocketAddress" );
    for ( const string& address : { string( "run/notify" ), string( "@" ), string( "vsock:2:1234" ), tooLong } )
    {
        const ServiceEnvironment environment{ address, "", "" };
        ServiceManagerChannel   channel;
        SW_EXPECT_FALSE( channel.initialize() );
    }
}

/** @brief 감시 시한이 숫자가 아니거나 0 이거나 나노초로 넘치면 기동을 멈춘다(감시 없이 조용히 뜨지 않는다). */
SW_TEST_CASE( ServiceManagerChannelTest, UnreadableWatchdogTimeoutStopsTheStart )
{
    SW_EXPECT_LOG( "ServiceManager.BadWatchdogTimeout" );
    for ( const utf8* pTimeout : { "0", "-1", "20s", "99999999999999999999" } )
    {
        const ServiceEnvironment environment{ "/run/systemd/notify", pTimeout, "" };
        ServiceManagerChannel   channel;
        SW_EXPECT_FALSE( channel.initialize() );
    }
}

SW_TEST_FILE_END()
