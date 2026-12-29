#include "pch.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_set.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Frame/EngineFrameHooks.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Network/Session/NetConnectSecurity.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/Network/ServerConfig.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/GameObjectHash.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpointThread.h"
#include "Foundation/Network/DevOnlineExtension.h"
#include "Foundation/Network/Message/NetStatsReport.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/NetEmulationTransport.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Network/Transport/ProxyProtocolAcceptTransport.h"
#include "Foundation/Network/Transport/StreamNetTransport.h"
#include "Foundation/Network/Transport/UDPNetTransport.h"
#include "Foundation/Network/Transport/WebSocketAcceptTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    /** @brief 샤드 하나의 운영 지표 시리즈입니다(레지스트리가 소유 — 걸지 않았으면 모두 nullptr). */
    struct NetSessionSubsystem::ShardMetrics
    {
        MetricGauge*                                   _pConnectionGauge{ nullptr };              ///< net_connections
        MetricCounter*                                 _pRejectedCounter{ nullptr };              ///< net_rejected_packets_total
        MetricCounter*                                 _pAuthenticationFailureCounter{ nullptr }; ///< net_authentication_failures_total
        MetricCounter*                                 _pReplayRejectedCounter{ nullptr };        ///< net_replay_rejected_packets_total
        EnumArray<NetDisconnectReason, MetricCounter*> _arrDisconnectCounter{};                   ///< net_disconnects_total, 사유가 첨자(None 은 비었다)
    };

    /** @brief 표의 방문자 — 종류 하나를 세션의 `receive` 오버로드로 넘긴다(지역 클래스는 템플릿 멤버를 가질 수 없어 여기 둔다). */
    struct NetSessionSubsystem::EngineMessageHandler::ReceiveVisitor
    {
        NetSessionSubsystem&     _session;
        const NetMessageContext& _context;
        BitReader&               _body;

        template <typename TMessage>
        NetHandleResult visit()
        {
            if constexpr ( NetMessageTraits<TMessage>::template isHandledBy<NetSessionSubsystem>() )
                return NetMessageDelivery::deliver<TMessage>( _session, _context, _body );
            else
                return NetHandleResult::Handled; // 마스크 밖이라 오지 않는다
        }
    };

    namespace
    {
        struct NetSessionSubsystemInternal
        {
            /** @brief 라우터 보류 시한의 시계(`NetMessageRouter::ClockFunction`) — 프레임 장벽으로 도는 동안은 엔진 시계다. */
            static MonotonicNanoseconds readRunClock() { return DeterministicRunUtil::getRunPolicy().getClock().now(); }

            /**
             * @brief 샤드 배치가 열 수 있는 모양인가입니다. 틀리면 오류 로그와 false 입니다(다른 배치로 대신 열지 않는다).
             * @details 클라이언트는 샤드 하나에 포트 나누기 · 스트림 포트가 없다. 서버 배치 규칙은 서버 설정 읽기와 같은 `ServerConfig::validateShardLayout` 하나가 본다.
             */
            static bool validateShardLayout( const NetSessionParams& params )
            {
                const bool bClientLayout = params._shardCount == 1 && params._bShardsSharePort == false && params._streamListenPort == 0;
                if ( params._role != NetSessionRole::Server && bClientLayout == false )
                {
                    SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionClientShards", "클라이언트 세션은 샤드 하나만 열고 포트 나누기 · 스트림 포트가 없다(샤드 %# 개, 스트림 포트 %#)", params._shardCount, params._streamListenPort );
                    return false;
                }
                const utf8* pError = ServerConfig::validateShardLayout( params._listenPort, params._shardCount, params._bShardsSharePort, params._streamListenPort, params._maxStreamConnectionsPerRemote,
                                                                        params._streamHandshakeTimeout );
                if ( pError != nullptr )
                {
                    SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionShardLayout", "넷 세션 포트 %# 샤드 %# 개(스트림 포트 %#): %#", params._listenPort, params._shardCount, params._streamListenPort, pError );
                    return false;
                }
                return true;
            }
            /** @brief 스트림 샤드 수입니다 — UDP 샤드마다 하나, 한 포트를 나누면 하나(연결은 커널이 나누지 않고 전송 하나가 받는다). */
            static int32 getStreamShardCount( const NetSessionParams& params )
            {
                if ( params._streamListenPort == 0 )
                    return 0;
                return params._bShardsSharePort ? 1 : params._shardCount;
            }
            /** @brief 스트림 전송의 설정입니다. */
            static StreamTransportDesc makeStreamConfig( const NetSessionParams& params )
            {
                StreamTransportDesc settings;
                settings._maxConnections = params._hostSettings._maxConnections * kStreamConnectionsPerSlot;
                // 보낼 줄이 차면 데이터그램을 버린다(UDP 와 같다) — 연결 하나가 1 초 남짓의 송신 상한까지만 쌓는다.
                settings._maxQueuedSendBytes     = MathUtil::max( params._hostSettings._maxBytesPerSecond, kNetMaxPacketSize );
                settings._sendHighWatermarkBytes = settings._maxQueuedSendBytes;
                settings._sendLowWatermarkBytes  = settings._maxQueuedSendBytes / 2;
                // 서버만 쓴다(받은 연결에만 잰다). 클라이언트 인자는 0 이다.
                settings._maxConnectionsPerRemote = params._maxStreamConnectionsPerRemote;
                settings._handshakeTimeout        = params._streamHandshakeTimeout;
                return settings;
            }
            /** @brief 서버가 @p port 에 여는 스트림 전송입니다 — 브라우저(WebSocket)와 원시 TCP 를 함께 받고, 프록시 뒤면 PROXY v2 머리를 먼저 읽는다(서비스 리슨과 같은 겹). 열지 못하면 nullptr 입니다. */
            static unique_ptr<INetTransport> createListenStream( const NetSessionParams& params, uint16 port )
            {
                unique_ptr<IStreamTransport> stream = StreamTransportFactory::createPlatformTransport();
                if ( params._listStreamTrustedProxy.empty() == false )
                    stream = make_unique<ProxyProtocolAcceptTransport>( std::move( stream ), params._listStreamTrustedProxy );
                stream                                   = make_unique<WebSocketAcceptTransport>( std::move( stream ) );
                unique_ptr<StreamNetTransport> transport = make_unique<StreamNetTransport>( std::move( stream ) );
                const bool                     bIpv6     = params._listenFamily == NetAddressFamily::Ipv6;
                const NetAddress               loopback  = bIpv6 ? NetAddress::makeIpv6Loopback( port ) : NetAddress::makeLoopback( port );
                const NetAddress               any       = bIpv6 ? NetAddress::makeIpv6AnyInterface( port ) : NetAddress::makeAnyInterface( port );
                if ( transport->listen( params._bLoopbackOnly ? loopback : any, makeStreamConfig( params ) ) == false )
                {
                    SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionStreamListen", "Net session could not listen on stream port %# (in use?)", port );
                    return nullptr;
                }
                return transport;
            }
            /** @brief 클라이언트가 서버에 거는 스트림 전송입니다. 시작도 못 하면 nullptr 입니다. */
            static unique_ptr<INetTransport> createClientStream( const NetSessionParams& params )
            {
                unique_ptr<StreamNetTransport> transport = make_unique<StreamNetTransport>( StreamTransportFactory::createPlatformTransport() );
                if ( transport->connect( params._serverAddress, makeStreamConfig( params ) ) == false )
                {
                    SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionStreamConnect", "Net session could not start a stream connection to %#", params._serverAddress.toString() );
                    return nullptr;
                }
                return transport;
            }
            /** @brief 받은 스트림 연결의 상한을 엔드포인트 자리의 몇 배로 두는지입니다 — 접속 절차 중이거나 끊긴 것을 아직 모르는 연결이 자리를 다 쓰지 않게. */
            static constexpr int32 kStreamConnectionsPerSlot = 2;
            /** @brief 초당 킬로비트(`NetConnectionStats::_sentBandwidth`)를 초당 바이트로 바꾸는 배수입니다(1000 / 8). */
            static constexpr float32 kBytesPerKilobit = 125.0f;
            /** @brief 와이어 버전(32 비트)을 적는 16 진 자릿수입니다. */

            /** @brief 붙은 연결들의 수치를 합칩니다(수 · 바이트는 합, 손실 · RTT 는 가장 큰 값). `net.stats` 와 `net.emulation stats` 가 같은 합을 쓴다. */
            static NetStatsReport sumConnectionStats( const ShardedNetPeers& peers )
            {
                NetStatsReport report;
                vector<int32>  listConnection;
                peers.collectConnected( listConnection );
                report._connectionCount = static_cast<int32>( listConnection.size() );
                for ( const int32 connectionID : listConnection )
                {
                    NetConnectionStats stats;
                    if ( peers.tryGetConnectionStats( connectionID, stats ) == false )
                        continue;
                    report._sentPacketCount += stats._sentPacketCount;
                    report._receivedPacketCount += stats._receivedPacketCount;
                    report._resentMessageCount += stats._resentMessageCount;
                    report._sentBytesPerSecond += stats._sentBandwidth * kBytesPerKilobit;
                    report._receivedBytesPerSecond += stats._receivedBandwidth * kBytesPerKilobit;
                    report._lossPercent     = MathUtil::max( report._lossPercent, stats._packetLoss * constant::ratio::kPercent<float32> );
                    report._rttMilliseconds = MathUtil::max( report._rttMilliseconds, stats._rtt * constant::time::kMillisecondsPerSecond );
                }
                return report;
            }
        };

        /**
         * @struct NetSessionDevExtension
         * @brief 게임 포트의 개발 대체물 — 평문(`LanUnsecured`) 게임 포트를 루프백 밖에 여는 허용입니다(`DevOnlineExtension.h`).
         * @details 값이 걸려 있지 않은 구성(배포)은 평문 공개 포트를 거절한다(`tryMakeServerParams`). 구성 이름으로 묻지 않고 등록으로 묻는다 — 다른 개발 대체물과 같은 길이다.
         */
        struct NetSessionDevExtension
        {
            static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const NetSessionDevExtension );
        };

        constexpr NetSessionDevExtension kNetSessionDevExtension{};
    } // namespace

    SW_DEFINE_DEV_ONLINE_EXTENSION( NetSessionDevExtension, "a plaintext game port outside loopback (_bGameConnectTicket off)" )
    SW_REGISTER_DEV_ONLINE_EXTENSION( NetSessionDevExtension, kNetSessionDevExtension );

    /**
     * @brief 합성 대조가 어긋난 뒤 끊기 전에 기다리는 시간(초)입니다.
     * @details 복제되는 태그(서버가 켠 데이터 레이어)는 양쪽이 다른 프레임에 바뀌어 잠깐 어긋나는 것이 정상이다. 회선이 나쁜 게임은 늘린다.
     */
    SW_GLOBAL_VARIABLE( float32, gv_netAssetDigestGraceSeconds, 5.0f, "합성 해시가 어긋난 클라이언트를 끊기 전에 기다리는 시간(초)" );
    /**
     * @brief `-gv_netConnectAddress=<주소:포트>`: 게임 인스턴스가 그 서버에 클라이언트로 붙습니다(비면 끄기). 포트를 빼면 7777 입니다.
     * @details 배포 클라이언트도 이것으로 서버에 붙으므로 Shipping 에도 등록한다(언리얼 실행 인자 URL 의 자리).
     * @note PowerShell 은 점이 든 인자를 쪼갠다 — 따옴표로 감쌀 것.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalString, gv_netConnectAddress, "", "클라이언트로 붙을 게임 서버 주소 (주소:포트, 비면 끄기)" );

    /**
     * @brief 포트 샤드 하나 — 소켓(UDP, 스트림 샤드 · 웹 클라이언트는 스트림 전송), 그것을 감싼 데코레이터(있으면), 호스트, 네트워크 스레드입니다.
     * @details 선언 순서가 소멸 순서를 정한다: 스레드 → 호스트 → 데코레이터 → 소켓(데코레이터는 안쪽 전송을 빌려 쓰고, 호스트는 데코레이터를 빌려 쓴다).
     */
    struct NetSessionSubsystem::Shard
    {
        unique_ptr<INetTransport> _transport{};
        unique_ptr<INetTransport> _decorator{}; ///< `_transport` 를 감싼 전송(`setTransportDecorator` — 개발 도구의 회선 흉내). 있으면 호스트가 이것을 쓴다
        NetEndpoint               _host{};
        NetEndpointThread         _thread{};
        ShardMetrics              _metrics{};  ///< 서버 — 운영 지표 시리즈(`linkMetricRegistry`)
        NetEndpointCounters       _reported{}; ///< 서버 — 지표에 옮긴 엔드포인트 셈(늘어난 만큼 = 지금 − 이것). 샤드와 함께 0 에서 시작한다
    };

    NetSessionSubsystem::NetSessionSubsystem( const AssetComposition& composition )
        : _listShard{}
        , _transportDecorator{}
        , _launchOverride{}
        , _peers{}
        , _router{}
        , _engineMessageHandler{ *this }
        , _routerSubscription{}
        , _connectSecurity{}
        , _tickWriter{}
        , _state{}
        , _listEventScratch{}
        , _listReplicaStat{}
        , _runWireContent{}
        , _pMetricRegistry{ nullptr }
        , _digestComparer{ composition }
        , _clientHostFrameNumber{ 0 }
    {
    }

    NetSessionSubsystem::~NetSessionSubsystem()
    {
        shutdown();
    }

    NetSessionLaunch NetSessionSubsystem::makeLaunchParams( NetSessionParams& outParams )
    {
        outParams                         = NetSessionParams{};
        const bool             bConnect   = gv_netConnectAddress.get().empty() == false;
        const NetSessionLaunch overridden = _launchOverride.isBound() ? _launchOverride( outParams ) : NetSessionLaunch::None;
        // 공유 형식(`ServerConfig`)만 찾는다 — 서버 서비스 문맥(`Engine/Network/Server/`)은 클라이언트 구성에 없다. 걸려 있으면 전용 서버다.
        const ServerConfig* pServerConfig = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<const ServerConfig>() : nullptr;
        if ( overridden != NetSessionLaunch::None )
        {
            // 두 역할을 함께 주면 어느 쪽을 바랐는지 모른다 — 한쪽을 골라 띄우지 않는다.
            if ( bConnect )
            {
                SW_LOG_ERROR_ID( "NetSessionSubsystem.LaunchOverrideAndConnect", "Both the launch override (listen port) and gv_netConnectAddress are set - pick one role" );
                outParams = NetSessionParams{};
                return NetSessionLaunch::Invalid;
            }
            // 전용 서버는 덮어쓴 포트도 키트를 세운 뒤에 받는다(`ServerApp` 이 `startListening` 을 부른다).
            const bool bOpenServer = overridden == NetSessionLaunch::Open && outParams._role == NetSessionRole::Server;
            if ( bOpenServer )
            {
                outParams._bDeferListen = pServerConfig != nullptr;
                outParams._bLocalPlayer = pServerConfig == nullptr;
                if ( pServerConfig != nullptr )
                    outParams._hostSettings._maxConnections = pServerConfig->_maxGameConnectionsPerShard; // 포트만 덮어쓴다. 상한은 서버 설정이 정한다
            }
            return overridden; // 틀린 값이면 덮어쓰기가 알리고 `Invalid` 다
        }
        if ( bConnect == false )
        {
            // 덮어쓰기가 없으면 전용 서버는 서버 설정의 게임 포트를 연다. 리슨 호스트(App) · 테스트는 서버 설정이 걸려 있지 않아 열지 않는다.
            if ( pServerConfig == nullptr )
                return NetSessionLaunch::None;
            return tryMakeServerParams( *pServerConfig, outParams ) ? NetSessionLaunch::Open : NetSessionLaunch::Invalid;
        }
        // 기동 때 한 번 막고 푼다 — HTTP 클라이언트의 해석 스레드와 같은 해석기다(이름 · hosts 파일 · 점 넷 숫자).
        const bool bResolved = PlatformSocketUtil::tryResolveAddress( gv_netConnectAddress.get(), kDefaultPort, outParams._serverAddress );
        if ( bResolved == false || outParams._serverAddress.isValid() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.GvNetConnectAddressDidNot", "gv_netConnectAddress '%#' did not resolve to an IP address with a port", gv_netConnectAddress.get() );
            return NetSessionLaunch::Invalid;
        }
        outParams._role = NetSessionRole::Client;
        return NetSessionLaunch::Open;
    }

    bool NetSessionSubsystem::tryMakeServerParams( const ServerConfig& config, NetSessionParams& outParams )
    {
        outParams = NetSessionParams{};
        if ( ValidationContext::validateAndReport( config, "Server config" ) == false )
            return false; // 설정 읽기와 같은 검사다 — 읽기를 거치지 않고 만든 설정(테스트 · 도구)도 같은 규칙을 지난다
        NetAddress listenAddress;
        if ( NetAddress::parse( config._listenAddress, 0, listenAddress ) == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigListenAddressNot", "Server config _listenAddress '%#' is not an IP address - the game port stays closed", config._listenAddress.c_str() );
            return false;
        }
        // UDP 전송은 루프백 · 모든 인터페이스 두 가지로만 묶는다(주소군마다 — `::` 는 이중 스택). 다른 주소를 조용히 모든 인터페이스로 바꾸지 않는다.
        const bool bLoopbackOnly = listenAddress.isLoopback();
        const bool bAnyInterface = listenAddress.isAnyInterface();
        if ( bLoopbackOnly == false && bAnyInterface == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigListenAddressGame", "Server config _listenAddress '%#' - the game port binds only 0.0.0.0, 127.0.0.1, :: or ::1",
                             config._listenAddress.c_str() );
            return false;
        }
        if ( config._gamePort < 0 || constant::network::kMaxPort < config._gamePort )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigGamePortNot", "Server config _gamePort %# is not a UDP port - the game port stays closed", config._gamePort );
            return false;
        }
        // 샤드 배치(한 포트 나누기는 리눅스만 · 샤드 여럿은 고정 포트)는 `validateShardLayout` 한 곳이 거절한다 — 다른 플랫폼에서 연이은 포트로 바꿔 열지 않는다.
        outParams._role             = NetSessionRole::Server;
        outParams._listenPort       = static_cast<uint16>( config._gamePort );
        outParams._shardCount       = config._gamePortShardCount;
        outParams._bLoopbackOnly    = bLoopbackOnly;
        outParams._listenFamily     = listenAddress._family;
        outParams._bShardsSharePort = config._bGamePortReuse;
        outParams._bDeferListen     = true; // 서버 설정 세션은 호스트가 키트를 세운 뒤 받는다(`startListening`)

        outParams._hostSettings._maxConnections = config._maxGameConnectionsPerShard;
        if ( config._gameStreamPort < 0 || constant::network::kMaxPort < config._gameStreamPort )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigStreamPort", "Server config _gameStreamPort %# is not a TCP port - the game port stays closed", config._gameStreamPort );
            outParams = NetSessionParams{};
            return false;
        }
        outParams._streamListenPort                     = static_cast<uint16>( config._gameStreamPort );
        outParams._maxStreamConnectionsPerRemote        = config._maxGameStreamConnectionsPerRemote;
        outParams._streamHandshakeTimeout               = config._gameStreamHandshakeTimeout;
        const expected<vector<uint32>> listTrustedProxy = ProxyProtocolAcceptTransport::parseTrustedProxies( config._listGameStreamTrustedProxy );
        if ( listTrustedProxy.has_value() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigStreamProxy", "Server config _listGameStreamTrustedProxy: %# - the game port stays closed", listTrustedProxy.error() );
            outParams = NetSessionParams{};
            return false;
        }
        outParams._listStreamTrustedProxy = *listTrustedProxy;
        if ( NetSessionSubsystemInternal::validateShardLayout( outParams ) == false )
        {
            outParams = NetSessionParams{};
            return false;
        }
        if ( config._bGameConnectTicket )
        {
            // 접속 티켓(OnlineKits F5): 게임 포트를 암호화하고 연결을 계정 키트가 낸 티켓의 세션 비밀에 묶는다. 인증기는 서버 서비스가 선 뒤에 묶이므로
            // 자리(`NetConnectSecurity`)를 끼워 두고, `startListening` 은 묶인 뒤에만 받는다. 암호 제공자가 없으면(게임 인스턴스가 안 넣었다) 열지 않는다.
            INetSecurityProvider* pProvider = _connectSecurity.findProvider();
            if ( pProvider == nullptr )
            {
                SW_LOG_ERROR_ID( "NetSessionSubsystem.ServerConfigBGameConnectTicketNeeds", "Server config _bGameConnectTicket needs the network security provider (GameFramework) - the game port stays closed" );
                outParams = NetSessionParams{};
                return false;
            }
            outParams._hostSettings._security._mode           = NetSecurityMode::Encrypted;
            outParams._hostSettings._security._pProvider      = pProvider;
            outParams._hostSettings._security._pAuthenticator = &_connectSecurity;
        }
        // U4: 개발 허용(`NetSessionDevExtension`)이 없는 서버(배포)는 평문(`LanUnsecured`) 게임 포트를 루프백 밖에 열지 않는다. 공개 포트는 접속 티켓(암호화 + 세션 비밀 결속)이 있어야 한다.
        // 언리얼 · 유니티 NGO 는 평문이 기본이고 암호화가 선택이다 — 여기서는 기본을 닫고 LAN 파티 같은 평문 운영은 루프백 · 개발 빌드로만 남긴다.
        const bool bPlainPublicPort = DevOnlineExtension<NetSessionDevExtension>::isRegistered() == false && outParams._hostSettings._security._mode == NetSecurityMode::LanUnsecured && outParams._bLoopbackOnly == false;
        if ( bPlainPublicPort )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ShippingServerOpensNon", "A shipping server opens a non-loopback game port only with _bGameConnectTicket (encrypted, session-bound) - the game port stays closed" );
            outParams = NetSessionParams{};
            return false;
        }
        return true;
    }

    bool NetSessionSubsystem::tryMakeTicketClientParams( const NetAddress& serverAddress, const NetConnectCredentials& credentials, NetSessionParams& outParams ) const
    {
        outParams = NetSessionParams{};
        if ( serverAddress.isValid() == false || credentials._tokenSize <= 0 )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.TicketClientNeedsServer", "A ticket client needs a server address and a game connect ticket" );
            return false;
        }
        INetSecurityProvider* pProvider = _connectSecurity.findProvider();
        if ( pProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.TicketClientNeedsNetwork", "A ticket client needs the network security provider (GameFramework) - it does not connect without credentials instead" );
            return false;
        }
        outParams._role                              = NetSessionRole::Client;
        outParams._serverAddress                     = serverAddress;
        outParams._credentials                       = credentials;
        outParams._hostSettings._security._mode      = NetSecurityMode::Encrypted;
        outParams._hostSettings._security._pProvider = pProvider;
        return true;
    }

    unique_ptr<INetTransport> NetSessionSubsystem::createUDPTransport( const NetSessionParams& params, uint16 transportPort )
    {
        unique_ptr<UDPNetTransport> transport = make_unique<UDPNetTransport>();
        // 클라이언트는 서버 주소가 정한다 — 다른 기계의 서버면 그 답을 받아야 하므로 루프백에만 묶을 수 없다.
        const bool             bServer       = params._role == NetSessionRole::Server;
        const bool             bLoopbackOnly = bServer ? params._bLoopbackOnly : params._serverAddress.isLoopback();
        const NetAddressFamily family        = bServer ? params._listenFamily : params._serverAddress._family;
        const UDPPortSharing   sharing       = params._bShardsSharePort ? UDPPortSharing::ReusePort : UDPPortSharing::Exclusive;
        if ( transport->open( transportPort, bLoopbackOnly, sharing, family ) == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionCouldNot", "Net session could not open UDP port %# (in use?)", transportPort );
            return nullptr;
        }
        return transport;
    }

    unique_ptr<NetSessionSubsystem::Shard> NetSessionSubsystem::createShard( const NetSessionParams& params, unique_ptr<INetTransport> transport, int32 shardIndex )
    {
        if ( transport == nullptr )
            return nullptr; // 만든 쪽이 알렸다
        unique_ptr<Shard> shard       = make_unique<Shard>();
        shard->_transport             = std::move( transport );
        INetTransport* pHostTransport = shard->_transport.get();
        // 건 데코레이터가 있으면 소켓을 감싼다(개발 도구의 회선 흉내 — 엔진은 무엇인지 모른다). nullptr 이면 그대로 쓴다.
        if ( _transportDecorator.isBound() )
            shard->_decorator = _transportDecorator( shardIndex, *shard->_transport );
        if ( shard->_decorator != nullptr )
            pHostTransport = shard->_decorator.get();
        if ( shard->_host.initialize( pHostTransport, params._hostSettings ) == false )
            return nullptr; // initialize 가 알렸다
        return shard;
    }

    bool NetSessionSubsystem::initialize( const NetSessionParams& requested )
    {
        if ( requested._role == NetSessionRole::Client )
            _onClientOpening.broadcast();
        shutdown();
        if ( requested._role == NetSessionRole::None )
            return false;
        if ( _runWireContent.has_value() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.WireContentNotSet", "Net session is opened before its wire content (content configuration, replicated types) is known - open it after the game registered them" );
            return false;
        }
        NetSessionParams params           = requested;
        params._hostSettings._wireVersion = combineWireContent( params._hostSettings._wireVersion, *_runWireContent ); // 여는 길(기동 인자 · 서버 설정 · 접속 티켓)마다 빠뜨릴 수 없게 여기 한 곳에서 섞는다
        // 송신 조절은 늘 엔진 설정 값이다. 고정 속도로 열지 않는다(막힌 회선에서 재전송을 키우는 것이 고정 버킷이다, 감사 N-11).
        engine::EngineScopeUtil::getSubsystem<EngineConfig>()._netSendThrottle.applyTo( params._hostSettings );
        if ( NetSessionSubsystemInternal::validateShardLayout( params ) == false )
            return false;
        const bool bHasTicket       = params._credentials._tokenSize > 0;
        const bool bEncryptedClient = params._role == NetSessionRole::Client && params._hostSettings._security._mode == NetSecurityMode::Encrypted;
        if ( bHasTicket && bEncryptedClient == false )
        {
            // 티켓은 암호화된 클라이언트 연결에만 실린다 — 평문 연결에 비밀을 실어 보내지 않는다.
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionParamsCarry", "Net session params carry a game connect ticket but are not an encrypted client - use tryMakeTicketClientParams" );
            return false;
        }
        const bool           bServer          = params._role == NetSessionRole::Server;
        const int32          streamShardCount = NetSessionSubsystemInternal::getStreamShardCount( params );
        vector<NetEndpoint*> listHost;
        for ( int32 shardIndex = 0; shardIndex < params._shardCount + streamShardCount; ++shardIndex )
        {
            // 샤드 n 은 첫 포트 + n(한 포트를 나누면 모두 첫 포트). 클라이언트는 운영체제가 고른 포트 하나다.
            // UDP 샤드 뒤에 스트림 샤드가 이어진다 — 키트 · 라우터는 둘을 가르지 않는다(연결 ID 만 다르다).
            const uint16              shardOffset   = params._bShardsSharePort ? uint16{ 0 } : static_cast<uint16>( shardIndex );
            const uint16              transportPort = bServer ? static_cast<uint16>( params._listenPort + shardOffset ) : uint16{ 0 };
            unique_ptr<INetTransport> transport;
            if ( shardIndex >= params._shardCount )
                transport = NetSessionSubsystemInternal::createListenStream( params, static_cast<uint16>( params._streamListenPort + ( shardIndex - params._shardCount ) ) );
            else if ( bServer == false && params._bStreamLink )
                transport = NetSessionSubsystemInternal::createClientStream( params );
            else
                transport = createUDPTransport( params, transportPort );
            unique_ptr<Shard> shard = createShard( params, std::move( transport ), shardIndex );
            if ( shard == nullptr )
            {
                shutdown();
                return false;
            }
            listHost.push_back( &shard->_host );
            _listShard.push_back( std::move( shard ) );
        }
        if ( _peers.initialize( listHost, params._hostSettings._maxConnections ) == false )
        {
            shutdown();
            return false;
        }
        if ( bServer )
        {
            _state._listenPort = _listShard.front()->_transport->getLocalAddress()._port;
            // 엔드포인트의 토큰 결속 규칙(`NetEndpoint::computeFeatureMask`)과 같다 — 암호화된 세션에 인증기가 끼워졌으면 자격 없는 연결은 들어오지 못한다.
            const NetSecurityDesc& security = params._hostSettings._security;
            _state._bTicketBound            = security._mode == NetSecurityMode::Encrypted && security._pAuthenticator != nullptr ? SW_TRUE : SW_FALSE;
            _state._bLocalPlayer            = params._bLocalPlayer ? SW_TRUE : SW_FALSE;
            for ( int32 shardIndex = 0; shardIndex < getShardCount(); ++shardIndex )
            {
                _listShard[static_cast<size_t>( shardIndex )]->_metrics = registerShardMetrics( shardIndex );
            }
        }
        // 엔진 영역은 역할마다 맡는 종류가 다르다(클라이언트: 서버 틱 · 종료 통지, 서버: 합성 해시). 키트 · 게임 영역과 겹치지 않으므로 거절되면 이 라우터를 다른 누가 엔진 영역에 썼다는 결함이다.
        _engineMessageHandler.setRole( params._role );
        _routerSubscription = _router.registerHandler( &_engineMessageHandler );
        if ( _routerSubscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionCouldNot3", "Net session could not claim the engine message range - another handler holds it" );
            shutdown();
            return false;
        }
        if ( bServer == false )
        {
            _state._serverAddress = params._serverAddress;
            _state._credentials   = params._credentials;
            _state._bTicketBound  = bHasTicket ? SW_TRUE : SW_FALSE;
            _state._connectFuture = startClientConnect();
        }
        // 미룬 서버는 소켓만 묶었다. 핸드셰이크는 읽지 않고 소켓에 쌓여 `startListening` 뒤에 인증기를 지난다.
        const bool bDeferred = bServer && params._bDeferListen;
        if ( bDeferred )
        {
            _state._deferredListen = params;
        }
        else if ( startShards( params ) == false )
        {
            shutdown();
            return false;
        }
        // 봉인기는 제공자의 모듈이 만든 객체다 — 제공자가 내려가기 전에 닫는다(종료 순서에 기대지 않는다).
        if ( INetSecurityProvider* const pProvider = params._hostSettings._security._pProvider )
            _providerRetiring = pProvider->subscribeRetiring( SW_DELEGATE_METHOD( Delegate<void()>, &NetSessionSubsystem::shutdown, this ) );
        _state._role = params._role;
        if ( GameTimeScaleSubsystem* const pTimeScale = engine::EngineScopeUtil::findSubsystem<GameTimeScaleSubsystem>() )
            _state._worldTimeShare = pTimeScale->shareWorldTime(); // 이 기계만 멈추면 상대보다 뒤처진다 — 정지 메뉴는 열려도 시간은 흐른다
        _state._wireContent = *_runWireContent;                    // 위의 shutdown 이 앞 세션 것을 지웠다 — 연 뒤에 적는다
        if ( _state._role == NetSessionRole::Client )
            SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionConnecting", "Net session connecting to %#", _state._serverAddress.toString() );
        else if ( bDeferred == false )
            logListening( params );
        return true;
    }

    bool NetSessionSubsystem::startListening()
    {
        if ( _state._deferredListen.has_value() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NoDeferredListen", "Net session has no server waiting to listen - open it with tryMakeServerParams (or the dedicated server launch) first" );
            return false;
        }
        if ( _state._deferredListen->_hostSettings._security._pAuthenticator == &_connectSecurity && _connectSecurity.isAuthenticatorBound() == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ListenBeforeAuthenticator",
                             "The ticket game port does not listen before an online kit binds the game connect authenticator (add the account kit 'gameConnect')" );
            return false;
        }
        const NetSessionParams params = std::move( *_state._deferredListen );
        _state._deferredListen.reset();
        if ( startShards( params ) == false )
        {
            shutdown();
            return false;
        }
        logListening( params );
        return true;
    }

    bool NetSessionSubsystem::startShards( const NetSessionParams& params )
    {
        if ( params._role == NetSessionRole::Server )
        {
            for ( const unique_ptr<Shard>& shard : _listShard )
            {
                if ( shard->_host.listen() == false )
                {
                    SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionCouldNot2", "Net session could not listen on port %#", shard->_transport->getLocalAddress()._port );
                    return false;
                }
            }
        }
        // 장벽으로 도는 동안은 `pollTransport` 가 엔진 시계로 갱신한다. 스레드를 띄우면 첫 갱신이 벽시계 시각을 연결에 찍어 두 시계가 섞인다
        if ( DeterministicRunUtil::getRunPolicy().getFrameBarrier() != nullptr )
            return true;
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            if ( shard->_thread.start( &shard->_host ) == false )
            {
                SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionCouldNot4", "Net session could not start its network thread" );
                return false;
            }
        }
        return true;
    }

    void NetSessionSubsystem::logListening( const NetSessionParams& params ) const
    {
        // 게임 콘텐츠 없이 붙는 도구(부하 봇)는 섞을 값을 계산할 수 없어 이 줄의 값을 받는다. 핸드셰이크에 드러나는 값이라 비밀이 아니다. 스크립트가 아래 줄을 기다린 뒤 읽으므로 먼저 남긴다.
        StringBuilder<constant::buffer::kMax64> wireVersion;
        wireVersion.appendFormat( "{\"%#\":\"%08x\"}", NetWireVersionLineKey::kWireVersion,
                                  params._hostSettings._wireVersion );
        SW_LOG_INFO_ID( "NetSessionSubsystem.ListenWireVersion", "%#", wireVersion.c_str() );
        if ( params._shardCount == 1 )
            SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionListeningUDP", "Net session listening on UDP port %#", _state._listenPort );
        else if ( params._bShardsSharePort )
            SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionListeningUDP", "Net session listening on UDP port %# (%# shards share the port)", _state._listenPort, params._shardCount );
        else
            SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionListeningUDP", "Net session listening on UDP port %# (%# shards, ports %#-%#)", _state._listenPort, params._shardCount, _state._listenPort, _state._listenPort + params._shardCount - 1 );
        const int32 streamShardCount = NetSessionSubsystemInternal::getStreamShardCount( params );
        if ( streamShardCount > 0 )
            SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionListeningStream", "Net session listening on stream port %# (%# port(s), browser clients)", params._streamListenPort, streamShardCount );
    }

    uint32 NetSessionSubsystem::combineWireContent( const uint32 wireVersion, const NetSessionWireContent& wireContent )
    {
        // 칸 차례가 곧 섞는 차례다. 0 인 칸은 건너뛴다 — 칸이 없는 실행(모드 없음 · 복제 타입 없음)의 버전은 예전 그대로다.
        uint32 version = wireVersion;
        for ( const uint64 hash : { wireContent._contentConfigHash, wireContent._replicatedSchemaHash } )
        {
            if ( hash != 0 )
                version = NetWireVersion::combine( { version, static_cast<uint32>( hash ), static_cast<uint32>( hash >> 32 ) } );
        }
        return version;
    }

    bool NetSessionSubsystem::openFromLaunch( const NetSessionWireContent& wireContent )
    {
        if ( isActive() )
        {
            // 리로드로 다시 선 게임 인스턴스 — 열린 세션과 연결을 이어받는다. 콘텐츠 구성 · 복제 스키마가 바뀌었으면 붙은 상대와 어긋나므로 잇지 않는다.
            if ( wireContent == _state._wireContent )
                return true;
            SW_LOG_ERROR_ID( "NetSessionSubsystem.ContentConfigChanged",
                             "The open net session was made with content config %# / replicated schema %# but the reloaded game has %# / %# - restart the session to change mods or replicated fields",
                             _state._wireContent._contentConfigHash, _state._wireContent._replicatedSchemaHash, wireContent._contentConfigHash, wireContent._replicatedSchemaHash );
            return false;
        }
        setRunWireContent( wireContent ); // 지금 열지 않아도 적는다 — 나중에 티켓으로 여는 세션도 같은 내용을 섞는다
        NetSessionParams params;
        switch ( makeLaunchParams( params ) )
        {
            case NetSessionLaunch::None:
            {
                return true;
            }
            case NetSessionLaunch::Open:
            {
                if ( initialize( params ) == false )
                    return false; // 실패는 initialize 가 알린다
                if ( wireContent._contentConfigHash != 0 )
                    SW_LOG_INFO_ID( "NetSessionSubsystem.ContentConfigFolded", "Net session wire version carries content config %#", wireContent._contentConfigHash );
                if ( wireContent._replicatedSchemaHash != 0 )
                    SW_LOG_INFO_ID( "NetSessionSubsystem.ReplicatedSchemaFolded", "Net session wire version carries replicated schema %#", wireContent._replicatedSchemaHash );
                return true;
            }
            case NetSessionLaunch::Invalid:
            {
                return false;
            }
        }
        return false;
    }

    void NetSessionSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            shutdown(); // 다음 인스턴스가 실행 인자대로 다시 연다(`openFromLaunch`). 핫 리로드는 경계가 아니라 연결을 잇는다
    }

    const utf8* NetSessionSubsystem::findGameInstanceStateName() const
    {
        return isActive() ? "an open net session" : nullptr;
    }

    void NetSessionSubsystem::shutdown()
    {
        // 이 세션이 정한 전역 로그 시계(`finishServerTick` · 리슨 호스트 프레임)를 거둔다 — 남기면 세션 뒤의 줄에 옛 `[tick=N]` 이 붙는다
        if ( _state._bServerTickKnown == SW_TRUE || _state._bFrameClockShown == SW_TRUE )
            Logger::clearClockNumber();
        if ( _state._role == NetSessionRole::None && _listShard.empty() )
        {
            _state = SessionState{};
            return;
        }
        // 스레드를 먼저 멈춘다 — 끊기 패킷은 disconnectAll 이 바로 보낸다(update 를 돌 스레드가 없어도).
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            shard->_thread.stop();
        }
        // 마지막 update 뒤에 쌓인 연결 사건도 로그에 남긴다 — 접속 직후 종료 명령이 같은 틱에 오면 update 없이 여기로 온다.
        // 처리기에는 나눠 주지 않는다(키트 처리기는 onShutdown 에서 내려갔다).
        if ( _state._role != NetSessionRole::None )
        {
            _listEventScratch.clear();
            vector<NetEndpointEvent> listShardEvent;
            for ( int32 shardIndex = 0; shardIndex < getShardCount(); ++shardIndex )
            {
                listShardEvent.clear();
                _listShard[static_cast<size_t>( shardIndex )]->_host.pollEvents( listShardEvent );
                for ( NetEndpointEvent event : listShardEvent )
                {
                    event._connectionID = _peers.makeConnectionID( shardIndex, event._connectionID );
                    _listEventScratch.push_back( event );
                }
            }
            logEvents( EventPhase::Closing );
            recordMetrics();
        }
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            shard->_host.disconnectAll();
        }
        if ( _state._role != NetSessionRole::None )
            SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionClosed", "Net session closed (%#)", EnumNameCache::getEnumName( _state._role ) );
        _providerRetiring.reset();
        _routerSubscription.reset();
        if ( _state._role != NetSessionRole::None )
            _router.closeSession(); // 씬의 컴포넌트가 쥔 처리기 등록 · 링크가 여기서 함께 끝난다 — 다음 세션이 닫힌 세션의 처리기를 부르지 않는다
        _peers.shutdown();
        _listShard.clear(); // 샤드마다 스레드 → 호스트 → 흉내 → 소켓 순으로 내린다(`Shard` 의 선언 순서)
        _digestComparer.clear();
        _listEventScratch.clear();
        _state = SessionState{}; // 연결 대기 · 티켓 · 서버 주소 · 시간 공유까지 한 번에 비운다
    }

    void NetSessionSubsystem::update()
    {
        if ( _state._role == NetSessionRole::None )
            return;
        pollTransport(); // 장벽이 풀린 뒤에 받는다 — 상대가 이 시각까지 보낸 것이 소켓에 있다
        reportConnectResult();
        _listEventScratch.clear();
        (void)_router.poll( _peers, nullptr, &_listEventScratch ); // 처리기가 없는 메시지는 버린다(맡은 키트가 없다)
        recordServerLoss();
        logEvents( EventPhase::Running );
        recordMetrics();
        updateAssetDigest();
    }

    void NetSessionSubsystem::pollTransport()
    {
        const DeterministicRunPolicy& policy = DeterministicRunUtil::getRunPolicy();
        if ( policy.getFrameBarrier() == nullptr )
            return;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        _router.setClock( &NetSessionSubsystemInternal::readRunClock );
        const MonotonicNanoseconds now = policy.getClock().now();
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            shard->_host.update( now );
        }
    }

    void NetSessionSubsystem::recordServerLoss()
    {
        if ( _state._role != NetSessionRole::Client )
            return;
        for ( const NetEndpointEvent& event : _listEventScratch )
        {
            const bool bConnected = event._type == NetEndpointEvent::Type::Connected;
            if ( bConnected )
                _state._lostReason.reset();
            else if ( _state._bServerJoined == SW_TRUE ) // 붙지 못한 시도의 끝은 잃은 것이 아니다(`hasConnectFailed`)
                _state._lostReason = event._reason;
            _state._bServerJoined = bConnected ? SW_TRUE : SW_FALSE;
        }
    }

    void NetSessionSubsystem::logEvents( EventPhase phase ) const
    {
        for ( const NetEndpointEvent& event : _listEventScratch )
        {
            if ( _state._role == NetSessionRole::Server )
            {
                if ( event._type == NetEndpointEvent::Type::Connected )
                {
                    SW_LOG_INFO_ID( "Net.ClientConnected", "Net session client %# connected from %# (%# connected)", event._connectionID,
                                    _peers.getConnectionAddress( event._connectionID ).toMaskedString(), _peers.getConnectedCount() );
                }
                else
                {
                    SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionClientDisconnected", "Net session client %# disconnected (%#, %# connected)", event._connectionID, EnumNameCache::getEnumName( event._reason ), _peers.getConnectedCount() );
                }
            }
            else if ( event._type == NetEndpointEvent::Type::Disconnected && phase == EventPhase::Running )
            {
                SW_LOG_WARNING_ID( SW_LOG_ID_NET_SESSION_LOST_SERVER, "Net session lost the server %# (%#)", _state._serverAddress.toString(), EnumNameCache::getEnumName( event._reason ) );
            }
            else if ( event._type == NetEndpointEvent::Type::Disconnected )
            {
                // 세션은 엔진 수명이라 종료의 끝에서 닫힌다 — 같이 끝나는 서버(에디터 netplay.stop)가 먼저 나간 끊김이 여기서 읽힌다. 이상이 아니다.
                SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionClosingAfter", "Net session closing after the server %# left (%#)", _state._serverAddress.toString(), EnumNameCache::getEnumName( event._reason ) );
            }
        }
    }

    void NetSessionSubsystem::linkMetricRegistry( MetricRegistry& registry )
    {
        _pMetricRegistry = &registry;
        refreshShardMetrics();
    }

    void NetSessionSubsystem::unlinkMetricRegistry()
    {
        _pMetricRegistry = nullptr;
        refreshShardMetrics(); // 지울 레지스트리의 시리즈를 들고 있지 않게 비운다
    }

    void NetSessionSubsystem::refreshShardMetrics()
    {
        const bool bServer = _state._role == NetSessionRole::Server;
        // 셈의 기준(`_reported`)은 두고 시리즈만 바꾼다 — 같은 레지스트리를 다시 걸어도 같은 시리즈라 두 번 세지 않는다.
        for ( int32 shardIndex = 0; shardIndex < getShardCount(); ++shardIndex )
        {
            _listShard[static_cast<size_t>( shardIndex )]->_metrics = bServer ? registerShardMetrics( shardIndex ) : ShardMetrics{};
        }
    }

    NetSessionSubsystem::ShardMetrics NetSessionSubsystem::registerShardMetrics( int32 shardIndex ) const
    {
        ShardMetrics metrics;
        if ( _pMetricRegistry == nullptr )
            return metrics;
        const vector<MetricRegistry::Label> listShardLabel{
            MetricRegistry::Label{ "shard", to_string( shardIndex ) }
        };
        metrics._pConnectionGauge = _pMetricRegistry->registerGauge( "net_connections", "Game UDP connections per port shard", listShardLabel );
        metrics._pRejectedCounter =
            _pMetricRegistry->registerCounter( "net_rejected_packets_total", "Game UDP packets dropped for a wrong header, checksum, type or challenge (other version, other game, forged)", listShardLabel );
        metrics._pAuthenticationFailureCounter =
            _pMetricRegistry->registerCounter( "net_authentication_failures_total", "Game UDP packets dropped because decryption, the session proof or the key confirmation failed", listShardLabel );
        metrics._pReplayRejectedCounter = _pMetricRegistry->registerCounter( "net_replay_rejected_packets_total", "Game UDP packets dropped by the replay window", listShardLabel );
        // 사유는 열거에서 만든다(None 은 끊김 사유가 아니다) — 사유를 더하면 손대지 않아도 시리즈가 는다.
        for ( const NetDisconnectReason reason : EnumRange<NetDisconnectReason>{} )
        {
            if ( reason == NetDisconnectReason::None )
                continue;
            const vector<MetricRegistry::Label> listLabel{
                listShardLabel.front(), MetricRegistry::Label{ "reason", EnumNameCache::getEnumName( reason ) }
            };
            metrics._arrDisconnectCounter[reason] = _pMetricRegistry->registerCounter( "net_disconnects_total", "Game UDP connections closed, by reason", listLabel );
        }
        return metrics;
    }

    void NetSessionSubsystem::recordMetrics()
    {
        if ( _state._role != NetSessionRole::Server || _pMetricRegistry == nullptr )
            return;
        for ( const NetEndpointEvent& event : _listEventScratch )
        {
            const optional<int32> shardIndex       = _peers.findShardIndex( event._connectionID );
            const bool            bShardDisconnect = event._type == NetEndpointEvent::Type::Disconnected && shardIndex.has_value();
            if ( bShardDisconnect == false || event._reason >= NetDisconnectReason::Count )
                continue;
            MetricCounter* pCounter = _listShard[static_cast<size_t>( *shardIndex )]->_metrics._arrDisconnectCounter[event._reason];
            if ( pCounter != nullptr )
                pCounter->add();
        }
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            const ShardMetrics& metrics     = shard->_metrics;
            const bool          bRegistered = metrics._pConnectionGauge != nullptr && metrics._pRejectedCounter != nullptr && metrics._pAuthenticationFailureCounter != nullptr && metrics._pReplayRejectedCounter != nullptr;
            if ( bRegistered == false )
                continue; // 등록이 오류로 끝났다(레지스트리가 남겼다)
            const NetEndpointCounters counters = shard->_host.getCounters();
            metrics._pConnectionGauge->set( static_cast<float64>( counters._connectedCount ) );
            metrics._pRejectedCounter->add( counters._rejectedPacketCount - shard->_reported._rejectedPacketCount );
            metrics._pAuthenticationFailureCounter->add( counters._authenticationFailureCount - shard->_reported._authenticationFailureCount );
            metrics._pReplayRejectedCounter->add( counters._replayRejectedCount - shard->_reported._replayRejectedCount );
            shard->_reported = counters;
        }
    }

    int32 NetSessionSubsystem::getConnectedCount() const
    {
        return _state._role == NetSessionRole::None ? 0 : _peers.getConnectedCount();
    }

    int32 NetSessionSubsystem::getUnfinishedConnectionCount() const
    {
        int32 count = 0;
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            count += shard->_host.getCounters()._occupiedCount;
        }
        return count;
    }

    INetTransport* NetSessionSubsystem::findTransportDecorator( int32 shardIndex )
    {
        const bool bOutOfRange = shardIndex < 0 || getShardCount() <= shardIndex;
        return bOutOfRange ? nullptr : _listShard[static_cast<size_t>( shardIndex )]->_decorator.get();
    }

    NetEndpoint& NetSessionSubsystem::getClientHost()
    {
        return _listShard.front()->_host;
    }

    TaskFuture<NetConnectResult> NetSessionSubsystem::startClientConnect()
    {
        return getClientHost().connectAsync( NetConnectDesc{ _state._serverAddress, _state._bTicketBound == SW_TRUE ? &_state._credentials : nullptr } );
    }

    void NetSessionSubsystem::finishServerTick( uint64 tick )
    {
        _state._latestServerTick = tick;
        _state._bServerTickKnown = SW_TRUE;
        Logger::setClockNumber( LogClock::Tick, tick );
        // 이력을 남기는 서버만 번호를 보낸다. 클라이언트가 그 번호로 자기 해시를 남긴다(S7).
        if ( recordStateHashAtServerTick() == false || _state._role != NetSessionRole::Server )
            return;
        NetServerTickBody body;
        body._tick = tick;
        if ( _tickWriter.writeMessage<NetSessionMessage::Table, NetSessionServerTickMessage>( body ) )
            (void)_tickWriter.send( _peers, NetSendTarget::all() ); // 잃어도 다음 틱이 더 새 번호를 싣는다
    }

    void NetSessionSubsystem::sendShutdownNotification( const NetShutdownNotification& notification )
    {
        if ( _state._role != NetSessionRole::Server )
            return;
        if ( _tickWriter.writeMessage<NetSessionMessage::Table, NetSessionShutdownNotificationMessage>( notification ) == false )
            return;                                                               // 등록 열거자 밖 사유다 — 오류 로그가 남았다
        const int32 sentCount = _tickWriter.send( _peers, NetSendTarget::all() ); // 끊기 전에 사유가 닿아야 한다
        SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionNotifiedClients", "Net session told %# clients the server is shutting down (reason %#, grace %# s)", sentCount, static_cast<uint32>( notification._reason ), notification._graceSeconds );
    }

    bool NetSessionSubsystem::tryGetShutdownNotification( NetShutdownNotification& outNotification ) const
    {
        if ( _state._role != NetSessionRole::Client || _state._bShutdownNotificationKnown == SW_FALSE )
            return false;
        outNotification = _state._shutdownNotification;
        return true;
    }

    bool NetSessionSubsystem::tryGetServerTick( uint64& outTick ) const
    {
        if ( _state._bServerTickKnown == SW_FALSE )
            return false;
        outTick = _state._latestServerTick;
        return true;
    }

    EngineFrameHooks NetSessionSubsystem::makeClientHostFrameHooks()
    {
        EngineFrameHooks hooks{};
        hooks._onFrameBegin = SW_DELEGATE_METHOD( EngineFrameDelegate, &NetSessionSubsystem::onClientHostFrameBegin, this );
        hooks._onFrameEnd   = SW_DELEGATE_METHOD( EngineFrameExitDelegate, &NetSessionSubsystem::onClientHostFrameEnd, this );
        return hooks;
    }

    void NetSessionSubsystem::onClientHostFrameBegin( const EngineFrameContext& /*context*/ )
    {
        const bool bListenHost = _state._role == NetSessionRole::Server;
        if ( bListenHost )
            Logger::setClockNumber( LogClock::Frame, _clientHostFrameNumber );
        else if ( _state._bFrameClockShown == SW_TRUE )
            Logger::clearClockNumber();
        _state._bFrameClockShown = bListenHost ? SW_TRUE : SW_FALSE;
        ++_clientHostFrameNumber;
    }

    EngineFrameExit NetSessionSubsystem::onClientHostFrameEnd( const EngineFrameContext& /*context*/ )
    {
        (void)recordStateHashAtServerTick();
        return kEngineFrameRunning;
    }

    bool NetSessionSubsystem::recordStateHashAtServerTick() const
    {
        StateHashHistorySubsystem* pStateHashHistory = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::findSubsystem<StateHashHistorySubsystem>() : nullptr;
        uint64                     serverTick        = 0;
        const bool                 bRecording        = pStateHashHistory != nullptr && pStateHashHistory->isRecording();
        if ( bRecording == false || tryGetServerTick( serverTick ) == false )
            return false;
        pStateHashHistory->recordActiveScene( serverTick );
        return true;
    }

    uint16 NetSessionSubsystem::EngineMessageHandler::getMessageTypeMask() const
    {
        return NetSessionMessage::Table::makeReceivedMask<NetSessionSubsystem>( _role == NetSessionRole::Server ? NetMessageDirection::ToServer : NetMessageDirection::ToClient );
    }

    NetMessageDirectionMask NetSessionSubsystem::EngineMessageHandler::getMessageDirectionMask() const
    {
        return NetSessionMessage::Table::makeDirectionMask( getMessageTypeMask() );
    }

    NetHandleResult NetSessionSubsystem::EngineMessageHandler::handleNetMessage( const NetMessageContext& context, BitReader& body )
    {
        ReceiveVisitor visitor{ _owner, context, body };
        return NetSessionMessage::Table::dispatch<NetHandleResult>( context._type, visitor, NetHandleResult::Handled );
    }

    void NetSessionSubsystem::EngineMessageHandler::onConnectionOpened( int32 connectionID )
    {
        if ( _role != NetSessionRole::Client )
            return;
        _owner._state._digestServerConnection = connectionID;
        _owner._state._digestSentRevision     = 0;
        _owner.sendAssetDigest( connectionID );
    }

    void NetSessionSubsystem::EngineMessageHandler::onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
    {
        if ( _role == NetSessionRole::Client )
            _owner._state._digestServerConnection = constant::invalid_index::kInt32;
        else
            _owner._digestComparer.removePeer( connectionID );
    }

    void NetSessionSubsystem::updateAssetDigest()
    {
        if ( _state._role == NetSessionRole::Client )
        {
            if ( _state._digestServerConnection >= 0 )
                sendAssetDigest( _state._digestServerConnection );
            return;
        }
        vector<AssetDigestComparer::Mismatch> listMismatch;
        const float32                         graceSeconds = gv_netAssetDigestGraceSeconds;
        _digestComparer.update( DeterministicRunUtil::getRunPolicy().getClock().now(), Duration::fromSeconds( static_cast<float64>( graceSeconds ) ), listMismatch );
        for ( const AssetDigestComparer::Mismatch& mismatch : listMismatch )
        {
            // 게임플레이 값이 클라이언트마다 다르면 판정이 어긋난다 — 받지 않는다(`docs/agents/DataInheritance.md` 조건 절의 네트워크).
            SW_LOG_ERROR_ID( "Net.AssetDigestMismatch", "Net session client %# composed '%#' differently from the server (load-axis conditions or asset layers differ) - disconnecting it",
                             mismatch._peer, mismatch._assetID );
            _peers.disconnect( mismatch._peer, NetLinger::none() );
            _digestComparer.removePeer( mismatch._peer );
        }
    }

    void NetSessionSubsystem::sendAssetDigest( int32 connectionID )
    {
        vector<AssetDigestEntry> listEntry;
        engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( _state._digestSentRevision, listEntry );
        if ( listEntry.empty() )
            return;
        const AssetPaths& assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
        int32             sentCount  = 0;
        for ( const AssetDigestEntry& entry : listEntry )
        {
            if ( assetPaths.isLocalOnlyID( entry._assetID ) )
                continue; // 붙인 디스크 도메인(테스트 · 도구 작업 폴더)은 GUID 가 없고 원본 뿌리(raw)는 서버가 갖지 않아, 서버가 그 줄을 찾을 수 없다
            const optional<AssetGUID> guid = AssetIndex::resolveGUID( entry._assetID );
            if ( guid.has_value() == false )
            {
                SW_LOG_ERROR_ID( "NetSessionSubsystem.DigestNoGUID", "Asset '%#' has no GUID in the asset index - its composition is not compared with the server", entry._assetID );
                continue;
            }
            NetAssetDigestBody body;
            body._guidHigh = guid->getGUID().getHigh();
            body._guidLow  = guid->getGUID().getLow();
            body._hash     = entry._hash;
            if ( _tickWriter.writeMessage<NetSessionMessage::Table, NetSessionAssetDigestMessage>( body ) &&
                 _tickWriter.send( _peers, NetSendTarget::connection( connectionID ) ) )
                ++sentCount;
        }
        SW_LOG_INFO_ID( "NetSessionSubsystem.DigestSent", "Net session sent %# asset composition digest(s) to the server", sentCount );
    }

    NetHandleResult NetSessionSubsystem::receive( NetMessageKey<NetSessionAssetDigestMessage>, const NetMessageContext& context, const NetAssetDigestBody& body )
    {
        static_assert( NetSessionMessage::kMaxDigestPerPoll == AssetDigestComparer::kMaxLinesPerPeer, "a client may send every line it has right after it connects" );
        const optional<AssetGUID> guid = AssetGUID::tryFromGUID( GUID{ body._guidHigh, body._guidLow } );
        if ( guid.has_value() == false )
            return NetHandleResult::Malformed;
        optional<string> assetID = AssetIndex::resolve( *guid );
        if ( assetID.has_value() == false )
        {
            // 서버 색인에 없는 에셋을 합성했다 — 콘텐츠가 다르므로 합성이 어긋난 것과 같이 받지 않는다.
            SW_LOG_ERROR_ID( "Net.AssetDigestUnknownAsset", "Net session client %# sent a composition line for asset GUID %# that the server does not know - disconnecting it", context._connectionID, guid->toString() );
            _peers.disconnect( context._connectionID, NetLinger::none() );
            _digestComparer.removePeer( context._connectionID );
            return NetHandleResult::Handled;
        }
        AssetDigestEntry entry;
        entry._assetID = std::move( *assetID );
        entry._hash    = body._hash;
        if ( _digestComparer.addPeerLine( context._connectionID, entry, DeterministicRunUtil::getRunPolicy().getClock().now() ) == false )
        {
            SW_LOG_ERROR_ID( "Net.AssetDigestFlood", "Net session client %# sent more than %# asset composition lines - disconnecting it", context._connectionID, AssetDigestComparer::kMaxLinesPerPeer );
            _peers.disconnect( context._connectionID, NetLinger::none() );
            _digestComparer.removePeer( context._connectionID );
        }
        return NetHandleResult::Handled;
    }

    NetHandleResult NetSessionSubsystem::receive( NetMessageKey<NetSessionShutdownNotificationMessage>, const NetMessageContext& /*context*/, const NetShutdownNotification& body )
    {
        _state._shutdownNotification       = body; // 등록 열거자 밖 사유는 본문 읽기가 거절했다
        _state._bShutdownNotificationKnown = SW_TRUE;
        SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionClientNotified", "Net session client was told the server is shutting down (reason %#, grace %# s)", static_cast<uint32>( body._reason ), body._graceSeconds );
        return NetHandleResult::Handled;
    }

    NetHandleResult NetSessionSubsystem::receive( NetMessageKey<NetSessionServerTickMessage>, const NetMessageContext& /*context*/, const NetServerTickBody& body )
    {
        const uint64 tick = body._tick;
        // 순서 있는 비신뢰 채널이라 옛 번호는 이미 걸러졌다. 다시 띄운 서버의 작은 번호도 그대로 받는다(새 연결의 첫 번호다).
        _state._latestServerTick = tick;
        _state._bServerTickKnown = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void NetSessionSubsystem::disconnectPeers()
    {
        if ( _state._role == NetSessionRole::None )
            return;
        _state._connectFuture = TaskFuture<NetConnectResult>{}; // 붙는 중이던 것도 버린다 — 끊긴 채로 남는다
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            shard->_host.disconnectAll();
        }
        SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionDisconnectedPeers", "Net session disconnected its peers on request (%#)", EnumNameCache::getEnumName( _state._role ) );
    }

    bool NetSessionSubsystem::reconnect()
    {
        const bool bCannotReconnect = _state._role != NetSessionRole::Client || _state._connectFuture.isValid() || getClientHost().getConnectedCount() > 0;
        if ( bCannotReconnect )
            return false;
        if ( _state._bTicketBound == SW_TRUE && _state._credentials._tokenSize <= 0 )
        {
            SW_LOG_WARNING_ID( "NetSessionSubsystem.NetSessionCannotReconnect", "Net session cannot reconnect to %# - the server refused the game connect ticket, ask for a new one", _state._serverAddress.toString() );
            return false;
        }
        _state._bConnectFailureReported = SW_FALSE;
        _state._connectFuture           = startClientConnect();
        SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionReconnecting", "Net session reconnecting to %#", _state._serverAddress.toString() );
        return true;
    }

    NetEmulationReport NetSessionSubsystem::makeConnectionReport() const
    {
        NetEmulationReport report;
        if ( _state._role == NetSessionRole::None )
            return report;
        const NetStatsReport totals = NetSessionSubsystemInternal::sumConnectionStats( _peers );
        report._connectionCount     = totals._connectionCount;
        report._resentMessageCount  = totals._resentMessageCount;
        report._measuredLossPercent = totals._lossPercent;
        report._rttMilliseconds     = totals._rttMilliseconds;
        return report;
    }

    NetStatsReport NetSessionSubsystem::makeStatsReport()
    {
        if ( _state._role == NetSessionRole::None )
            return NetStatsReport{};
        NetStatsReport           report = NetSessionSubsystemInternal::sumConnectionStats( _peers );
        NetMessageTypeStatsTable sentStats;
        _peers.addSentTypeStats( sentStats );
        report.populateTypes( _router.getTypeStats(), sentStats );
        // 상한 안에서 앞 절반은 지난 보고 뒤 늘어난 바이트가 큰 것(표의 초당 바이트와 같은 기준), 나머지는 누적 바이트가 큰 것.
        const auto getIncreaseOf = []( const ReplicaStat& stat )
        {
            return stat._entry._byteCount > stat._reportedByteCount ? stat._entry._byteCount - stat._reportedByteCount : uint64{ 0 };
        };
        vector<const ReplicaStat*> listOrder;
        for ( const ReplicaStat& stat : _listReplicaStat )
        {
            listOrder.push_back( &stat );
        }
        const size_t cap = static_cast<size_t>( NetStatsReport::kMaxReplicaEntry );
        VectorUtil::sort( listOrder, [&getIncreaseOf]( const ReplicaStat* pLeft, const ReplicaStat* pRight )
        {
            const uint64 leftIncrease  = getIncreaseOf( *pLeft );
            const uint64 rightIncrease = getIncreaseOf( *pRight );
            return leftIncrease != rightIncrease ? leftIncrease > rightIncrease : pLeft->_entry._name < pRight->_entry._name;
        } );
        const size_t                      recentCount = ( cap + 1 ) / 2;
        vector<const ReplicaStat*>        listPicked;
        unordered_set<const ReplicaStat*> uniqueSetPicked;
        for ( size_t index = 0; index < listOrder.size() && listPicked.size() < recentCount; ++index )
        {
            if ( getIncreaseOf( *listOrder[index] ) > 0 && uniqueSetPicked.insert( listOrder[index] ).second )
                listPicked.push_back( listOrder[index] );
        }
        VectorUtil::sort( listOrder, []( const ReplicaStat* pLeft, const ReplicaStat* pRight )
        {
            return pLeft->_entry._byteCount != pRight->_entry._byteCount ? pLeft->_entry._byteCount > pRight->_entry._byteCount : pLeft->_entry._name < pRight->_entry._name;
        } );
        for ( size_t index = 0; index < listOrder.size() && listPicked.size() < cap; ++index )
        {
            if ( uniqueSetPicked.insert( listOrder[index] ).second )
                listPicked.push_back( listOrder[index] );
        }
        for ( const ReplicaStat* pStat : listPicked )
        {
            report._listReplicaEntry.push_back( pStat->_entry );
        }
        VectorUtil::sort( report._listReplicaEntry, []( const NetStatsReplicaEntry& left, const NetStatsReplicaEntry& right )
        {
            return left._byteCount != right._byteCount ? left._byteCount > right._byteCount : left._name < right._name;
        } );
        for ( ReplicaStat& stat : _listReplicaStat )
        {
            stat._reportedByteCount = stat._entry._byteCount;
        }
        return report;
    }

    bool NetSessionSubsystem::setReplicaStats( string_view name, uint64 updateCount, uint64 byteCount )
    {
        if ( NetStatsReport::isValidReplicaName( name ) == false )
        {
            SW_LOG_WARNING_ID( "NetSessionSubsystem.NetSessionReplicaStats", "Net session: replica stats name '%#' is not [a-z0-9_.-] - the entry is not reported", name );
            return false;
        }
        for ( ReplicaStat& stat : _listReplicaStat )
        {
            if ( stat._entry._name == name )
            {
                stat._entry._updateCount = updateCount;
                stat._entry._byteCount   = byteCount;
                return true;
            }
        }
        if ( _listReplicaStat.size() >= kMaxReplicaSources )
        {
            SW_LOG_WARNING_ID( "NetSessionSubsystem.NetSessionMoreReplica", "Net session: more than %# replica stats names - '%#' is not reported", static_cast<int32>( kMaxReplicaSources ), name );
            return false;
        }
        _listReplicaStat.push_back( ReplicaStat{
            NetStatsReplicaEntry{ string( name ), updateCount, byteCount },
            0
        } );
        return true;
    }

    bool NetSessionSubsystem::setWorldReplicaStats( const Component& component, string_view name, uint64 updateCount, uint64 byteCount )
    {
        const SceneNetContext* pLink        = SceneNetContextSubsystem::findBoundFor( component );
        const bool             bGlobalWorld = pLink != nullptr && pLink->_pPeers == &getPeers();
        if ( bGlobalWorld == false )
            return false;
        return setReplicaStats( name, updateCount, byteCount );
    }

    void NetSessionSubsystem::reportConnectResult()
    {
        if ( _state._connectFuture.isValid() == false || _state._connectFuture.isReady() == false )
            return;
        const NetConnectResult result = _state._connectFuture.get();
        _state._connectFuture         = TaskFuture<NetConnectResult>{};
        if ( result.isConnected() )
        {
            SW_LOG_INFO_ID( SW_LOG_ID_NET_SESSION_CONNECTED, "Net session connected to %# as client %#", _state._serverAddress.toString(), result._clientIndex.value() );
            return;
        }
        // 시간 초과는 다시 시도한다 — 같이 띄운 서버가 아직 기동 중일 수 있다(멀티 프로세스 재생 · 느린 Debug 기동). 거절 · 판 불일치는 다시 해도 같다.
        const bool bRetry = result._reason == NetDisconnectReason::Timeout;
        if ( _state._bConnectFailureReported == SW_FALSE || bRetry == false )
            SW_LOG_WARNING_ID( "NetSessionSubsystem.NetSessionCouldNot5", "Net session could not connect to %# (%#)%#", _state._serverAddress.toString(), EnumNameCache::getEnumName( result._reason ), bRetry ? " - retrying" : "" );
        _state._bConnectFailureReported = SW_TRUE;
        if ( bRetry )
        {
            _state._connectFuture = startClientConnect();
        }
        else
        {
            _state._credentials = NetConnectCredentials{}; // 거절된 티켓은 다시 내밀지 않는다 — 새 티켓이 필요하다
            _state._lostReason  = result._reason;
        }
    }

    // 게임 네트워크 세션 — 게임 모듈 리로드를 넘어 연결을 지킨다.
    SW_ENGINE_SUBSYSTEM_SLOT( NetSessionSubsystem );
    SW_ENGINE_SUBSYSTEM( NetSessionSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        // 합성 기록은 등록 없이 코어 범위(콘텐츠 루트)에 있다. 받아도 의존을 적지 않는다(범위 수명이 보장한다).
        (void)scope.emplaceSubsystem<NetSessionSubsystem>( scope.get<const AssetComposition>() );
    } );
} // namespace sw
