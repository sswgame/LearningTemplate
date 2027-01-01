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
#include "Core/Time/Clock.h"

#include "Engine/Base/Frame/EngineFrameListener.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Network/Session/NetConnectSecurity.h"
#include "Engine/Network/Session/NetSessionParams.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpointThread.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetStatsReport.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Foundation/Network/Transport/Datagram/StreamNetTransport.h"
#include "Foundation/Network/Transport/Datagram/UDPNetTransport.h"
#include "Foundation/Network/Transport/Stream/ProxyProtocolAcceptTransport.h"
#include "Foundation/Network/Transport/Stream/WebSocketAcceptTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 초당 킬로비트(`NetConnectionStats::_sentBandwidth`)를 초당 바이트로 바꾸는 배수입니다(1000 / 8). */
        constexpr float32 kBytesPerKilobit = 125.0f;

        /** @brief 붙은 연결들의 수치를 합칩니다(수 · 바이트는 합, 손실 · RTT 는 가장 큰 값). `net.stats` 와 `net.emulation stats` 가 같은 합을 쓴다. */
        NetStatsReport sumConnectionStats( const ShardedNetPeers& peers )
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
    } // namespace

    /**
     * @brief 합성 대조가 어긋난 뒤 끊기 전에 기다리는 시간(초)입니다.
     * @details 복제되는 태그(서버가 켠 데이터 레이어)는 양쪽이 다른 프레임에 바뀌어 잠깐 어긋나는 것이 정상이다. 회선이 나쁜 게임은 늘린다.
     */
    SW_GLOBAL_VARIABLE( float32, gv_netAssetDigestGraceSeconds, 5.0f, "합성 해시가 어긋난 클라이언트를 끊기 전에 기다리는 시간(초)" );

    /**
     * @class NetSessionSubsystem::ShardSet
     * @brief 열린 포트 샤드들입니다. 전송을 만들고, 호스트를 세우고, 네트워크 스레드를 띄우고 멈춥니다. UDP 샤드 뒤에 스트림 샤드가 이어진다.
     */
    class NetSessionSubsystem::ShardSet
    {
    public:
        /**
         * @brief 포트 샤드 하나 — 소켓(UDP, 스트림 샤드 · 웹 클라이언트는 스트림 전송), 그것을 감싼 데코레이터(있으면), 호스트, 네트워크 스레드입니다.
         * @details 선언 순서가 소멸 순서를 정한다: 스레드 → 호스트 → 데코레이터 → 소켓(데코레이터는 안쪽 전송을 빌려 쓰고, 호스트는 데코레이터를 빌려 쓴다).
         */
        struct Shard
        {
            unique_ptr<INetTransport> _transport{};
            unique_ptr<INetTransport> _decorator{}; ///< `_transport` 를 감싼 전송(`setTransportDecorator` — 개발 도구의 회선 흉내). 있으면 호스트가 이것을 쓴다
            NetEndpoint               _host{};
            NetEndpointThread         _thread{};
        };

        /** @brief 인자대로 샤드마다 소켓을 묶고 호스트를 세웁니다. 하나라도 지면 로그를 남기고 false 입니다(연 것을 닫는 것은 부른 쪽). */
        [[nodiscard]] bool open( const NetSessionParams& params, const NetSessionTransportDecoratorDelegate& decorator );
        /** @brief 샤드를 돌립니다. 서버는 샤드마다 접속을 받기 시작하고, 모두 네트워크 스레드를 띄운다. 하나라도 지면 로그를 남기고 false 입니다(닫는 것은 부른 쪽). */
        [[nodiscard]] bool start( NetSessionRole role );
        /** @brief 네트워크 스레드를 모두 멈춥니다. */
        void stopThreads();
        /** @brief 모든 연결을 끊습니다. 끊기 패킷은 바로 나간다. */
        void disconnectAll();
        /** @brief 샤드를 모두 내립니다. 샤드마다 스레드 → 호스트 → 데코레이터 → 소켓 순이다(`Shard` 의 선언 순서). */
        void clear() { _listShard.clear(); }

        const vector<unique_ptr<Shard>>& getShards() const { return _listShard; }
        /** @brief 샤드 순서의 호스트들입니다(`ShardedNetPeers` 가 묶는다). */
        vector<NetEndpoint*> collectHosts() const;

    private:
        /** @brief UDP 소켓을 엽니다. 실패하면 로그를 남기고 nullptr 입니다. */
        static unique_ptr<INetTransport> createUDPTransport( const NetSessionParams& params, uint16 transportPort );
        /** @brief 서버가 @p port 에 여는 스트림 전송입니다 — 브라우저(WebSocket)와 원시 TCP 를 함께 받고, 프록시 뒤면 PROXY v2 머리를 먼저 읽는다(서비스 리슨과 같은 겹). 열지 못하면 nullptr 입니다. */
        static unique_ptr<INetTransport> createListenStream( const NetSessionParams& params, uint16 port );
        /** @brief 클라이언트가 서버에 거는 스트림 전송입니다. 시작도 못 하면 nullptr 입니다. */
        static unique_ptr<INetTransport> createClientStream( const NetSessionParams& params );
        /** @brief 스트림 전송의 설정입니다. */
        static StreamTransportDesc makeStreamConfig( const NetSessionParams& params );

    private:
        /** @brief 받은 스트림 연결의 상한을 엔드포인트 자리의 몇 배로 두는지입니다 — 접속 절차 중이거나 끊긴 것을 아직 모르는 연결이 자리를 다 쓰지 않게. */
        static constexpr int32 kStreamConnectionsPerSlot = 2;

        vector<unique_ptr<Shard>> _listShard{};
    };

    /**
     * @class NetSessionSubsystem::ShardMetrics
     * @brief 서버 샤드마다의 운영 지표 시리즈와, 거기 이미 옮긴 엔드포인트 셈입니다. 서버 세션만 연다 — 클라이언트는 비어 있다.
     */
    class NetSessionSubsystem::ShardMetrics
    {
    public:
        /** @brief 샤드 @p shardCount 개의 셈을 0 에서 시작하고 @p pRegistry 에 시리즈를 올립니다(없으면 시리즈 없이 선다). */
        void open( int32 shardCount, MetricRegistry* pRegistry );
        /**
         * @brief 샤드마다 시리즈를 @p pRegistry 로 다시 잡습니다(걸기 · 풀기). nullptr 이면 들고 있던 시리즈를 버립니다.
         * @details 셈의 기준(`_reported`)은 그대로 둔다 — 같은 레지스트리를 다시 걸어도 같은 시리즈라 두 번 세지 않는다.
         */
        void registerSeries( MetricRegistry* pRegistry );
        /** @brief @p listEvent 의 끊김을 사유별로 세고, 샤드마다 엔드포인트 셈(`NetEndpoint::getCounters`)의 늘어난 만큼을 지표에 옮깁니다. */
        void record( const vector<NetEndpointEvent>& listEvent, const ShardedNetPeers& peers, const ShardSet& shardSet );
        void clear() { _listRow.clear(); }

    private:
        /** @brief 샤드 하나의 시리즈입니다(레지스트리가 소유 — 걸지 않았으면 모두 nullptr). */
        struct Series
        {
            MetricGauge*                                   _pConnectionGauge{ nullptr };              ///< net_connections
            MetricCounter*                                 _pRejectedCounter{ nullptr };              ///< net_rejected_packets_total
            MetricCounter*                                 _pAuthenticationFailureCounter{ nullptr }; ///< net_authentication_failures_total
            MetricCounter*                                 _pReplayRejectedCounter{ nullptr };        ///< net_replay_rejected_packets_total
            EnumArray<NetDisconnectReason, MetricCounter*> _arrDisconnectCounter{};                   ///< net_disconnects_total, 사유가 첨자(None 은 비었다)
        };
        struct Row
        {
            Series              _series{};
            NetEndpointCounters _reported{}; ///< 지표에 옮긴 엔드포인트 셈(늘어난 만큼 = 지금 − 이것)
        };

        static Series makeSeries( MetricRegistry& registry, int32 shardIndex );

    private:
        vector<Row> _listRow{}; ///< 샤드가 첨자
    };

    /**
     * @class NetSessionSubsystem::AssetDigest
     * @brief 합성 해시 대조입니다 — 클라이언트는 붙은 서버에 자기 합성 줄을 보내고, 서버는 받은 줄을 자기 합성과 맞대어 유예가 지나도 다르면 끊는다.
     */
    class NetSessionSubsystem::AssetDigest
    {
    public:
        AssetDigest( const AssetComposition& composition, INetPeers& peers );

        /** @brief 클라이언트가 서버 연결 @p connectionID 에 합성 줄을 처음부터 모두 보내고, 그 뒤 `sendChanges` 가 이어 보냅니다. */
        void startSending( int32 connectionID );
        /** @brief 지난번 뒤에 바뀐 로드 축 조건 · 층 합성(`AssetComposition::collectTagDependentChanges`)을 한 줄씩 서버에 보냅니다. 서버에 붙어 있지 않으면 아무 일도 없습니다. */
        void sendChanges();
        /** @brief 서버가 상대의 줄 하나를 받습니다. 서버 색인이 모르는 에셋이거나 줄 상한을 넘으면 그 연결을 끊습니다. */
        void receiveLine( int32 connectionID, const AssetGUID& guid, uint64 hash );
        /** @brief 서버가 유예(`gv_netAssetDigestGraceSeconds`)가 지나도 어긋난 연결을 끊습니다. */
        void disconnectMismatched();
        /** @brief 닫힌 연결의 상태를 버립니다 — 서버는 그 상대의 줄, 클라이언트는 보낼 연결이다. */
        void removeConnection( int32 connectionID );
        /** @brief 모두 비웁니다(세션 종료). */
        void clear();

    private:
        /** @brief 콘텐츠가 다른 상대를 끊고 그 줄을 버립니다. */
        void disconnect( int32 connectionID );

    private:
        AssetDigestComparer _comparer;         ///< 서버 — 클라이언트마다 받은 합성 줄과 자기 합성을 맞댄다
        INetPeers&          _peers;            ///< 세션의 것 — 이 객체보다 오래 산다
        NetMessageWriter    _writer;           ///< 클라이언트 — 줄마다 다시 쓴다
        uint64              _sentRevision;     ///< 클라이언트 — 합성 줄을 어디까지 보냈는가
        int32               _serverConnection; ///< 클라이언트 — 합성 줄을 보낼 연결. 음수면 붙어 있지 않다
    };

    /**
     * @class NetSessionSubsystem::EngineMessageHandler
     * @brief 엔진 영역의 처리기(`INetMessageHandler`)입니다 — 클라이언트는 서버 틱 · 종료 통지를 받고 접속하자마자 합성 해시를 보내며 서버의 월드에 들어오면 알리고, 서버는 합성 해시를 받는다.
     *        세션이 그 인터페이스를 상속하지 않고 이 멤버를 라우터에 단다(수명은 세션과 같다). 맡는 종류는 달기 전에 역할로 정한다(`setRole`).
     */
    class NetSessionSubsystem::EngineMessageHandler final : public INetMessageHandler
    {
    public:
        explicit EngineMessageHandler( NetSessionSubsystem& owner )
            : _owner{ owner }
            , _role{ NetSessionRole::None }
        {
        }

        /** @brief 라우터에 달기 전에 역할을 정합니다 — 맡는 종류가 역할마다 다르다. */
        void                    setRole( NetSessionRole role ) { _role = role; }
        uint8                   getMessageRangeBase() const override { return NetSessionMessage::Table::kRangeBase; }
        uint32                  getWireVersion() const override { return NetSessionMessage::Table::computeWireVersion(); }
        uint16                  getMessageTypeMask() const override;
        NetMessageDirectionMask getMessageDirectionMask() const override;
        uint32                  getMaxPerPoll( uint8 type ) const override { return NetSessionMessage::Table::getMaxPerPollOf( type ); }
        /** @brief 연결이 열렸다 — 클라이언트는 합성 해시를, 서버는 자기 방어용 상한을 보낸다. */
        void onConnectionOpened( int32 connectionID ) override;
        /** @brief 연결이 닫혔다 — 합성 대조의 그 연결 상태를 버린다. */
        void onConnectionClosed( int32 connectionID, NetDisconnectReason reason ) override;
        /** @brief 클라이언트의 월드가 서버의 월드가 됐다 — `SW_LOG_ID_NET_SESSION_WORLD_ENTERED` 줄을 남긴다. */
        void onWorldOpened( uint32 generation ) override;

        // 표(`NetMessageDelivery`)가 본문을 다 읽은 뒤 부른다. 부하 메시지(`NetSessionTrafficMessage`)는 받는 처리기가 없다
        NetHandleResult receive( NetMessageKey<NetSessionServerTickMessage>, const NetMessageContext& context, const NetServerTickBody& body );
        NetHandleResult receive( NetMessageKey<NetSessionShutdownNotificationMessage>, const NetMessageContext& context, const NetShutdownNotification& body );
        NetHandleResult receive( NetMessageKey<NetSessionAssetDigestMessage>, const NetMessageContext& context, const NetAssetDigestBody& body );
        NetHandleResult receive( NetMessageKey<NetSessionLimitMessage>, const NetMessageContext& context, const NetLimitSettings& body );

    protected:
        /** @brief 표(`NetSessionMessage::Table`)가 종류를 `receive` 오버로드로 나눈다. */
        NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override;

    private:
        /** @brief 표의 방문자 — 종류 하나를 `receive` 오버로드로 넘긴다(지역 클래스는 템플릿 멤버를 가질 수 없어 여기 둔다). */
        struct ReceiveVisitor
        {
            EngineMessageHandler&    _handler;
            const NetMessageContext& _context;
            BitReader&               _body;

            template <typename TMessage>
            NetHandleResult visit()
            {
                if constexpr ( NetMessageTraits<TMessage>::template isHandledBy<EngineMessageHandler>() )
                    return NetMessageDelivery::deliver<TMessage>( _handler, _context, _body );
                else
                    return NetHandleResult::Handled; // 마스크 밖이라 오지 않는다
            }
        };

    private:
        NetSessionSubsystem& _owner;
        NetSessionRole       _role;
    };

    bool NetSessionSubsystem::ShardSet::open( const NetSessionParams& params, const NetSessionTransportDecoratorDelegate& decorator )
    {
        const bool  bServer    = params._role == NetSessionRole::Server;
        const int32 shardCount = params._shardCount + params.getStreamShardCount();
        for ( int32 shardIndex = 0; shardIndex < shardCount; ++shardIndex )
        {
            // 샤드 n 은 첫 포트 + n(한 포트를 나누면 모두 첫 포트). 클라이언트는 운영체제가 고른 포트 하나다.
            // UDP 샤드 뒤에 스트림 샤드가 이어진다 — 키트 · 라우터는 둘을 가르지 않는다(연결 ID 만 다르다).
            const uint16      shardOffset   = params._bShardsSharePort ? uint16{ 0 } : static_cast<uint16>( shardIndex );
            const uint16      transportPort = bServer ? static_cast<uint16>( params._listenPort + shardOffset ) : uint16{ 0 };
            unique_ptr<Shard> shard         = make_unique<Shard>();
            if ( shardIndex >= params._shardCount )
                shard->_transport = createListenStream( params, static_cast<uint16>( params._streamListenPort + ( shardIndex - params._shardCount ) ) );
            else if ( bServer == false && params._bStreamLink )
                shard->_transport = createClientStream( params );
            else
                shard->_transport = createUDPTransport( params, transportPort );
            if ( shard->_transport == nullptr )
                return false; // 만든 쪽이 알렸다
            // 건 데코레이터가 있으면 소켓을 감싼다(개발 도구의 회선 흉내 — 엔진은 무엇인지 모른다). nullptr 이면 그대로 쓴다.
            if ( decorator.isBound() )
                shard->_decorator = decorator( shardIndex, *shard->_transport );
            INetTransport* pHostTransport = shard->_decorator != nullptr ? shard->_decorator.get() : shard->_transport.get();
            if ( shard->_host.initialize( pHostTransport, params._hostSettings ) == false )
                return false; // initialize 가 알렸다
            _listShard.push_back( std::move( shard ) );
        }
        return true;
    }

    bool NetSessionSubsystem::ShardSet::start( NetSessionRole role )
    {
        if ( role == NetSessionRole::Server )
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

    void NetSessionSubsystem::ShardSet::stopThreads()
    {
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            shard->_thread.stop();
        }
    }

    void NetSessionSubsystem::ShardSet::disconnectAll()
    {
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            shard->_host.disconnectAll();
        }
    }

    vector<NetEndpoint*> NetSessionSubsystem::ShardSet::collectHosts() const
    {
        vector<NetEndpoint*> listHost;
        for ( const unique_ptr<Shard>& shard : _listShard )
        {
            listHost.push_back( &shard->_host );
        }
        return listHost;
    }

    unique_ptr<INetTransport> NetSessionSubsystem::ShardSet::createUDPTransport( const NetSessionParams& params, uint16 transportPort )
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

    unique_ptr<INetTransport> NetSessionSubsystem::ShardSet::createListenStream( const NetSessionParams& params, uint16 port )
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

    unique_ptr<INetTransport> NetSessionSubsystem::ShardSet::createClientStream( const NetSessionParams& params )
    {
        unique_ptr<StreamNetTransport> transport = make_unique<StreamNetTransport>( StreamTransportFactory::createPlatformTransport() );
        if ( transport->connect( params._serverAddress, makeStreamConfig( params ) ) == false )
        {
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NetSessionStreamConnect", "Net session could not start a stream connection to %#", params._serverAddress.toString() );
            return nullptr;
        }
        return transport;
    }

    StreamTransportDesc NetSessionSubsystem::ShardSet::makeStreamConfig( const NetSessionParams& params )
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

    void NetSessionSubsystem::ShardMetrics::open( int32 shardCount, MetricRegistry* pRegistry )
    {
        _listRow.clear();
        _listRow.resize( static_cast<size_t>( shardCount ) );
        registerSeries( pRegistry );
    }

    void NetSessionSubsystem::ShardMetrics::registerSeries( MetricRegistry* pRegistry )
    {
        for ( size_t rowIndex = 0; rowIndex < _listRow.size(); ++rowIndex )
        {
            _listRow[rowIndex]._series = pRegistry != nullptr ? makeSeries( *pRegistry, static_cast<int32>( rowIndex ) ) : Series{};
        }
    }

    NetSessionSubsystem::ShardMetrics::Series NetSessionSubsystem::ShardMetrics::makeSeries( MetricRegistry& registry, int32 shardIndex )
    {
        const vector<MetricRegistry::Label> listShardLabel{
            MetricRegistry::Label{ "shard", to_string( shardIndex ) }
        };
        Series series;
        series._pConnectionGauge = registry.registerGauge( "net_connections", "Game UDP connections per port shard", listShardLabel );
        series._pRejectedCounter =
            registry.registerCounter( "net_rejected_packets_total", "Game UDP packets dropped for a wrong header, checksum, type or challenge (other version, other game, forged)", listShardLabel );
        series._pAuthenticationFailureCounter =
            registry.registerCounter( "net_authentication_failures_total", "Game UDP packets dropped because decryption, the session proof or the key confirmation failed", listShardLabel );
        series._pReplayRejectedCounter = registry.registerCounter( "net_replay_rejected_packets_total", "Game UDP packets dropped by the replay window", listShardLabel );
        // 사유는 열거에서 만든다(None 은 끊김 사유가 아니다) — 사유를 더하면 손대지 않아도 시리즈가 는다.
        for ( const NetDisconnectReason reason : EnumRange<NetDisconnectReason>{} )
        {
            if ( reason == NetDisconnectReason::None )
                continue;
            const vector<MetricRegistry::Label> listLabel{
                listShardLabel.front(), MetricRegistry::Label{ "reason", EnumNameCache::getEnumName( reason ) }
            };
            series._arrDisconnectCounter[reason] = registry.registerCounter( "net_disconnects_total", "Game UDP connections closed, by reason", listLabel );
        }
        return series;
    }

    void NetSessionSubsystem::ShardMetrics::record( const vector<NetEndpointEvent>& listEvent, const ShardedNetPeers& peers, const ShardSet& shardSet )
    {
        if ( _listRow.empty() )
            return; // 클라이언트 세션이다
        for ( const NetEndpointEvent& event : listEvent )
        {
            const optional<int32> shardIndex       = peers.findShardIndex( event._connectionID );
            const bool            bShardDisconnect = event._type == NetEndpointEvent::Type::Disconnected && shardIndex.has_value();
            if ( bShardDisconnect == false || event._reason >= NetDisconnectReason::Count )
                continue;
            MetricCounter* pCounter = _listRow[static_cast<size_t>( *shardIndex )]._series._arrDisconnectCounter[event._reason];
            if ( pCounter != nullptr )
                pCounter->add();
        }
        for ( size_t rowIndex = 0; rowIndex < _listRow.size(); ++rowIndex )
        {
            Row&          row         = _listRow[rowIndex];
            const Series& series      = row._series;
            const bool    bRegistered = series._pConnectionGauge != nullptr && series._pRejectedCounter != nullptr && series._pAuthenticationFailureCounter != nullptr && series._pReplayRejectedCounter != nullptr;
            if ( bRegistered == false )
                continue; // 레지스트리를 걸지 않았거나 등록이 오류로 끝났다(레지스트리가 남겼다)
            const NetEndpointCounters counters = shardSet.getShards()[rowIndex]->_host.getCounters();
            series._pConnectionGauge->set( static_cast<float64>( counters._connectedCount ) );
            series._pRejectedCounter->add( counters._rejectedPacketCount - row._reported._rejectedPacketCount );
            series._pAuthenticationFailureCounter->add( counters._authenticationFailureCount - row._reported._authenticationFailureCount );
            series._pReplayRejectedCounter->add( counters._replayRejectedCount - row._reported._replayRejectedCount );
            row._reported = counters;
        }
    }

    NetSessionSubsystem::AssetDigest::AssetDigest( const AssetComposition& composition, INetPeers& peers )
        : _comparer{ composition }
        , _peers{ peers }
        , _writer{}
        , _sentRevision{ 0 }
        , _serverConnection{ constant::InvalidIndex::kInt32 }
    {
    }

    void NetSessionSubsystem::AssetDigest::startSending( int32 connectionID )
    {
        _serverConnection = connectionID;
        _sentRevision     = 0;
        sendChanges();
    }

    void NetSessionSubsystem::AssetDigest::sendChanges()
    {
        if ( _serverConnection < 0 )
            return;
        vector<AssetDigestEntry> listEntry;
        engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( _sentRevision, listEntry );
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
            if ( _writer.writeMessage<NetSessionMessage::Table, NetSessionAssetDigestMessage>( body ) &&
                 _writer.send( _peers, NetSendTarget::connection( _serverConnection ) ) )
                ++sentCount;
        }
        SW_LOG_INFO_ID( "NetSessionSubsystem.DigestSent", "Net session sent %# asset composition digest(s) to the server", sentCount );
    }

    void NetSessionSubsystem::AssetDigest::receiveLine( int32 connectionID, const AssetGUID& guid, uint64 hash )
    {
        static_assert( NetSessionMessage::kMaxDigestPerPoll == AssetDigestComparer::kMaxLinesPerPeer, "a client may send every line it has right after it connects" );
        optional<string> assetID = AssetIndex::resolve( guid );
        if ( assetID.has_value() == false )
        {
            // 서버 색인에 없는 에셋을 합성했다 — 콘텐츠가 다르므로 합성이 어긋난 것과 같이 받지 않는다.
            SW_LOG_ERROR_ID( "Net.AssetDigestUnknownAsset", "Net session client %# sent a composition line for asset GUID %# that the server does not know - disconnecting it", connectionID, guid.toString() );
            disconnect( connectionID );
            return;
        }
        AssetDigestEntry entry;
        entry._assetID = std::move( *assetID );
        entry._hash    = hash;
        if ( _comparer.addPeerLine( connectionID, entry, DeterministicRunUtil::getRunPolicy().getClock().now() ) == false )
        {
            SW_LOG_ERROR_ID( "Net.AssetDigestFlood", "Net session client %# sent more than %# asset composition lines - disconnecting it", connectionID, AssetDigestComparer::kMaxLinesPerPeer );
            disconnect( connectionID );
        }
    }

    void NetSessionSubsystem::AssetDigest::disconnectMismatched()
    {
        vector<AssetDigestComparer::Mismatch> listMismatch;
        const float32                         graceSeconds = gv_netAssetDigestGraceSeconds;
        _comparer.update( DeterministicRunUtil::getRunPolicy().getClock().now(), Duration::fromSeconds( static_cast<float64>( graceSeconds ) ), listMismatch );
        for ( const AssetDigestComparer::Mismatch& mismatch : listMismatch )
        {
            // 게임플레이 값이 클라이언트마다 다르면 판정이 어긋난다 — 받지 않는다(`docs/agents/DataInheritance.md` 조건 절의 네트워크).
            SW_LOG_ERROR_ID( "Net.AssetDigestMismatch", "Net session client %# composed '%#' differently from the server (load-axis conditions or asset layers differ) - disconnecting it",
                             mismatch._peer, mismatch._assetID );
            disconnect( mismatch._peer );
        }
    }

    void NetSessionSubsystem::AssetDigest::removeConnection( int32 connectionID )
    {
        if ( connectionID == _serverConnection )
            _serverConnection = constant::InvalidIndex::kInt32;
        _comparer.removePeer( connectionID );
    }

    void NetSessionSubsystem::AssetDigest::clear()
    {
        _comparer.clear();
        _sentRevision     = 0;
        _serverConnection = constant::InvalidIndex::kInt32;
    }

    void NetSessionSubsystem::AssetDigest::disconnect( int32 connectionID )
    {
        _peers.disconnect( connectionID, NetLinger::none() );
        _comparer.removePeer( connectionID );
    }

    uint16 NetSessionSubsystem::EngineMessageHandler::getMessageTypeMask() const
    {
        return NetSessionMessage::Table::makeReceivedMask<EngineMessageHandler>( _role == NetSessionRole::Server ? NetMessageDirection::ToServer : NetMessageDirection::ToClient );
    }

    NetMessageDirectionMask NetSessionSubsystem::EngineMessageHandler::getMessageDirectionMask() const
    {
        return NetSessionMessage::Table::makeDirectionMask( getMessageTypeMask() );
    }

    NetHandleResult NetSessionSubsystem::EngineMessageHandler::handleNetMessage( const NetMessageContext& context, BitReader& body )
    {
        ReceiveVisitor visitor{ *this, context, body };
        return NetSessionMessage::Table::dispatch<NetHandleResult>( context._type, visitor, NetHandleResult::Handled );
    }

    void NetSessionSubsystem::EngineMessageHandler::onConnectionOpened( int32 connectionID )
    {
        if ( _role == NetSessionRole::Client )
        {
            _owner._assetDigest->startSending( connectionID );
            return;
        }
        NetMessageWriter& writer = _owner._tickWriter;
        if ( writer.writeMessage<NetSessionMessage::Table, NetSessionLimitMessage>( _owner._state._limit ) )
            (void)writer.send( _owner._peers, NetSendTarget::connection( connectionID ) ); // 닫히는 중이면 알릴 곳이 없다
    }

    void NetSessionSubsystem::EngineMessageHandler::onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
    {
        _owner._assetDigest->removeConnection( connectionID );
    }

    void NetSessionSubsystem::EngineMessageHandler::onWorldOpened( uint32 generation )
    {
        SW_LOG_INFO_ID( SW_LOG_ID_NET_SESSION_WORLD_ENTERED, "Net session 클라이언트가 서버의 월드에 들어왔습니다(세대 %#)", generation );
    }

    NetHandleResult NetSessionSubsystem::EngineMessageHandler::receive( NetMessageKey<NetSessionServerTickMessage>, const NetMessageContext& /*context*/, const NetServerTickBody& body )
    {
        // 순서 있는 비신뢰 채널이라 옛 번호는 이미 걸러졌다. 다시 띄운 서버의 작은 번호도 그대로 받는다(새 연결의 첫 번호다).
        _owner._state._latestServerTick = body._tick;
        _owner._state._bServerTickKnown = SW_TRUE;
        return NetHandleResult::Handled;
    }

    NetHandleResult NetSessionSubsystem::EngineMessageHandler::receive( NetMessageKey<NetSessionShutdownNotificationMessage>, const NetMessageContext& /*context*/, const NetShutdownNotification& body )
    {
        _owner._state._shutdownNotification       = body; // 등록 열거자 밖 사유는 본문 읽기가 거절했다
        _owner._state._bShutdownNotificationKnown = SW_TRUE;
        SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionClientNotified", "Net session client was told the server is shutting down (reason %#, grace %# s)", static_cast<uint32>( body._reason ), body._graceSeconds );
        return NetHandleResult::Handled;
    }

    NetHandleResult NetSessionSubsystem::EngineMessageHandler::receive( NetMessageKey<NetSessionAssetDigestMessage>, const NetMessageContext& context, const NetAssetDigestBody& body )
    {
        const optional<AssetGUID> guid = AssetGUID::tryFromGUID( GUID{ body._guidHigh, body._guidLow } );
        if ( guid.has_value() == false )
            return NetHandleResult::Malformed;
        _owner._assetDigest->receiveLine( context._connectionID, *guid, body._hash );
        return NetHandleResult::Handled;
    }

    NetHandleResult NetSessionSubsystem::EngineMessageHandler::receive( NetMessageKey<NetSessionLimitMessage>, const NetMessageContext& /*context*/, const NetLimitSettings& body )
    {
        _owner.setLimits( body ); // 범위 밖 값은 본문 읽기가 거절했다
        return NetHandleResult::Handled;
    }

    NetSessionSubsystem::NetSessionSubsystem( const AssetComposition& composition )
        : _shardSet{ make_unique<ShardSet>() }
        , _peers{}
        , _router{}
        , _shardMetrics{ make_unique<ShardMetrics>() }
        , _assetDigest{ make_unique<AssetDigest>( composition, _peers ) }
        , _engineMessageHandler{ make_unique<EngineMessageHandler>( *this ) }
        , _routerSubscription{}
        , _connectSecurity{}
        , _tickWriter{}
        , _state{}
        , _listEventScratch{}
        , _listReplicaStat{}
        , _runWireContent{}
        , _pMetricRegistry{ nullptr }
        , _clientHostFrameNumber{ 0 }
    {
    }

    NetSessionSubsystem::~NetSessionSubsystem()
    {
        shutdown();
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
        if ( params.validate() == false )
            return false;
        const bool bShardsOpened = _shardSet->open( params, _transportDecorator ) && _peers.initialize( _shardSet->collectHosts(), params._hostSettings._maxConnections );
        if ( bShardsOpened == false )
        {
            shutdown();
            return false;
        }
        const bool bServer = params._role == NetSessionRole::Server;
        if ( bServer )
        {
            setLimits( params._limit );
            _state._listenPort = _shardSet->getShards().front()->_transport->getLocalAddress()._port;
            // 엔드포인트의 토큰 결속 규칙(`NetEndpoint::computeFeatureMask`)과 같다 — 암호화된 세션에 인증기가 끼워졌으면 자격 없는 연결은 들어오지 못한다.
            const NetSecurityDesc& security = params._hostSettings._security;
            _state._bTicketBound            = security._mode == NetSecurityMode::Encrypted && security._pAuthenticator != nullptr ? SW_TRUE : SW_FALSE;
            _state._bLocalPlayer            = params._bLocalPlayer ? SW_TRUE : SW_FALSE;
            _shardMetrics->open( getShardCount(), _pMetricRegistry );
        }
        // 엔진 영역은 역할마다 맡는 종류가 다르다(클라이언트: 서버 틱 · 종료 통지 · 상한, 서버: 합성 해시). 키트 · 게임 영역과 겹치지 않으므로 거절되면 이 라우터를 다른 누가 엔진 영역에 썼다는 결함이다.
        _engineMessageHandler->setRole( params._role );
        _routerSubscription = _router.registerHandler( _engineMessageHandler.get() );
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
            _state._bTicketBound  = params._credentials._tokenSize > 0 ? SW_TRUE : SW_FALSE;
            _state._connectFuture = startClientConnect();
        }
        // 미룬 서버는 소켓만 묶었다. 핸드셰이크는 읽지 않고 소켓에 쌓여 `startListening` 뒤에 인증기를 지난다.
        const bool bDeferred = bServer && params._bDeferListen;
        if ( bDeferred )
        {
            _state._deferredListen = params;
        }
        else if ( _shardSet->start( params._role ) == false )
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
            SW_LOG_ERROR_ID( "NetSessionSubsystem.NoDeferredListen", "Net session has no server waiting to listen - open it with NetSessionParams::tryMakeServer (or the dedicated server launch) first" );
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
        if ( _shardSet->start( params._role ) == false )
        {
            shutdown();
            return false;
        }
        logListening( params );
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
        const int32 streamShardCount = params.getStreamShardCount();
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
        const optional<NetSessionParams> params = NetSessionParams::tryMakeLaunch( _launchOverride, _connectSecurity );
        if ( params.has_value() == false )
            return false; // 까닭은 만든 쪽이 알렸다
        if ( params->_role == NetSessionRole::None )
            return true;
        if ( initialize( *params ) == false )
            return false; // 실패는 initialize 가 알린다
        if ( wireContent._contentConfigHash != 0 )
            SW_LOG_INFO_ID( "NetSessionSubsystem.ContentConfigFolded", "Net session wire version carries content config %#", wireContent._contentConfigHash );
        if ( wireContent._replicatedSchemaHash != 0 )
            SW_LOG_INFO_ID( "NetSessionSubsystem.ReplicatedSchemaFolded", "Net session wire version carries replicated schema %#", wireContent._replicatedSchemaHash );
        return true;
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
        if ( _state._role == NetSessionRole::None && _shardSet->getShards().empty() )
        {
            _state = SessionState{};
            return;
        }
        // 스레드를 먼저 멈춘다 — 끊기 패킷은 disconnectAll 이 바로 보낸다(update 를 돌 스레드가 없어도).
        _shardSet->stopThreads();
        // 마지막 update 뒤에 쌓인 연결 사건도 로그에 남긴다 — 접속 직후 종료 명령이 같은 틱에 오면 update 없이 여기로 온다.
        // 처리기에는 나눠 주지 않는다(키트 처리기는 onShutdown 에서 내려갔다).
        if ( _state._role != NetSessionRole::None )
        {
            _listEventScratch.clear();
            // 받은 메시지를 남긴 연결의 끊김 사건은 다음 꺼내기에 온다(`NetEndpoint::pollInbound`). 스레드가 멈춰 더 쌓이지 않으므로 두 번이면 모두 나온다. 메시지는 버린다.
            NetInbound inbound;
            for ( int32 pollIndex = 0; pollIndex < 2; ++pollIndex )
            {
                _peers.pollInbound( inbound );
                _listEventScratch.insert( _listEventScratch.end(), inbound._listEvent.begin(), inbound._listEvent.end() );
            }
            logEvents( EventPhase::Closing );
            _shardMetrics->record( _listEventScratch, _peers, *_shardSet );
        }
        _shardSet->disconnectAll();
        if ( _state._role != NetSessionRole::None )
            SW_LOG_INFO_ID( "NetSessionSubsystem.NetSessionClosed", "Net session closed (%#)", EnumNameCache::getEnumName( _state._role ) );
        _providerRetiring.reset();
        _routerSubscription.reset();
        if ( _state._role != NetSessionRole::None )
            _router.closeSession(); // 씬의 컴포넌트가 쥔 처리기 등록 · 링크가 여기서 함께 끝난다 — 다음 세션이 닫힌 세션의 처리기를 부르지 않는다
        _peers.shutdown();
        _shardSet->clear();
        _shardMetrics->clear();
        _assetDigest->clear();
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
        _shardMetrics->record( _listEventScratch, _peers, *_shardSet );
        if ( _state._role == NetSessionRole::Client )
            _assetDigest->sendChanges();
        else
            _assetDigest->disconnectMismatched();
    }

    void NetSessionSubsystem::pollTransport()
    {
        const DeterministicRunPolicy& policy = DeterministicRunUtil::getRunPolicy();
        if ( policy.getFrameBarrier() == nullptr )
            return;
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        _router.setClock( DeterministicRunUtil::getRunClock() );
        const MonotonicNanoseconds now = policy.getClock().now();
        for ( const unique_ptr<ShardSet::Shard>& shard : _shardSet->getShards() )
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
        _shardMetrics->registerSeries( _pMetricRegistry );
    }

    void NetSessionSubsystem::unlinkMetricRegistry()
    {
        _pMetricRegistry = nullptr;
        _shardMetrics->registerSeries( nullptr ); // 지울 레지스트리의 시리즈를 들고 있지 않게 비운다
    }

    int32 NetSessionSubsystem::getShardCount() const
    {
        return static_cast<int32>( _shardSet->getShards().size() );
    }

    int32 NetSessionSubsystem::getConnectedCount() const
    {
        return _state._role == NetSessionRole::None ? 0 : _peers.getConnectedCount();
    }

    int32 NetSessionSubsystem::getUnfinishedConnectionCount() const
    {
        int32 count = 0;
        for ( const unique_ptr<ShardSet::Shard>& shard : _shardSet->getShards() )
        {
            count += shard->_host.getCounters()._occupiedCount;
        }
        return count;
    }

    INetTransport* NetSessionSubsystem::findTransportDecorator( int32 shardIndex )
    {
        const bool bOutOfRange = shardIndex < 0 || getShardCount() <= shardIndex;
        return bOutOfRange ? nullptr : _shardSet->getShards()[static_cast<size_t>( shardIndex )]->_decorator.get();
    }

    NetEndpoint& NetSessionSubsystem::getClientHost()
    {
        return _shardSet->getShards().front()->_host;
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
        // 이력을 남기는 서버만 번호를 보낸다. 클라이언트가 그 번호로 자기 해시를 남긴다.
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

    EngineFrameListener NetSessionSubsystem::makeClientHostFrameListener()
    {
        EngineFrameListener listener{};
        listener._onFrameBegin = SW_DELEGATE_METHOD( EngineFrameDelegate, &NetSessionSubsystem::onClientHostFrameBegin, this );
        listener._onFrameEnd   = SW_DELEGATE_METHOD( EngineFrameExitDelegate, &NetSessionSubsystem::onClientHostFrameEnd, this );
        return listener;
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

    void NetSessionSubsystem::disconnectPeers()
    {
        if ( _state._role == NetSessionRole::None )
            return;
        _state._connectFuture = TaskFuture<NetConnectResult>{}; // 붙는 중이던 것도 버린다 — 끊긴 채로 남는다
        _shardSet->disconnectAll();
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
        const NetStatsReport totals = sumConnectionStats( _peers );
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
        NetStatsReport           report = sumConnectionStats( _peers );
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
    SW_ENGINE_SUBSYSTEM( NetSessionSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        // 합성 기록은 등록 없이 코어 범위(콘텐츠 루트)에 있다. 받아도 의존을 적지 않는다(범위 수명이 보장한다).
        (void)scope.emplaceSubsystem<NetSessionSubsystem>( scope.get<const AssetComposition>() );
    } );
} // namespace sw
