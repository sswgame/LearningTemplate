#include "pch.h"

#include "Engine/Config/ServerConfig.h"

#include "Core/Base/Constants.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/ProxyProtocolAcceptTransport.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct ServerConfigInternal
        {
            /** @brief 리눅스만 한 포트를 `SO_REUSEPORT` 로 나눌 수 있다(`UDPPortSharing::ReusePort`). */
#if defined( SW_PLATFORM_LINUX )
            static constexpr bool kbCanSharePort = true;
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
            static constexpr bool kbCanSharePort = false;
#else
    #error "Unsupported platform"
#endif
        };
    } // namespace
} // namespace sw

namespace sw
{
    void ServerConfig::validate( ValidationContext& context ) const
    {
        // UDP 전송은 루프백 · 모든 인터페이스 두 가지로만 묶는다(주소군마다, `::` 는 이중 스택). 다른 주소를 모든 인터페이스로 바꿔 열지 않는다.
        NetAddress listenAddress;
        if ( NetAddress::parse( _listenAddress, 0, listenAddress ) == false )
            context.addError( "ServerConfig.ListenAddressInvalid", "_listenAddress '%#' is not an IP address", _listenAddress );
        else if ( listenAddress.isLoopback() == false && listenAddress.isAnyInterface() == false )
            context.addError( "ServerConfig.ListenAddressNotBindable", "_listenAddress '%#' - the game port binds only 0.0.0.0, 127.0.0.1, :: or ::1", _listenAddress );

        NetAddress adminAddress;
        const bool bAdminAddressValid = NetAddress::parse( _adminListenAddress, 0, adminAddress ) && adminAddress.isLoopbackOrPrivate();
        if ( _adminServicePort > 0 && bAdminAddressValid == false )
            context.addError( "ServerConfig.AdminListenAddressPublic", "_adminListenAddress '%#' must be a loopback or private IP address (the GM port is never public)", _adminListenAddress );

        // 샤드 여럿은 고정된 첫 포트가 있어야 한다 — 배정이 "첫 포트 + 샤드" 를 알려 주므로 운영체제가 고른 포트(0)로는 계약을 지킬 수 없다.
        if ( _gamePortShardCount > 1 && _gamePort == 0 )
            context.addError( "ServerConfig.ShardsNeedFixedPort", "_gamePortShardCount %# on _gamePort 0 - shards need a fixed first port", _gamePortShardCount );
        if ( _bGamePortReuse && ( _gamePortShardCount < 2 || ServerConfigInternal::kbCanSharePort == false ) )
            context.addError( "ServerConfig.PortReuseUnavailable", "_bGamePortReuse is for a Linux server with 2 or more shards (%# shard(s))", _gamePortShardCount );
        const int32 shardPortCount = _bGamePortReuse ? 1 : _gamePortShardCount;
        if ( constant::network::kMaxPort < _gamePort + shardPortCount - 1 )
            context.addError( "ServerConfig.ShardsPastPortRange", "game shard ports from %# (%# port(s)) run past the UDP port range", _gamePort, shardPortCount );

        if ( _gameStreamPort != 0 )
        {
            if ( _maxGameStreamConnectionsPerRemote < 1 || _gameStreamHandshakeTimeoutSeconds <= Duration::zero() )
                context.addError( "ServerConfig.StreamLimitsMissing", "_gameStreamPort is open - _maxGameStreamConnectionsPerRemote and _gameStreamHandshakeTimeoutSeconds must be above 0" );
            if ( constant::network::kMaxPort < _gameStreamPort + shardPortCount - 1 )
                context.addError( "ServerConfig.StreamPastPortRange", "stream shard ports from %# (%# port(s)) run past the TCP port range", _gameStreamPort, shardPortCount );
        }

        const expected<vector<uint32>> listTrustedProxy = ProxyProtocolAcceptTransport::parseTrustedProxies( _listGameStreamTrustedProxy );
        if ( listTrustedProxy.has_value() == false )
            context.addError( "ServerConfig.TrustedProxyInvalid", "_listGameStreamTrustedProxy: %# ('%#')", listTrustedProxy.error().message(), listTrustedProxy.error().detail() );
    }
} // namespace sw
