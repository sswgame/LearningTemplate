#include "pch.h"

#include "Engine/System/Config/Network/ServerConfig.h"

#include "Core/Base/Constants.h"

#include "sw/config/ScriptReadMembers/ServerConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Network/Transport/Stream/ProxyProtocolAcceptTransport.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    Duration ServerConfig::getStopTimeout() const
    {
        constexpr Duration kStopMargin = Duration::fromSeconds( 30 ); // server_image.py 의 STOP_MARGIN_SECONDS 와 같은 값
        return _drainWait + _shutdownGrace + kStopMargin;
    }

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

        // 파일 읽기는 필수 · 범위 규칙(`PROPERTY`)이 먼저 거절한다. 코드로 만든 설정(테스트 · 도구)은 여기서 멈춘다.
        if ( _maxGameConnectionsPerShard < 1 )
            context.addError( "ServerConfig.GameConnectionLimitMissing", "_maxGameConnectionsPerShard %# - 게임 포트 샤드의 연결 상한은 1 이상이어야 한다", _maxGameConnectionsPerShard );

        const utf8* pShardError = validateShardLayout( _gamePort, _gamePortShardCount, _bGamePortReuse, _gameStreamPort, _maxGameStreamConnectionsPerRemote, _gameStreamHandshakeTimeout );
        if ( pShardError != nullptr )
            context.addError( "ServerConfig.ShardLayoutInvalid", "_gamePort %# · _gamePortShardCount %# · _gameStreamPort %#: %#", _gamePort, _gamePortShardCount, _gameStreamPort, pShardError );

        const expected<vector<uint32>> listTrustedProxy = ProxyProtocolAcceptTransport::parseTrustedProxies( _listGameStreamTrustedProxy );
        if ( listTrustedProxy.has_value() == false )
            context.addError( "ServerConfig.TrustedProxyInvalid", "_listGameStreamTrustedProxy: %#", listTrustedProxy.error() );
    }

    const utf8* ServerConfig::validateShardLayout( int32 firstPort, int32 shardCount, bool bSharePort, int32 streamPort, int32 maxStreamPerRemote, Duration streamHandshakeTimeout )
    {
        if ( shardCount < 1 )
            return "샤드는 1 개 이상이다";
        const bool bShareUnavailable = shardCount < 2 || PlatformSocketUtil::kCanShareUDPPort == false;
        if ( bSharePort && bShareUnavailable )
            return "한 포트 나누기는 샤드 2 개 이상인 리눅스 서버만 쓴다";
        // 배정이 "첫 포트 + 샤드" 를 알려 주므로 운영체제가 고른 포트(0)로는 계약을 지킬 수 없다.
        if ( shardCount > 1 && firstPort == 0 )
            return "샤드 여럿은 고정된 첫 포트가 있어야 한다";
        const int32 portCount = bSharePort ? 1 : shardCount; // 스트림 샤드도 UDP 샤드마다 하나, 한 포트를 나누면 하나다
        if ( constant::network::kMaxPort < firstPort + portCount - 1 )
            return "게임 샤드 포트가 UDP 포트 범위를 넘는다";
        if ( streamPort == 0 )
            return nullptr;
        if ( maxStreamPerRemote < 1 || streamHandshakeTimeout <= Duration::zero() )
            return "스트림 포트를 열면 원격마다 연결 상한과 핸드셰이크 시한이 0 보다 커야 한다";
        if ( constant::network::kMaxPort < streamPort + portCount - 1 )
            return "스트림 샤드 포트가 TCP 포트 범위를 넘는다";
        return nullptr;
    }
} // namespace sw
