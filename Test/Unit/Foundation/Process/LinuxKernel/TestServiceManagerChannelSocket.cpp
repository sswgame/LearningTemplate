// ServiceManagerChannel 가 실제 AF_UNIX 데이터그램 소켓에 보내는 글. 추상 주소(`@`)가 Linux 커널의 것이라 `LinuxKernel/` 에 둔다.
#include "pch.h"

#include "Foundation/Process/ServiceManagerChannel.h"
#include "Framework/ScopedEnvironmentVariable.h"
#include "Framework/TestCaseRegistration.h"

#include <cstddef>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

SW_TEST_FILE_BEGIN( TestServiceManagerChannelSocket )

using namespace sw;

namespace
{
    struct ServiceManagerChannelSocketTestInternal
    {
        /** @brief 이 프로세스만 쓰는 추상 주소입니다(나란히 도는 테스트 프로세스와 겹치지 않는다). */
        static string makeAddress( string_view prefix )
        {
            string address{ prefix };
            address.append( to_string( Process::getCurrentProcessID() ) );
            return address;
        }
    };

    /** @brief systemd 자리의 받는 소켓입니다. 추상 주소라 파일을 남기지 않는다. */
    class NotifySocket
    {
    public:
        explicit NotifySocket( const string& address )
            : _descriptor{ ::socket( AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0 ) }
        {
            sockaddr_un native{};
            native.sun_family = AF_UNIX;
            Memory::copy( native.sun_path, address.data(), address.size() );
            native.sun_path[0] = '\0'; // `@` 자리가 NUL 인 것이 추상 주소다
            const socklen_t length = static_cast<socklen_t>( offsetof( sockaddr_un, sun_path ) + address.size() );
            SW_EXPECT_EQUAL( 0, ::bind( _descriptor, reinterpret_cast<const sockaddr*>( &native ), length ) );
        }
        ~NotifySocket() { ::close( _descriptor ); }

        NotifySocket( const NotifySocket& )            = delete;
        NotifySocket& operator=( const NotifySocket& ) = delete;

        /** @brief 와 있는 글 하나입니다. 없으면 빈 글이다. */
        string receive()
        {
            utf8          arrText[64]{};
            const ssize_t size = ::recv( _descriptor, arrText, sizeof( arrText ), MSG_DONTWAIT );
            return size > 0 ? string( arrText, static_cast<size_t>( size ) ) : string{};
        }

    private:
        int32 _descriptor;
    };
} // namespace

/** @brief 준비됨 · 생존 · 내려감이 차례로 닿고, 생존은 간격 안에서 한 번만 나간다. */
SW_TEST_CASE( ServiceManagerChannelSocketTest, MessagesReachTheServiceManager )
{
    const string                          socketAddress = ServiceManagerChannelSocketTestInternal::makeAddress( "@sw-notify-test-" );
    NotifySocket                          serviceManager{ socketAddress };
    const test::ScopedEnvironmentVariable address{ "NOTIFY_SOCKET", socketAddress };
    const test::ScopedEnvironmentVariable timeout{ "WATCHDOG_USEC", "20000000" };
    const test::ScopedEnvironmentVariable process{ "WATCHDOG_PID", "" };
    ServiceManagerChannel                 channel;
    SW_REQUIRE_TRUE( channel.initialize() );

    SW_EXPECT_TRUE( channel.notifyReady() );
    SW_EXPECT_EQUAL( string( "READY=1" ), serviceManager.receive() );

    const MonotonicNanoseconds start = MonotonicNanoseconds{} + Duration::fromSeconds( 100 );
    channel.updateWatchdog( start );
    SW_EXPECT_EQUAL( string( "WATCHDOG=1" ), serviceManager.receive() );
    channel.updateWatchdog( start + Duration::fromSeconds( 4 ) );
    SW_EXPECT_EQUAL( string{}, serviceManager.receive() );
    channel.updateWatchdog( start + Duration::fromSeconds( 5 ) );
    SW_EXPECT_EQUAL( string( "WATCHDOG=1" ), serviceManager.receive() );

    channel.notifyStopping();
    SW_EXPECT_EQUAL( string( "STOPPING=1" ), serviceManager.receive() );
}

/** @brief 받는 쪽이 없으면 준비됨은 실패로 알린다(systemd 가 기동 시한까지 기다리다 끝내기 전에 서버가 스스로 멈춘다). */
SW_TEST_CASE( ServiceManagerChannelSocketTest, ReadyFailsWithoutAReceiver )
{
    SW_EXPECT_LOG( "ServiceManager.ReadyNotSent" );
    const string                          socketAddress = ServiceManagerChannelSocketTestInternal::makeAddress( "@sw-notify-nobody-" );
    const test::ScopedEnvironmentVariable address{ "NOTIFY_SOCKET", socketAddress };
    const test::ScopedEnvironmentVariable timeout{ "WATCHDOG_USEC", "" };
    ServiceManagerChannel                 channel;
    SW_REQUIRE_TRUE( channel.initialize() );
    SW_EXPECT_FALSE( channel.notifyReady() );
}

SW_TEST_FILE_END()
