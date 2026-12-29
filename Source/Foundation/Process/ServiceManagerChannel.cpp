#include "pch.h"

#include "Foundation/Process/ServiceManagerChannel.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <limits>

#if defined( SW_PLATFORM_WINDOWS )
#elif defined( SW_PLATFORM_POSIX )
    #include <cstddef>
    #include <sys/socket.h>
    #include <sys/un.h>
    #include <unistd.h>
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        struct ServiceManagerChannelInternal
        {
            /** @brief 받는 쪽 줄이 찼을 때입니다. 생존 알림은 게임 틱을 세우지 않게 버리고 다음 간격에 다시 보낸다. */
            ENUM()
            enum class FullQueue : uint8
            {
                Wait,
                Drop,
            };

            /** @brief 감시 시한 하나에 알림을 몇 번 보내는지입니다. 문서의 권고는 절반이지만, 한 번 버려져도 시한 안에 다시 닿도록 4 번 보낸다. */
            static constexpr int64 kPingPerWatchdogTimeout = 4;

#if defined( SW_PLATFORM_WINDOWS )
            static constexpr size_t kMaxAddressBytes = 107;

            static bool send( [[maybe_unused]] const string& address, [[maybe_unused]] string_view message, [[maybe_unused]] FullQueue fullQueue ) { return false; }
#elif defined( SW_PLATFORM_POSIX )
            static constexpr size_t kMaxAddressBytes = sizeof( sockaddr_un::sun_path ) - 1; ///< 경로 끝의 NUL 자리를 뺀다

            /** @brief 데이터그램 하나를 보냅니다. `@` 로 시작하는 주소는 Linux 추상 소켓이라 첫 글자를 NUL 로 바꾼다. */
            static bool send( const string& address, string_view message, FullQueue fullQueue )
            {
                sockaddr_un target{};
                target.sun_family = AF_UNIX;
                Memory::copy( target.sun_path, address.data(), address.size() );
                if ( target.sun_path[0] == '@' )
                    target.sun_path[0] = '\0';
                const int32 descriptor = socket( AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0 );
                if ( descriptor < 0 )
                    return false;
                const socklen_t length = static_cast<socklen_t>( offsetof( sockaddr_un, sun_path ) + address.size() );
                const int32     flags  = MSG_NOSIGNAL | ( fullQueue == FullQueue::Drop ? MSG_DONTWAIT : 0 );
                const ssize_t   sent   = sendto( descriptor, message.data(), message.size(), flags, reinterpret_cast<const sockaddr*>( &target ), length );
                ::close( descriptor );
                return sent == static_cast<ssize_t>( message.size() );
            }
#else
    #error "Unsupported platform"
#endif

            /** @brief 보낼 수 있는 주소면 true 입니다 — 절대 경로(`/`)나 추상 이름(`@`)이고 `sun_path` 에 든다. `vsock:`(가상 머신)은 서버가 뜨는 자리가 아니라 받지 않는다. */
            static bool isSupportedAddress( const string& address )
            {
                const bool bKnownPrefix = address[0] == '/' || address[0] == '@';
                return bKnownPrefix && address.size() > 1 && address.size() <= kMaxAddressBytes;
            }
        };
    } // namespace

    ServiceManagerChannel::ServiceManagerChannel()
        : _socketAddress{}
        , _watchdogInterval{}
        , _nextWatchdog{}
    {
    }

    bool ServiceManagerChannel::initialize()
    {
        string address;
        if ( Process::tryReadEnvironmentNonEmpty( "NOTIFY_SOCKET", address ) == false )
            return true;
        if ( ServiceManagerChannelInternal::isSupportedAddress( address ) == false )
        {
            SW_LOG_ERROR_ID( "ServiceManager.BadSocketAddress", "NOTIFY_SOCKET '%#' 은 알림을 보낼 수 있는 주소가 아니다(절대 경로나 '@' 추상 이름, %# 바이트까지)", address.c_str(),
                             static_cast<uint32>( ServiceManagerChannelInternal::kMaxAddressBytes ) );
            return false;
        }

        // WATCHDOG_PID 가 다른 프로세스면 그 프로세스의 감시다(sd_watchdog_enabled 와 같은 규칙).
        string     watchdogProcess;
        const bool bOtherProcess = Process::tryReadEnvironmentNonEmpty( "WATCHDOG_PID", watchdogProcess ) && watchdogProcess != to_string( Process::getCurrentProcessID() );
        string     timeoutText;
        if ( bOtherProcess == false && Process::tryReadEnvironmentNonEmpty( "WATCHDOG_USEC", timeoutText ) )
        {
            constexpr uint64 kMaxMicroseconds = static_cast<uint64>( std::numeric_limits<int64>::max() / constant::time::kNanosecondsPerMicrosecond );
            uint64           microseconds     = 0;
            if ( StringUtil::parseDecimalDigits( timeoutText, microseconds, kMaxMicroseconds ) == false || microseconds == 0 )
            {
                SW_LOG_ERROR_ID( "ServiceManager.BadWatchdogTimeout", "WATCHDOG_USEC '%#' 은 감시 시한(마이크로초)이 아니다", timeoutText.c_str() );
                return false;
            }
            _watchdogInterval = Duration::fromMicroseconds( static_cast<int64>( microseconds ) ) / ServiceManagerChannelInternal::kPingPerWatchdogTimeout;
        }
        _socketAddress = std::move( address );
        return true;
    }

    bool ServiceManagerChannel::notifyReady() const
    {
        if ( _socketAddress.empty() || ServiceManagerChannelInternal::send( _socketAddress, "READY=1", ServiceManagerChannelInternal::FullQueue::Wait ) )
            return true;
        SW_LOG_ERROR_ID( "ServiceManager.ReadyNotSent", "서비스 관리자('%#')에 준비됨을 알리지 못했다", _socketAddress.c_str() );
        return false;
    }

    void ServiceManagerChannel::notifyStopping() const
    {
        if ( _socketAddress.empty() || ServiceManagerChannelInternal::send( _socketAddress, "STOPPING=1", ServiceManagerChannelInternal::FullQueue::Wait ) )
            return;
        SW_LOG_WARNING_ID( "ServiceManager.StoppingNotSent", "서비스 관리자('%#')에 내려감을 알리지 못했다", _socketAddress.c_str() );
    }

    void ServiceManagerChannel::updateWatchdog( MonotonicNanoseconds now )
    {
        if ( _watchdogInterval == Duration::zero() || now < _nextWatchdog )
            return;
        _nextWatchdog = now + _watchdogInterval;
        if ( ServiceManagerChannelInternal::send( _socketAddress, "WATCHDOG=1", ServiceManagerChannelInternal::FullQueue::Drop ) == false )
            SW_LOG_WARNING_ID( "ServiceManager.WatchdogNotSent", "서비스 관리자('%#')에 생존을 알리지 못했다 - 다음 간격에 다시 보낸다", _socketAddress.c_str() );
    }
} // namespace sw

#include "ServiceManagerChannel.cpp.gen.inl"
