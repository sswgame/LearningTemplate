#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogRecord.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 도배 창의 셈을 기다리는 요청입니다. 받은 문맥의 몸은 콜백 동안만 살아 있어 사본을 든다(크기는 `OnlineLimit::kMaxRequestBodySize` 이하). */
    struct OnlineServiceHost::WaitingRequest
    {
        NetRequestContext _context{}; ///< `_pBody` 는 비운다. 몸은 `_body` 다
        vector<uint8>     _body{};
    };

    namespace
    {
        /** @brief 전송 누계 칸 하나를 내보내는 지표의 이름과 설명입니다. */
        struct StreamStatMetric
        {
            const utf8* _pName;
            const utf8* _pHelp;
        };

        /** @brief 로그인한 계정의 서버 전체 요청 창 `host/acct/<계정 16진>` 입니다(휘발 저장소). 값은 창 안에서 센 수다. */
        struct HostAccountWindowKeyLayout
        {
            static constexpr const utf8* kLayout = "host/acct/%x";
        };
        /** @brief 로그인 전 주소의 서버 전체 요청 창 `host/addr/<주소 키 16진>` 입니다(`NetAddress::makeLimitKey`). */
        struct HostRemoteWindowKeyLayout
        {
            static constexpr const utf8* kLayout = "host/addr/%x";
        };
        using HostAccountWindowKey = ServiceKey<HostAccountWindowKeyLayout>;
        using HostRemoteWindowKey  = ServiceKey<HostRemoteWindowKeyLayout>;

        struct OnlineServiceHostInternal
        {
            /// 전송 누계 칸마다 지표 하나다. 칸을 더하면 줄이 모자라 컴파일이 멈춘다 — 세기만 하고 내보내지 않는 칸이 생기지 않는다.
            static constexpr auto kArrStreamStatMetric = EnumArray<StreamTransportStat, StreamStatMetric>::makeKeyed( {
                {          StreamTransportStat::AcceptedCount,                                                         { "service_stream_accepted_total", "Service stream connections accepted" }},
                {         StreamTransportStat::ConnectedCount,                                             { "service_stream_connected_total", "Service stream connections this process opened" }},
                {            StreamTransportStat::ClosedCount,                                                             { "service_stream_closed_total", "Service stream connections closed" }},
                {          StreamTransportStat::ReceivedBytes,                                                     { "service_stream_received_bytes_total", "Bytes received on service streams" }},
                {              StreamTransportStat::SentBytes,                                                             { "service_stream_sent_bytes_total", "Bytes sent on service streams" }},
                {       StreamTransportStat::ReceiveCallCount,                                                     { "service_stream_receive_calls_total", "Completed reads on service streams" }},
                {          StreamTransportStat::SendCallCount,                                                       { "service_stream_send_calls_total", "Completed writes on service streams" }},
                {StreamTransportStat::RejectedAtCapacityCount, { "service_stream_rejected_at_capacity_total", "Accepted sockets closed because the connection limit or the slot table was full" }},
                { StreamTransportStat::RejectedPerRemoteCount,     { "service_stream_rejected_per_remote_total", "Accepted sockets closed because the per-address connection limit was reached" }},
            } );

            /** @brief 노출이 @p exposure 인 서비스가 이 연결의 요청을 받는지입니다. GM 서비스는 GM 리슨의 연결만 받는다(GM 리슨이 없으면 기동이 멈춘다). */
            static bool isServedOn( OnlineServiceExposure exposure, bool bAdminConnection )
            {
                switch ( exposure )
                {
                    case OnlineServiceExposure::Player:
                        return bAdminConnection == false;
                    case OnlineServiceExposure::Admin:
                        return bAdminConnection;
                    case OnlineServiceExposure::PlayerAndAdmin:
                        return true;
                }
                return false;
            }

            /** @brief GM 리슨 없이 GM 서비스(`Admin`)를 올리려 하면 대상이 메서드 영역인 오류입니다. 플레이어 포트로 받는 숨은 폴백은 두지 않는다. */
            [[nodiscard]] static expected<void> validateExposure( const IOnlineServerService& service, bool bHasAdminListener )
            {
                if ( bHasAdminListener || service.getExposure() != OnlineServiceExposure::Admin )
                    return {};
                return unexpected( Error{ ErrorType::InvalidArgument, "the online service range is admin-only but the host has no admin listener (set the server config _adminServicePort)",
                                          to_string( static_cast<uint32>( service.getMethodRange() ) ) } );
            }
        };
    } // namespace

    /**
     * @class OnlineServiceHost::ListenerTransport
     * @brief 리슨마다 빌린 전송 하나(플레이어 · GM)를 묶어 전송 하나로 보입니다.
     * @details - 전송 계약(`IStreamTransport`)은 리슨이 하나라서 IOCP · epoll · 루프백 구현을 고치지 않고 전송 여럿을 묶는다.
     *          - 바깥 핸들의 슬롯 번호는 `안쪽 슬롯 × 리슨 수 + 리슨` 이다. 두 전송의 핸들이 겹치지 않고, 연결이 들어온 리슨을 핸들만으로 안다(`isAdminConnection`).
     *            세대는 그대로 두므로 무효 핸들(세대 0)은 무효로 남는다.
     *          - 콜백은 각 전송의 I/O 스레드에서 온다. 리슨마다 둔 중계(`ChildHandler`)는 바뀌지 않는 값만 읽으므로 겹쳐 불려도 된다.
     */
    class OnlineServiceHost::ListenerTransport final : public IStreamTransport
    {
    public:
        static constexpr uint32 kPlayerListener = 0;
        static constexpr uint32 kAdminListener  = 1;
        static constexpr uint32 kMaxListener    = 2;

        ListenerTransport( IStreamTransport* pPlayerTransport, IStreamTransport* pAdminTransport )
            : _arrHandler{}
            , _arrTransport{ pPlayerTransport, pAdminTransport }
            , _pHandler{ nullptr }
            , _listenerCount{ pAdminTransport != nullptr ? kMaxListener : 1 }
        {
            SW_ASSERT( pPlayerTransport != nullptr );
            for ( uint32 listener = 0; listener < kMaxListener; ++listener )
            {
                _arrHandler[listener]._pOwner   = this;
                _arrHandler[listener]._listener = listener;
            }
        }

        bool hasAdminListener() const { return _listenerCount == kMaxListener; }
        bool isAdminConnection( StreamConnectionHandle handle ) const { return handle.index() % _listenerCount == kAdminListener; }

        /** @brief GM 리슨에서 받기 시작합니다. GM 전송이 없으면 false 입니다. */
        [[nodiscard]] bool listenAdmin( const NetAddress& bindAddress ) { return hasAdminListener() && _arrTransport[kAdminListener]->listen( bindAddress ); }
        uint16             getAdminListenPort() const { return hasAdminListener() ? _arrTransport[kAdminListener]->getListenPort() : 0; }

        bool initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings ) override
        {
            _pHandler = pHandler;
            for ( uint32 listener = 0; listener < _listenerCount; ++listener )
            {
                if ( _arrTransport[listener]->initialize( &_arrHandler[listener], settings ) == false )
                    return false; // 이미 띄운 전송은 호스트의 정리(`shutdown`)가 내린다
            }
            return true;
        }

        void shutdown() override
        {
            for ( uint32 listener = _listenerCount; listener > 0; --listener )
            {
                _arrTransport[listener - 1]->shutdown();
            }
        }

        /** @brief 플레이어 리슨에서 받기 시작합니다. GM 리슨은 `listenAdmin` 입니다. */
        bool   listen( const NetAddress& bindAddress ) override { return _arrTransport[kPlayerListener]->listen( bindAddress ); }
        uint16 getListenPort() const override { return _arrTransport[kPlayerListener]->getListenPort(); }

        StreamConnectionHandle connect( const NetAddress& remote ) override { return makeOuterHandle( kPlayerListener, _arrTransport[kPlayerListener]->connect( remote ) ); }

        StreamSendResult send( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            return getTransport( handle ).send( makeInnerHandle( handle ), pData, size );
        }

        void close( StreamConnectionHandle handle, StreamCloseMode mode ) override { getTransport( handle ).close( makeInnerHandle( handle ), mode ); }

        void setReceivePaused( StreamConnectionHandle handle, bool bPaused ) override { getTransport( handle ).setReceivePaused( makeInnerHandle( handle ), bPaused ); }

        void markHandshakeComplete( StreamConnectionHandle handle ) override { getTransport( handle ).markHandshakeComplete( makeInnerHandle( handle ) ); }

        [[nodiscard]] bool setRemoteAddress( StreamConnectionHandle handle, const NetAddress& remote ) override
        {
            return getTransport( handle ).setRemoteAddress( makeInnerHandle( handle ), remote );
        }

        int32 pollIO( int32 timeoutMilli ) override
        {
            int32 completionCount = 0;
            for ( uint32 listener = 0; listener < _listenerCount; ++listener )
            {
                completionCount += _arrTransport[listener]->pollIO( timeoutMilli );
            }
            return completionCount;
        }

        NetAddress getRemoteAddress( StreamConnectionHandle handle ) const override
        {
            return getTransport( handle ).getRemoteAddress( makeInnerHandle( handle ) );
        }

        StreamTransportStats getStats() const override
        {
            StreamTransportStats total;
            for ( uint32 listener = 0; listener < _listenerCount; ++listener )
            {
                total += _arrTransport[listener]->getStats();
            }
            return total;
        }

    private:
        /** @brief 전송 하나의 콜백을 바깥 핸들로 바꿔 넘기는 중계입니다. */
        struct ChildHandler final : public IStreamHandler
        {
            ListenerTransport* _pOwner{ nullptr };
            uint32             _listener{ 0 };

            void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
            {
                _pOwner->_pHandler->onStreamOpened( _pOwner->makeOuterHandle( _listener, handle ), remote, origin );
            }
            void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
            {
                _pOwner->_pHandler->onStreamReceived( _pOwner->makeOuterHandle( _listener, handle ), pData, size );
            }
            void onStreamWritable( StreamConnectionHandle handle ) override { _pOwner->_pHandler->onStreamWritable( _pOwner->makeOuterHandle( _listener, handle ) ); }
            void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
            {
                _pOwner->_pHandler->onStreamClosed( _pOwner->makeOuterHandle( _listener, handle ), reason );
            }
        };

        StreamConnectionHandle makeOuterHandle( uint32 listener, StreamConnectionHandle inner ) const
        {
            SW_ASSERT( inner.index() <= ( constant::InvalidIndex::kUint32 - listener ) / _listenerCount );
            return StreamConnectionHandle::make( inner.index() * _listenerCount + listener, inner.generation() );
        }

        StreamConnectionHandle makeInnerHandle( StreamConnectionHandle outer ) const { return StreamConnectionHandle::make( outer.index() / _listenerCount, outer.generation() ); }

        IStreamTransport& getTransport( StreamConnectionHandle outer ) const { return *_arrTransport[outer.index() % _listenerCount]; }

    private:
        ChildHandler      _arrHandler[kMaxListener];
        IStreamTransport* _arrTransport[kMaxListener];
        IStreamHandler*   _pHandler;
        uint32            _listenerCount;
    };

    OnlineServiceHost::OnlineServiceHost()
        : _settings{}
        , _endpoint{}
        , _requestServer{}
        , _cacheRouter{}
        , _requestWindow{}
        , _listService{}
        , _listBusSubscription{}
        , _listBusScratch{}
        , _responseBytes{}
        , _mapConnection{}
        , _mapAccountToConnection{}
        , _streamMetrics{}
        , _pServerBus{}
        , _listenerTransport{}
        , _pBlockList{ nullptr }
        , _now{ 0 }
        , _busSubscriptionIDAllocator{}
        , _schemaHash{ 0 }
        , _bInitialized{ SW_FALSE }
    {
    }

    OnlineServiceHost::~OnlineServiceHost()
    {
        shutdown();
    }

    expected<void> OnlineServiceHost::initialize( IStreamTransport* pTransport, const OnlineServiceHostDesc& settings )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        if ( pTransport == nullptr )
            return unexpected( Error{ ErrorType::InvalidArgument, "online service host needs a stream transport" } );
        if ( settings._maxPendingCallsPerService < 1 )
            return unexpected( Error{ ErrorType::InvalidArgument, "online service host needs _maxPendingCallsPerService of at least 1 (the online server config sets it)" } );
        if ( settings.getAccountRequestLimit().isValid() == false || settings.getRemoteRequestLimit().isValid() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "online service host needs _requestBurstPerAccount and _requestBurstPerRemote of at least 2 and positive refill intervals (the online server config sets them)" } );
        // 요청 도배 제한을 서버 전체로 센다. 서버마다 메모리에 세면 서버 수만큼 한도가 곱해진다.
        if ( settings._pCacheStore == nullptr )
            return unexpected( Error{ ErrorType::InvalidArgument, "online service host needs a cache store to count request limits across servers (a single server uses the local memory cache)" } );
        // 열기만 하고 Hello 를 끝내지 않는 연결 · 한 주소가 슬롯을 다 잡는 연결은 전송이 끊는다(이 호스트가 Hello 뒤에 `markHandshakeComplete` 를 부른다).
        if ( settings._transportSettings._maxConnectionsPerRemote < 1 || settings._transportSettings._handshakeTimeout <= Duration::zero() )
            return unexpected( Error{ ErrorType::InvalidArgument, "online service host needs transport _maxConnectionsPerRemote of at least 1 and a positive _handshakeTimeout (the online server config sets them)" } );
        if ( settings._pServerBusTransport != nullptr && settings._pServerBusReadLog == nullptr )
            return unexpected( Error{ ErrorType::InvalidArgument, "online service host needs _pServerBusReadLog with a server bus transport (the assembly owns the bus read metric)" } );
        _settings          = settings;
        _listenerTransport = make_unique<ListenerTransport>( pTransport, settings._pAdminTransport );
        // 빌린 전송의 누계는 내려도 남는다. 같은 전송으로 다시 띄웠을 때 지난 몫을 한 번 더 세지 않게, 받기 시작하기 전의 누계를 이미 센 것으로 둔다.
        _streamMetrics._reported = _listenerTransport->getStats();
        _pServerBus              = settings._pServerBusTransport != nullptr ? make_unique<ServerBus>( *settings._pServerBusTransport, *settings._pServerBusReadLog ) : nullptr;
        _schemaHash              = OnlineProtocolRegistry::computeSchemaHash(); // 서비스를 올린 뒤 기동 때 한 번. 같은 빌드의 클라이언트와 같은 값이다
        if ( _endpoint.initialize( _listenerTransport.get(), settings._endpointSettings ) == false )
        {
            releaseTransportSide();
            return unexpected( Error{ ErrorType::ExternalFailure, "online service host could not set up its stream endpoint" } );
        }
        _requestServer.initialize( &_endpoint, settings._requestSettings );
        if ( _requestServer.registerMethod( OnlineHostMethod::kHello, SW_DELEGATE_METHOD( NetRequestFunction, &OnlineServiceHost::onNetRequest, this ) ) == false )
        {
            releaseTransportSide();
            return unexpected( Error{ ErrorType::AlreadyExists, "online service host methods are already registered" } );
        }
        for ( IOnlineServerService* pService : _listService )
        {
            expected<void> exposure = OnlineServiceHostInternal::validateExposure( *pService, _listenerTransport->hasAdminListener() );
            if ( exposure.has_value() == false )
            {
                releaseTransportSide();
                return exposure;
            }
            (void)registerMethodRange( pService->getMethodRange() ); // registerServerService 가 겹침을 이미 봤다
        }
        if ( _listenerTransport->initialize( &_endpoint, settings._transportSettings ) == false || _listenerTransport->listen( settings._listenAddress ) == false )
        {
            releaseTransportSide(); // 이미 선 엔드포인트 · 요청 서버 · 전송을 해제한다 — `_bInitialized` 가 거짓이라 `shutdown` 은 아무것도 하지 않는다
            return unexpected( Error{ ErrorType::ExternalFailure, "online service host could not listen", settings._listenAddress.toString() } );
        }
        const bool bAdminListenFailed = _listenerTransport->hasAdminListener() && _listenerTransport->listenAdmin( settings._adminListenAddress ) == false;
        if ( bAdminListenFailed )
        {
            releaseTransportSide();
            return unexpected( Error{ ErrorType::ExternalFailure, "online service host could not listen for the admin port", settings._adminListenAddress.toString() } );
        }
        _cacheRouter.initialize( *settings._pCacheStore );
        _requestWindow.initialize( _cacheRouter );
        if ( settings._pMetricRegistry != nullptr )
            registerStreamMetrics( *settings._pMetricRegistry );
        _bInitialized = SW_TRUE;
        return {};
    }

    void OnlineServiceHost::registerStreamMetrics( MetricRegistry& registry )
    {
        for ( const StreamCloseReason reason : EnumRange<StreamCloseReason>{} )
        {
            if ( reason == StreamCloseReason::None )
                continue; // 닫힘 사유가 아니다
            const vector<MetricLabel> listLabel{
                MetricLabel{ "reason", EnumNameCache::getEnumName( reason ) }
            };
            _streamMetrics._arrDisconnectCounter[reason] = registry.registerCounter( "service_stream_disconnects_total", "Service stream connections closed, by reason", listLabel );
        }
        for ( const StreamTransportStat stat : EnumRange<StreamTransportStat>{} )
        {
            const StreamStatMetric& metric            = OnlineServiceHostInternal::kArrStreamStatMetric[stat];
            _streamMetrics._arrTransportCounter[stat] = registry.registerCounter( metric._pName, metric._pHelp );
        }
        _streamMetrics._pOpenGauge = registry.registerGauge( "service_stream_open_connections", "Service stream connections open at the transport (handshakes in progress included)" );
    }

    void OnlineServiceHost::recordStreamMetrics()
    {
        if ( _streamMetrics._pOpenGauge == nullptr )
            return; // 레지스트리를 주지 않았거나 등록이 오류로 끝났다(레지스트리가 남겼다)
        const StreamTransportStats stats = _listenerTransport->getStats();
        for ( const StreamTransportStat stat : EnumRange<StreamTransportStat>{} )
        {
            MetricCounter* const pCounter = _streamMetrics._arrTransportCounter[stat];
            if ( pCounter != nullptr )
                pCounter->add( stats._arrTotal[stat] - _streamMetrics._reported._arrTotal[stat] );
        }
        _streamMetrics._pOpenGauge->set( static_cast<float64>( stats._openCount ) );
        _streamMetrics._reported = stats;
    }

    void OnlineServiceHost::shutdown()
    {
        if ( _bInitialized == SW_FALSE )
            return;
        _bInitialized = SW_FALSE;
        _requestWindow.shutdown(); // 셈을 기다리던 요청은 답 없이 버린다. 연결이 곧 닫힌다
        _cacheRouter.shutdown();   // 기다리던 캐시 요청은 Unavailable 로 한 번씩 — 서비스를 내리기 전
        // 서비스가 가진 호스트 포인터 · 구독을 여기서 분리하게 한다 — 서비스 객체는 호스트보다 늦게 종료돼도 된다(사라진 호스트를 부르지 않는다).
        for ( size_t index = _listService.size(); index > 0; --index )
        {
            _listService[index - 1]->onHostShutdown( *this );
        }
        // 서비스가 풀지 않은 구독은 무효로 만들고 버스 구독을 닫는다(같은 주제의 항목이 여럿이어도 버스에는 한 번 구독했다).
        _subscriptions.detachAll();
        vector<string> listOpenTopic;
        for ( const BusSubscription& subscription : _listBusSubscription )
        {
            listOpenTopic.push_back( subscription._topic );
        }
        VectorUtil::sortUnique( listOpenTopic );
        for ( const string& topic : listOpenTopic )
        {
            _settings._pServerBusTransport->unsubscribe( topic );
        }
        _listBusSubscription.clear();
        releaseTransportSide();
    }

    void OnlineServiceHost::releaseTransportSide()
    {
        if ( _listenerTransport != nullptr )
        {
            // 전송을 내리며 닫는 연결은 poll 이 더 돌지 않아 `onEndpointClosed` 로 오지 않는다. 여기서 종료 사유로 세고, 마지막 누계와 열린 연결 수(0)를 올린다.
            const int32 openCount = _listenerTransport->getStats()._openCount;
            _listenerTransport->shutdown();
            MetricCounter* const pShutdownCounter = _streamMetrics._arrDisconnectCounter[StreamCloseReason::Shutdown];
            if ( pShutdownCounter != nullptr )
                pShutdownCounter->add( static_cast<uint64>( openCount ) );
            recordStreamMetrics();
        }
        _requestServer.shutdown();
        _endpoint.shutdown();
        _mapConnection.clear();
        _mapAccountToConnection.clear();
        _streamMetrics = StreamMetrics{}; // 시리즈는 레지스트리 것이다 — 다시 띄우면 `initialize` 가 전송의 누계에 맞춰 이어 센다
        _listenerTransport.reset();       // 엔드포인트가 내려간 뒤 — 엔드포인트는 이 묶음을 전송으로 들고 있었다
    }

    bool OnlineServiceHost::registerServerService( IOnlineServerService* pService )
    {
        SW_ASSERT( pService != nullptr );
        const uint16 range = pService->getMethodRange();
        if ( OnlineMethodRange::getRangeBase( range ) != range || range == OnlineMethodRange::kHost )
        {
            SW_LOG_ERROR_ID( "OnlineHost.RangeNotABase", "Online service range %# is not a range base (a multiple of 0x100 above the host range)", static_cast<uint32>( range ) );
            return false;
        }
        if ( findService( range ) != nullptr )
        {
            // Reject: 부른 쪽(`IOnlineServerKit::registerServerService`)이 false 를 `AlreadyExists` 오류로 바꿔 서버 기동을 멈춘다. 언리얼 · Godot 의 클래스 등록처럼 먼저 것을 둔다.
            StringBuilder<constant::buffer::kMax32> rangeName;
            rangeName.appendFormat( "%#", static_cast<uint32>( range ) );
            RegistrationUtil::reportRejected( RegistrationResult::DuplicateName, "Online service method range", rangeName.view(), nullptr, DuplicateNamePolicy::Reject );
            return false;
        }
        if ( _bInitialized == SW_TRUE )
        {
            const expected<void> exposure = OnlineServiceHostInternal::validateExposure( *pService, _listenerTransport->hasAdminListener() );
            if ( exposure.has_value() == false )
            {
                SW_LOG_ERROR_ID( "OnlineHost.ExposureRefused", "%#", exposure.error() );
                return false;
            }
            if ( registerMethodRange( range ) == false )
                return false;
        }
        _listService.push_back( pService );
        return true;
    }

    bool OnlineServiceHost::registerMethodRange( uint16 range )
    {
        for ( uint16 offset = 0; offset < OnlineMethodRange::kMethodCount; ++offset )
        {
            if ( _requestServer.registerMethod( static_cast<uint16>( range + offset ), SW_DELEGATE_METHOD( NetRequestFunction, &OnlineServiceHost::onNetRequest, this ) ) )
                continue;
            for ( uint16 undo = 0; undo < offset; ++undo )
            {
                _requestServer.unregisterMethod( static_cast<uint16>( range + undo ) );
            }
            return false;
        }
        return true;
    }

    void OnlineServiceHost::update( UnixMilliseconds now )
    {
        if ( _bInitialized == SW_FALSE )
            return;
        _now = now;
        if ( _settings._transportSettings._ioThreadCount == 0 )
            (void)_listenerTransport->pollIO( 0 );
        (void)_endpoint.poll( *this );
        recordStreamMetrics();
        _requestServer.update();
        (void)_cacheRouter.poll();
        if ( _settings._pServerBusTransport != nullptr )
        {
            _listBusScratch.clear();
            (void)_settings._pServerBusTransport->pollMessages( _listBusScratch );
            for ( const ServerBusMessage& message : _listBusScratch )
            {
                dispatchServerBusMessage( *_pServerBus, message ); // 전송이 있으면 `initialize` 가 앞을 만들었다
            }
        }
        if ( _settings._pServiceStore != nullptr )
        {
            // 고정 걸음 실행은 시뮬레이션 시각이 벽시계보다 앞서 간다. 맡긴 저장 일을 이 걸음에서 끝내지 않으면 요청 하나에 드는 시뮬레이션 시간이 디스크 속도에 달린다. 시한을 넘긴 일은 다음 갱신이 거둔다.
            if ( DeterministicRunUtil::getRunPolicy().getFixedFrameDelta() > Duration::zero() )
                (void)_settings._pServiceStore->drain( Deadline::after( ClockReference::realTime(), ServiceStore::kStopDrain ) );
            (void)_settings._pServiceStore->pollCompletions(); // 끝난 저장 일의 complete 가 맡긴 서비스를 부른다 — 서비스 틱보다 먼저
        }
        for ( IOnlineServerService* pService : _listService )
        {
            pService->onServiceTick( *this, now );
        }
    }

    bool OnlineServiceHost::respondOk( const NetRequestToken& token, const BitWriter& body, NetResponseRetention retention )
    {
        const vector<uint8>& bodyBytes = body.getBytes();
        return _requestServer.respond( token, NetRequestStatus::Ok, bodyBytes.data(), body.getByteCount(), retention );
    }

    bool OnlineServiceHost::respondError( const NetRequestToken& token, uint16 errorCode, const BitWriter* pDetail )
    {
        _responseBytes.clear();
        ByteOrderCodec::appendUint16( _responseBytes, errorCode );
        if ( pDetail != nullptr )
            _responseBytes.insert( _responseBytes.end(), pDetail->getBytes().begin(), pDetail->getBytes().begin() + pDetail->getByteCount() );
        const NetResponseRetention retention = OnlineError::isRetryable( errorCode ) ? NetResponseRetention::Discard : NetResponseRetention::Keep; // 다시 하라는 오류를 기억하면 같은 키의 재시도가 같은 오류만 받는다
        return _requestServer.respond( token, NetRequestStatus::ApplicationError, _responseBytes.data(), static_cast<int32>( _responseBytes.size() ), retention );
    }

    AccountLinkResult OnlineServiceHost::linkAccount( StreamConnectionHandle connection, AccountID accountID )
    {
        if ( accountID == kInvalidAccountID )
            return AccountLinkResult::InvalidAccount;
        const auto connectionIt = _mapConnection.find( connection.getPacked() );
        if ( connectionIt == _mapConnection.end() )
            return AccountLinkResult::ConnectionGone;
        if ( connectionIt->second._accountID != kInvalidAccountID && connectionIt->second._accountID != accountID )
            return AccountLinkResult::ConnectionHasOtherAccount; // 한 연결에 계정 하나
        const auto boundIt = _mapAccountToConnection.find( accountID );
        if ( boundIt != _mapAccountToConnection.end() && boundIt->second != connection )
            return AccountLinkResult::AccountLinkedElsewhere;
        const bool bNewlyBound          = boundIt == _mapAccountToConnection.end();
        connectionIt->second._accountID = accountID;
        if ( bNewlyBound )
            _mapAccountToConnection.emplace( accountID, connection );
        _requestServer.setPrincipal( connection, accountID ); // 멱등 범위 = 계정(재접속한 재시도도 잡힌다)
        if ( bNewlyBound )
        {
            for ( IOnlineServerService* pService : _listService )
            {
                pService->onAccountJoined( *this, accountID );
            }
        }
        return AccountLinkResult::Linked;
    }

    void OnlineServiceHost::unlinkAccount( AccountID accountID )
    {
        const auto boundIt = _mapAccountToConnection.find( accountID );
        if ( boundIt == _mapAccountToConnection.end() )
            return;
        const StreamConnectionHandle connection = boundIt->second;
        _mapAccountToConnection.erase( boundIt );
        const auto connectionIt = _mapConnection.find( connection.getPacked() );
        if ( connectionIt != _mapConnection.end() )
            connectionIt->second._accountID = kInvalidAccountID;
        _endpoint.close( connection, StreamCloseMode::Graceful );
        notifyAccountLeft( accountID );
    }

    bool OnlineServiceHost::tryGetConnection( AccountID accountID, StreamConnectionHandle& outConnection ) const
    {
        const auto boundIt = _mapAccountToConnection.find( accountID );
        if ( boundIt == _mapAccountToConnection.end() )
            return false;
        outConnection = boundIt->second;
        return true;
    }

    bool OnlineServiceHost::sendPush( AccountID accountID, uint16 type, const BitWriter& body )
    {
        StreamConnectionHandle connection;
        if ( tryGetConnection( accountID, connection ) == false )
            return false;
        return sendPushToConnection( connection, type, body );
    }

    bool OnlineServiceHost::sendPushFrom( AccountID senderID, AccountID accountID, uint16 type, const BitWriter& body )
    {
        StreamConnectionHandle connection;
        if ( tryGetConnection( accountID, connection ) == false )
            return false;
        // 관계를 아직 읽지 않았으면(Unknown) 막힌 것처럼 버린다. 로그인 직후에 막은 사람의 초대가 새지 않게 한다(채팅의 실시간 전달과 같은 규칙).
        const bool bBlocked = _pBlockList != nullptr && senderID != kInvalidAccountID && _pBlockList->getBlockState( accountID, senderID ) != AccountBlockState::NotBlocked;
        if ( bBlocked )
            return true;
        return sendPushToConnection( connection, type, body );
    }

    int32 OnlineServiceHost::sendPushToAll( uint16 type, const BitWriter& body )
    {
        int32 sentCount = 0;
        for ( const auto& [accountID, connection] : _mapAccountToConnection )
        {
            sentCount += sendPushToConnection( connection, type, body ) ? 1 : 0;
        }
        return sentCount;
    }

    Subscription OnlineServiceHost::subscribeServerBus( string_view topic, IOnlineServerService* pService )
    {
        // 버스가 없을 때 조용히 넘기면 `initialize` 전에 부른 구독이 소리 없이 사라진다 — 서버 한 대인지는 부르는 쪽이 가른다.
        if ( _settings._pServerBusTransport == nullptr || _bInitialized == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "OnlineHost.BusSubscribeWithoutTransport", "OnlineServiceHost: subscribeServerBus('%#') without a server bus - check getServerBus() first (single server, or called before initialize)", topic );
            return Subscription{};
        }
        if ( pService == nullptr )
        {
            SW_LOG_ERROR_ID( "OnlineHost.BusSubscribeNullService", "OnlineServiceHost: subscribeServerBus('%#') got a null service", topic );
            return Subscription{};
        }
        bool bTopicOpen = false;
        for ( const BusSubscription& subscription : _listBusSubscription )
        {
            if ( subscription._topic == topic && subscription._pService == pService )
            {
                // 두 구독이 한 항목을 나눠 가지면 먼저 풀린 쪽이 다른 쪽의 구독까지 끊는다 — 처음 받은 구독을 쥔다.
                SW_LOG_ERROR_ID( "OnlineHost.BusSubscribeTwice", "OnlineServiceHost: the service already subscribes '%#' - keep the first Subscription", topic );
                return Subscription{};
            }
            bTopicOpen = bTopicOpen || subscription._topic == topic;
        }
        if ( bTopicOpen == false )
            _settings._pServerBusTransport->subscribe( topic );
        const uint64 subscriptionID = _busSubscriptionIDAllocator.allocate();
        _listBusSubscription.push_back( BusSubscription{ string( topic ), pService, subscriptionID } );
        return _subscriptions.issue( subscriptionID );
    }

    void OnlineServiceHost::applyServerBusTopicChanges( const vector<ServerBusTopicChange>& listChange, IOnlineServerService* pService, unordered_map<string, Subscription>& inoutMapSubscription )
    {
        for ( const ServerBusTopicChange& change : listChange )
        {
            if ( change._bSubscribe == SW_FALSE )
            {
                inoutMapSubscription.erase( change._topic ); // 구독이 사라지며 끊는다
                continue;
            }
            const bool bNewSubscribe = getServerBus() != nullptr && ContainerUtil::contains( inoutMapSubscription, change._topic ) == false; // 서버가 한 대면 들을 버스가 없다
            if ( bNewSubscribe )
                inoutMapSubscription.emplace( change._topic, subscribeServerBus( change._topic, pService ) );
        }
    }

    void OnlineServiceHost::releaseSubscription( uint64 id )
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&BusSubscription::_subscriptionID>( _listBusSubscription, id );
        if ( index.has_value() == false )
            return;
        const string topic = _listBusSubscription[*index]._topic;
        VectorUtil::removeAt( _listBusSubscription, static_cast<size_t>( *index ) );
        const bool bTopicStillOpen = ContainerUtil::containsIf( _listBusSubscription, [&topic]( const BusSubscription& subscription )
        { return subscription._topic == topic; } );
        if ( bTopicStillOpen == false )
            _settings._pServerBusTransport->unsubscribe( topic );
    }

    uint16 OnlineServiceHost::getListenPort() const
    {
        return _listenerTransport != nullptr ? _listenerTransport->getListenPort() : 0;
    }

    uint16 OnlineServiceHost::getAdminListenPort() const
    {
        return _listenerTransport != nullptr ? _listenerTransport->getAdminListenPort() : 0;
    }

    void OnlineServiceHost::onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin /*origin*/ )
    {
        ConnectionState& connection = _mapConnection[handle.getPacked()];
        connection                  = ConnectionState{};
        connection._remoteKey       = remote.makeLimitKey();
        connection._bAdminListener  = _listenerTransport->isAdminConnection( handle ) ? SW_TRUE : SW_FALSE;
    }

    void OnlineServiceHost::onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize )
    {
        if ( _requestServer.handleFrame( handle, type, pBody, bodySize ) )
            return;
        // 클라이언트 → 서버 Message 프레임은 이 틀에 없다(요청-응답만) — 버린다.
    }

    void OnlineServiceHost::onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        // 엔드포인트가 정한 마지막 사유다(프로토콜 오류 · 보낼 줄 넘침은 전송이 아는 사유보다 앞선다). 열린 적 없는 연결(핸드셰이크 시한)도 한 번 온다.
        MetricCounter* const pDisconnectCounter = reason < StreamCloseReason::Count ? _streamMetrics._arrDisconnectCounter[reason] : nullptr;
        if ( pDisconnectCounter != nullptr )
            pDisconnectCounter->add();
        _requestServer.onConnectionClosed( handle );
        for ( IOnlineServerService* pService : _listService )
        {
            pService->onConnectionClosed( *this, handle );
        }
        const auto connectionIt = _mapConnection.find( handle.getPacked() );
        if ( connectionIt == _mapConnection.end() )
            return;
        const AccountID accountID = connectionIt->second._accountID;
        _mapConnection.erase( connectionIt );
        if ( accountID == kInvalidAccountID )
            return;
        const auto boundIt = _mapAccountToConnection.find( accountID );
        if ( boundIt != _mapAccountToConnection.end() && boundIt->second == handle )
        {
            _mapAccountToConnection.erase( boundIt );
            notifyAccountLeft( accountID );
        }
    }

    void OnlineServiceHost::onNetRequest( NetRequestServer& /*server*/, const NetRequestContext& context )
    {
        const auto connectionIt = _mapConnection.find( context._token._handle.getPacked() );
        if ( connectionIt == _mapConnection.end() )
            return; // 닫히는 연결
        ConnectionState& connection = connectionIt->second;
        const uint16     method     = context._token._method;
        if ( method == OnlineHostMethod::kHello && connection._bHelloDone == SW_FALSE )
        {
            handleHello( context, connection );
            return;
        }
        if ( method == OnlineHostMethod::kHello )
        {
            // Hello 는 연결마다 한 번이다. 두 번째부터 답하면 요청 창(계정 · 주소)을 거치지 않는 요청을 끝없이 보낼 수 있다
            (void)respondError( context._token, OnlineError::kInvalidRequest );
            _endpoint.close( context._token._handle, StreamCloseMode::Graceful );
            return;
        }
        if ( connection._bHelloDone == SW_FALSE || context._bodySize > OnlineLimit::kMaxRequestBodySize )
        {
            (void)respondError( context._token, OnlineError::kInvalidRequest );
            return;
        }
        // 도배 제한은 로그인했으면 계정마다, 아니면 주소마다 서버 전체 창으로 센다. 몸은 콜백 동안만 살아 있어 사본을 들고 기다린다.
        WaitingRequest waiting;
        waiting._context        = context;
        waiting._context._pBody = nullptr;
        waiting._body.assign( context._pBody, context._pBody + context._bodySize );
        if ( connection._accountID != kInvalidAccountID )
            recordRequest( HostAccountWindowKey{ connection._accountID }.view(), _settings.getAccountRequestLimit(), std::move( waiting ) );
        else
            recordRequest( HostRemoteWindowKey{ connection._remoteKey }.view(), _settings.getRemoteRequestLimit(), std::move( waiting ) );
    }

    void OnlineServiceHost::recordRequest( string_view key, const SharedWindowLimit& limit, WaitingRequest&& waiting )
    {
        _requestWindow.record( key, limit, [this, waiting = std::move( waiting )]( const SharedWindowDecision& windowReply )
        { dispatchRequest( waiting, windowReply ); } );
    }

    void OnlineServiceHost::dispatchRequest( const WaitingRequest& waiting, const SharedWindowDecision& windowReply )
    {
        const NetRequestContext& context      = waiting._context;
        const auto               connectionIt = _mapConnection.find( context._token._handle.getPacked() );
        if ( connectionIt == _mapConnection.end() )
            return; // 셈을 기다리는 사이 닫힌 연결
        ConnectionState& connection = connectionIt->second;
        const uint16     method     = context._token._method;
        if ( windowReply._result == SharedWindowResult::OverLimit )
        {
            BitWriter detail;
            OnlineError::writeRetryAfter( detail, windowReply._retryAfter );
            (void)respondError( context._token, OnlineError::kRateLimited, &detail );
            return;
        }
        if ( windowReply.isAllowed() == false )
        {
            (void)respondError( context._token, windowReply.getError() ); // 캐시가 세지 못하면 받지 않는다(fail-closed)
            return;
        }
        IOnlineServerService* pService = findService( method );
        const bool            bServed  = pService != nullptr && OnlineServiceHostInternal::isServedOn( pService->getExposure(), connection._bAdminListener == SW_TRUE );
        if ( bServed == false )
        {
            (void)respondError( context._token, OnlineError::kInvalidRequest );
            return;
        }
        if ( connection._accountID == kInvalidAccountID && pService->isAnonymousMethod( method ) == false )
        {
            (void)respondError( context._token, OnlineError::kUnauthenticated );
            return;
        }
        OnlineCallContext callContext;
        callContext._token          = context._token;
        callContext._idempotencyKey = context._idempotencyKey;
        callContext._connection     = context._token._handle;
        callContext._accountID      = connection._accountID;
        callContext._remoteKey      = connection._remoteKey;
        callContext._traceID        = context._traceID;
        callContext._now            = _now;
        callContext._method         = method;
        BitReader         body( waiting._body.data(), context._bodySize );
        LogContext::Scope scope( LogContext{ callContext._traceID, callContext._accountID } ); // 서비스가 맡긴 저장소 일까지 같은 꼬리표
        pService->onServiceRequest( *this, callContext, body );
    }

    void OnlineServiceHost::handleHello( const NetRequestContext& context, ConnectionState& connection )
    {
        // 몸: [스키마 해시 u64 리틀 엔디언][게임 빌드 blob][플랫폼 u8]. 해시는 다른 어떤 바이트보다 먼저 비교한다.
        const int32 hashSize    = OnlineProtocolConstant::kSchemaHashSize;
        const bool  bHashEquals = context._bodySize >= hashSize && ByteReader( context._pBody, static_cast<size_t>( context._bodySize ) ).readUint64() == _schemaHash;
        if ( bHashEquals == false )
        {
            respondVersionMismatch( context._token );
            _endpoint.close( context._token._handle, StreamCloseMode::Graceful ); // 답을 다 보낸 뒤 닫는다. 클라이언트는 다시 접속하지 않는다
            return;
        }
        BitReader     reader( context._pBody + hashSize, context._bodySize - hashSize );
        vector<uint8> buildBytes;
        const bool    bBuildRead = reader.readBlob( buildBytes, OnlineProtocolConstant::kMaxBuildTextSize );
        (void)reader.readBits( 8 ); // 플랫폼. 최소 빌드 버전 확인은 계정 키트 담당
        if ( bBuildRead == false || reader.hasFailed() )
        {
            (void)respondError( context._token, OnlineError::kInvalidRequest );
            _endpoint.close( context._token._handle, StreamCloseMode::Graceful ); // 해시는 같은데 몸이 깨졌다. 클라이언트도 실패로 끝내므로 연결을 남기지 않는다
            return;
        }
        connection._bHelloDone = SW_TRUE;
        _listenerTransport->markHandshakeComplete( context._token._handle );        // PROXY · WebSocket · TLS · Hello 를 모두 지났다 — 전송의 핸드셰이크 기한을 푼다
        (void)respondOk( context._token, BitWriter{}, NetResponseRetention::Keep ); // 빈 답이다. Hello 는 멱등 키 없이 온다
    }

    void OnlineServiceHost::respondVersionMismatch( const NetRequestToken& token )
    {
        _responseBytes.clear();
        ByteOrderCodec::appendUint16( _responseBytes, OnlineError::kVersionMismatch );
        ByteOrderCodec::appendUint64( _responseBytes, _schemaHash );
        (void)_requestServer.respond( token, NetRequestStatus::ApplicationError, _responseBytes.data(), static_cast<int32>( _responseBytes.size() ) );
    }

    IOnlineServerService* OnlineServiceHost::findService( uint16 method ) const
    {
        const uint16 range = OnlineMethodRange::getRangeBase( method );
        return VectorUtil::findBy<&IOnlineServerService::getMethodRange>( _listService, range );
    }

    bool OnlineServiceHost::sendPushToConnection( StreamConnectionHandle connection, uint16 type, const BitWriter& body )
    {
        _responseBytes.clear();
        ByteOrderCodec::appendUint16( _responseBytes, type ); // 종류 u16 리틀 엔디언(오류 코드와 같은 모양)
        _responseBytes.insert( _responseBytes.end(), body.getBytes().begin(), body.getBytes().begin() + body.getByteCount() );
        return IStreamTransport::isQueued( _endpoint.sendMessage( connection, _responseBytes.data(), static_cast<int32>( _responseBytes.size() ) ) );
    }

    void OnlineServiceHost::dispatchServerBusMessage( const ServerBus& bus, const ServerBusMessage& message )
    {
        // 서비스가 메시지를 받는 동안 구독을 바꿀 수 있다 — 대상 목록을 먼저 뽑는다.
        vector<IOnlineServerService*> listTarget;
        for ( const BusSubscription& subscription : _listBusSubscription )
        {
            if ( subscription._topic == message.getTopic() )
                listTarget.push_back( subscription._pService );
        }
        for ( IOnlineServerService* pService : listTarget )
        {
            pService->onServerBusMessage( *this, bus, message );
        }
    }

    void OnlineServiceHost::notifyAccountLeft( AccountID accountID )
    {
        for ( IOnlineServerService* pService : _listService )
        {
            pService->onAccountLeft( *this, accountID );
        }
    }
} // namespace sw
