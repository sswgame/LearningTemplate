#include "pch.h"

#include "Engine/Network/Session/NetSessionParams.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/DevOnlineExtension.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Network/Session/NetConnectSecurity.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Foundation/Network/Transport/Stream/ProxyProtocolAcceptTransport.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /**
         * @struct NetSessionDevExtension
         * @brief 게임 포트의 개발 대체물 — 평문(`LanUnsecured`) 게임 포트를 루프백 밖에 여는 허용입니다(`DevOnlineExtension.h`).
         * @details 값이 걸려 있지 않은 구성(배포)은 평문 공개 포트를 거절한다(`NetSessionParams::tryMakeServer`). 구성 이름으로 묻지 않고 등록으로 묻는다 — 다른 개발 대체물과 같은 길이다.
         */
        struct NetSessionDevExtension
        {
            SW_DECLARE_DEV_ONLINE_EXTENSION( NetSessionDevExtension );
        };

        constexpr NetSessionDevExtension kNetSessionDevExtension{};
    } // namespace

    SW_DEFINE_DEV_ONLINE_EXTENSION( NetSessionDevExtension, "a plaintext game port outside loopback (_bGameConnectTicket off)" )
    SW_REGISTER_DEV_ONLINE_EXTENSION( NetSessionDevExtension, kNetSessionDevExtension );

    /**
     * @brief `-gv_netConnectAddress=<주소:포트>`: 게임 인스턴스가 그 서버에 클라이언트로 붙습니다(비면 끄기). 포트를 빼면 7777 입니다.
     * @details 배포 클라이언트도 이것으로 서버에 붙으므로 Shipping 에도 등록한다(언리얼 실행 인자 URL 의 자리).
     * @note PowerShell 은 점이 든 인자를 쪼갠다 — 따옴표로 감쌀 것.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalString, gv_netConnectAddress, "", "클라이언트로 붙을 게임 서버 주소 (주소:포트, 비면 끄기)" );

    optional<NetSessionParams> NetSessionParams::tryMakeLaunch( const NetSessionLaunchOverrideDelegate& launchOverride, NetConnectSecurity& connectSecurity )
    {
        NetSessionParams params;
        if ( launchOverride.isBound() )
            params = launchOverride();
        const bool bConnect = gv_netConnectAddress.get().empty() == false;
        // 공유 형식(`ServerConfig`)만 찾는다 — 서버 서비스 문맥(`Engine/Network/Server/`)은 클라이언트 구성에 없다. 걸려 있으면 전용 서버다.
        const ServerConfig* pServerConfig = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<const ServerConfig>() : nullptr;
        if ( params._role != NetSessionRole::None )
        {
            // 두 역할을 함께 주면 어느 쪽을 바랐는지 모른다 — 한쪽을 골라 띄우지 않는다.
            if ( bConnect )
            {
                SW_LOG_ERROR_ID( "NetSessionSubsystem.LaunchOverrideAndConnect", "Both the launch override (listen port) and gv_netConnectAddress are set - pick one role" );
                return nullopt;
            }
            // 전용 서버는 덮어쓴 포트도 키트를 세운 뒤에 받는다(`ServerApp` 이 `startListening` 을 부른다).
            if ( params._role == NetSessionRole::Server )
            {
                params._bDeferListen = pServerConfig != nullptr;
                params._bLocalPlayer = pServerConfig == nullptr;
                if ( pServerConfig != nullptr )
                {
                    params._hostSettings._maxConnections = pServerConfig->_maxGameConnectionsPerShard; // 포트만 덮어쓴다. 상한은 서버 설정이 정한다
                    params._limit                        = pServerConfig->_netLimit;
                }
            }
            return params;
        }
        if ( bConnect == false )
        {
            // 덮어쓰기가 없으면 전용 서버는 서버 설정의 게임 포트를 연다. 리슨 호스트(App) · 테스트는 서버 설정이 걸려 있지 않아 열지 않는다.
            if ( pServerConfig == nullptr )
                return NetSessionParams{};
            return tryMakeServer( *pServerConfig, connectSecurity );
        }
        // 기동 때 한 번 막고 푼다 — HTTP 클라이언트의 해석 스레드와 같은 해석기다(이름 · hosts 파일 · 점 넷 숫자).
        const bool bResolved = PlatformSocketUtil::tryResolveAddress( gv_netConnectAddress.get(), kDefaultPort, params._serverAddress );
        if ( bResolved == false || params._serverAddress.isValid() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.GvNetConnectAddressDidNot", "gv_netConnectAddress '%#' did not resolve to an IP address with a port", gv_netConnectAddress.get() );
            return nullopt;
        }
        params._role = NetSessionRole::Client;
        return params;
    }

    optional<NetSessionParams> NetSessionParams::tryMakeServer( const ServerConfig& config, NetConnectSecurity& connectSecurity )
    {
        if ( ValidationContext::validateAndReport( config, "Server config" ) == false )
            return nullopt; // 설정 읽기와 같은 검사다 — 읽기를 거치지 않고 만든 설정(테스트 · 도구)도 같은 규칙을 지난다
        NetAddress listenAddress;
        if ( NetAddress::parse( config._listenAddress, 0, listenAddress ) == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigListenAddressNot", "Server config _listenAddress '%#' is not an IP address - the game port stays closed", config._listenAddress.c_str() );
            return nullopt;
        }
        // UDP 전송은 루프백 · 모든 인터페이스 두 가지로만 묶는다(주소군마다 — `::` 는 이중 스택). 다른 주소를 조용히 모든 인터페이스로 바꾸지 않는다.
        const bool bLoopbackOnly = listenAddress.isLoopback();
        const bool bAnyInterface = listenAddress.isAnyInterface();
        if ( bLoopbackOnly == false && bAnyInterface == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigListenAddressGame", "Server config _listenAddress '%#' - the game port binds only 0.0.0.0, 127.0.0.1, :: or ::1",
                             config._listenAddress.c_str() );
            return nullopt;
        }
        if ( config._gamePort < 0 || constant::network::kMaxPort < config._gamePort )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigGamePortNot", "Server config _gamePort %# is not a UDP port - the game port stays closed", config._gamePort );
            return nullopt;
        }
        // 샤드 배치(한 포트 나누기는 리눅스만 · 샤드 여럿은 고정 포트)는 `validate` 한 곳이 거절한다 — 다른 플랫폼에서 연이은 포트로 바꿔 열지 않는다.
        NetSessionParams params;
        params._role             = NetSessionRole::Server;
        params._limit            = config._netLimit;
        params._listenPort       = static_cast<uint16>( config._gamePort );
        params._shardCount       = config._gamePortShardCount;
        params._bLoopbackOnly    = bLoopbackOnly;
        params._listenFamily     = listenAddress._family;
        params._bShardsSharePort = config._bGamePortReuse;
        params._bDeferListen     = true; // 서버 설정 세션은 호스트가 키트를 세운 뒤 받는다(`startListening`)

        params._hostSettings._maxConnections = config._maxGameConnectionsPerShard;
        if ( config._gameStreamPort < 0 || constant::network::kMaxPort < config._gameStreamPort )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigStreamPort", "Server config _gameStreamPort %# is not a TCP port - the game port stays closed", config._gameStreamPort );
            return nullopt;
        }
        params._streamListenPort                  = static_cast<uint16>( config._gameStreamPort );
        params._maxStreamConnectionsPerRemote     = config._maxGameStreamConnectionsPerRemote;
        params._streamHandshakeTimeout            = config._gameStreamHandshakeTimeout;
        expected<vector<uint32>> listTrustedProxy = ProxyProtocolAcceptTransport::parseTrustedProxies( config._listGameStreamTrustedProxy );
        if ( listTrustedProxy.has_value() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigStreamProxy", "Server config _listGameStreamTrustedProxy: %# - the game port stays closed", listTrustedProxy.error() );
            return nullopt;
        }
        params._listStreamTrustedProxy = std::move( *listTrustedProxy );
        if ( params.validate() == false )
            return nullopt;
        if ( config._bGameConnectTicket )
        {
            // 접속 티켓: 게임 포트를 암호화하고 연결을 계정 키트가 낸 티켓의 세션 비밀에 묶는다. 인증기는 서버 서비스가 선 뒤에 묶이므로
            // 자리(`NetConnectSecurity`)를 끼워 두고, `startListening` 은 묶인 뒤에만 받는다. 암호 제공자가 없으면(게임 인스턴스가 안 넣었다) 열지 않는다.
            INetSecurityProvider* pProvider = connectSecurity.findProvider();
            if ( pProvider == nullptr )
            {
                SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigBGameConnectTicketNeeds", "Server config _bGameConnectTicket needs the network security provider (GameFramework) - the game port stays closed" );
                return nullopt;
            }
            params._hostSettings._security._mode           = NetSecurityMode::Encrypted;
            params._hostSettings._security._pProvider      = pProvider;
            params._hostSettings._security._pAuthenticator = &connectSecurity;
        }
        // 개발 허용(`NetSessionDevExtension`)이 없는 서버(배포)는 평문(`LanUnsecured`) 게임 포트를 루프백 밖에 열지 않는다. 공개 포트는 접속 티켓(암호화 + 세션 비밀 결속)이 있어야 한다.
        // 언리얼 · 유니티 NGO 는 평문이 기본이고 암호화가 선택이다 — 여기서는 기본을 닫고 LAN 파티 같은 평문 운영은 루프백 · 개발 빌드로만 남긴다.
        const bool bPlainPublicPort = DevOnlineExtension<NetSessionDevExtension>::isRegistered() == false && params._hostSettings._security._mode == NetSecurityMode::LanUnsecured && params._bLoopbackOnly == false;
        if ( bPlainPublicPort )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ShippingServerOpensNon", "A shipping server opens a non-loopback game port only with _bGameConnectTicket (encrypted, session-bound) - the game port stays closed" );
            return nullopt;
        }
        return params;
    }

    optional<NetSessionParams> NetSessionParams::tryMakeTicketClient( const NetAddress& serverAddress, const NetConnectCredentials& credentials, const NetConnectSecurity& connectSecurity )
    {
        if ( serverAddress.isValid() == false || credentials._tokenSize <= 0 )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.TicketClientNeedsServer", "A ticket client needs a server address and a game connect ticket" );
            return nullopt;
        }
        INetSecurityProvider* pProvider = connectSecurity.findProvider();
        if ( pProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.TicketClientNeedsNetwork", "A ticket client needs the network security provider (GameFramework) - it does not connect without credentials instead" );
            return nullopt;
        }
        optional<NetSessionParams> params{ NetSessionParams{} }; // 결과 자리에 바로 채운다 — 지역 값에서 옮기면 티켓 비밀의 사본이 하나 는다
        params->_role                              = NetSessionRole::Client;
        params->_serverAddress                     = serverAddress;
        params->_credentials                       = credentials;
        params->_hostSettings._security._mode      = NetSecurityMode::Encrypted;
        params->_hostSettings._security._pProvider = pProvider;
        return params;
    }

    bool NetSessionParams::validate() const
    {
        const bool bClientLayout = _shardCount == 1 && _bShardsSharePort == false && _streamListenPort == 0;
        if ( _role != NetSessionRole::Server && bClientLayout == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionClientShards", "클라이언트 세션은 샤드 하나만 열고 포트 나누기 · 스트림 포트가 없다(샤드 %# 개, 스트림 포트 %#)", _shardCount, _streamListenPort );
            return false;
        }
        const utf8* pError = ServerConfig::validateShardLayout( _listenPort, _shardCount, _bShardsSharePort, _streamListenPort, _maxStreamConnectionsPerRemote, _streamHandshakeTimeout );
        if ( pError != nullptr )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionShardLayout", "넷 세션 포트 %# 샤드 %# 개(스트림 포트 %#): %#", _listenPort, _shardCount, _streamListenPort, pError );
            return false;
        }
        const bool bEncryptedClient = _role == NetSessionRole::Client && _hostSettings._security._mode == NetSecurityMode::Encrypted;
        if ( _credentials._tokenSize > 0 && bEncryptedClient == false )
        {
            // 티켓은 암호화된 클라이언트 연결에만 실린다 — 평문 연결에 비밀을 실어 보내지 않는다.
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionParamsCarry", "Net session params carry a game connect ticket but are not an encrypted client - use NetSessionParams::tryMakeTicketClient" );
            return false;
        }
        return true;
    }

    int32 NetSessionParams::getStreamShardCount() const
    {
        if ( _streamListenPort == 0 )
            return 0;
        return _bShardsSharePort ? 1 : _shardCount;
    }
} // namespace sw
