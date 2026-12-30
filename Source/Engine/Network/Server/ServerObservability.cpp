#include "pch.h"

#include "Engine/Network/Server/ServerObservability.h"

#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Diagnostics/Observability/ProcessMetrics.h"
#include "Engine/Network/Server/OpsHTTPEndpoint.h"
#include "Engine/Network/Server/ServerFrameHistory.h"
#include "Engine/Network/Server/ServiceHealthRegistry.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"

namespace sw
{
    /**
     * @class ServerObservability::FrameHistoryRecorder
     * @brief 최근 틱의 이력을 남기고, 느린 틱이면 파일로 덤프하고, 크래시 문맥 파일에 끝부분을 싣습니다.
     */
    class ServerObservability::FrameHistoryRecorder
    {
    public:
        explicit FrameHistoryRecorder( const ServerConfig& config );

        FrameHistoryRecorder( const FrameHistoryRecorder& )            = delete;
        FrameHistoryRecorder& operator=( const FrameHistoryRecorder& ) = delete;

        /** @brief 틱 하나를 이력에 더하고, 느린 틱(`ServerConfig::_slowTickDump`)이면 간격 제한 안에서 덤프합니다. */
        void record( const ServerFrameHistory::Sample& sample, Duration tickTime, MonotonicNanoseconds now );

    private:
        /** @brief 크래시 핸들러가 부르는 글쓰기(`_crashExtraTextSource`, @p pUser 는 이 객체)입니다. 이력과 설정의 꼬리 틱 수를 함께 읽는다. */
        static uint32 writeCrashTail( void* pUser, utf8* pOutText, uint32 capacity );
        /** @brief 이력과 메시지 종류별 누적 셈을 `ServerReports/frames_<세션>_<틱>_<까닭>.txt` 로 씁니다. 이력이 비었거나 폴더를 만들 수 없으면 경고만 남깁니다. */
        void dump( const utf8* pReason, uint64 tickCount ) const;

    private:
        /** @brief 덤프가 놓이는 폴더 이름입니다. 로그 폴더(`Logs`) 옆에 둔다(`Crashes` 묶음 폴더와 같은 자리). */
        static constexpr const utf8* kReportsFolderName = "ServerReports";

        const ServerConfig&  _config;
        ServerFrameHistory   _history;                    ///< 최근 N 틱 기록
        CrashExtraTextSource _crashExtraTextSource;       ///< 크래시 문맥 파일에 `_history` 를 싣는 함수와 이 객체(구독보다 먼저 서고 늦게 사라진다)
        Subscription         _crashExtraTextSubscription; ///< `_crashExtraTextSource` 의 구독. 이력보다 뒤에 선언해 먼저 풀린다 — 크래시 경로가 지운 버퍼를 읽지 않게
        MonotonicNanoseconds _lastDump;                   ///< 마지막 덤프 시각(느린 틱 덤프의 간격 제한)
    };

    /**
     * @class ServerObservability::LoadWindow
     * @brief 틱 사용률(틱 본문 시간 ÷ 흐른 시간) 창입니다. 지표를 올리고, 설정한 비율을 넘으면 경고합니다.
     */
    class ServerObservability::LoadWindow
    {
    public:
        LoadWindow( const ServerConfig& config, MetricGauge* pUtilizationGauge, MonotonicNanoseconds start );

        /** @brief 틱 본문 시간을 창에 더합니다. */
        void addTick( Duration tickTime ) { _busyNanoseconds += tickTime.toNanoseconds(); }
        /** @brief 창을 닫아 사용률 지표 · 경고를 갱신하고 @p now 부터 새 창을 엽니다. */
        void update( MonotonicNanoseconds now );

    private:
        const ServerConfig&  _config;
        MetricGauge*         _pUtilizationGauge; ///< server_tick_utilization_ratio(레지스트리가 소유)
        MonotonicNanoseconds _start;             ///< 창의 시작
        int64                _busyNanoseconds;   ///< 창 안의 틱 본문 시간 합
        MonotonicNanoseconds _lastWarning;       ///< 마지막 사용률 경고(1 분에 한 번)
    };

    ServerObservability::FrameHistoryRecorder::FrameHistoryRecorder( const ServerConfig& config )
        : _config{ config }
        , _history{}
        , _crashExtraTextSource{ &FrameHistoryRecorder::writeCrashTail, this }
        , _crashExtraTextSubscription{}
        , _lastDump{}
    {
        _history.initialize( static_cast<uint32>( config._frameHistoryTicks ) );
        // 크래시 때 이력을 새 파일로 쓰지 않고, 크래시 핸들러가 문맥 파일을 쓰며 이 링 버퍼를 읽어 끝에 싣는다.
        if ( _history.getCapacity() > 0 )
            _crashExtraTextSubscription = engine::EngineScopeUtil::getSubsystem<CrashHandler>().registerExtraTextWriter( &_crashExtraTextSource );
    }

    void ServerObservability::FrameHistoryRecorder::record( const ServerFrameHistory::Sample& sample, Duration tickTime, MonotonicNanoseconds now )
    {
        _history.record( sample );
        const Duration slowTick  = _config._slowTickDump;
        const bool     bSlowTick = slowTick > Duration::zero() && tickTime >= slowTick;
        const bool     bDumpDue  = now - _lastDump >= _config._ops._minFrameDumpInterval;
        if ( bSlowTick && bDumpDue )
        {
            _lastDump = now;
            dump( "slow_tick", sample._tick );
        }
    }

    uint32 ServerObservability::FrameHistoryRecorder::writeCrashTail( void* pUser, utf8* pOutText, uint32 capacity )
    {
        // 이력 링 버퍼를 직접 읽는다 — 할당 · 잠금 없음. 실을 틱 수는 설정이 정한다(문맥 파일 버퍼 8KB 안).
        const FrameHistoryRecorder* pSelf = static_cast<const FrameHistoryRecorder*>( pUser );
        return pSelf == nullptr ? 0u : pSelf->_history.writeCrashTail( pOutText, capacity, static_cast<uint32>( pSelf->_config._ops._crashTailTicks ) );
    }

    void ServerObservability::FrameHistoryRecorder::dump( const utf8* pReason, uint64 tickCount ) const
    {
        if ( _history.getCount() == 0 )
            return;
        const AbsolutePath crashFolder = engine::EngineScopeUtil::getSubsystem<CrashHandler>().getReportFolder();
        if ( crashFolder.empty() )
            return; // 로그 폴더가 서지 않았다 — 덤프를 놓을 곳이 없다
        const AbsolutePath   reportsFolder = crashFolder.getParent().join( kReportsFolderName );
        string               netStatsLine;
        NetSessionSubsystem* pNetSession = engine::EngineScopeUtil::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession != nullptr )
            netStatsLine = pNetSession->makeStatsReport().makeLine(); // 메시지 종류별 누적 셈 — 덤프 순간 한 번만 읽는다(틱마다 읽으면 Profiler 탭의 "지난 보고" 상태를 건드린다)
        string text;
        _history.writeReport( text, pReason, Process::getSessionID(), netStatsLine );
        string fileName{ "frames_" };
        fileName.append( Process::getSessionID() ).append( "_tick" ).append( to_string( tickCount ) ).append( "_" ).append( pReason ).append( ".txt" );
        const AbsolutePath path = reportsFolder.join( fileName );
        if ( FileUtil::writeFile( path, text ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "Server.FrameHistoryCouldNot", "Frame history could not be written to '%#'", path.c_str() );
            return;
        }
        SW_LOG_INFO_ID( "Server.FrameHistoryWrittenTicks", "Frame history (%#) written to '%#' (%# ticks)", pReason, path.c_str(), _history.getCount() );
    }

    ServerObservability::LoadWindow::LoadWindow( const ServerConfig& config, MetricGauge* pUtilizationGauge, MonotonicNanoseconds start )
        : _config{ config }
        , _pUtilizationGauge{ pUtilizationGauge }
        , _start{ start }
        , _busyNanoseconds{ 0 }
        , _lastWarning{}
    {
    }

    void ServerObservability::LoadWindow::update( MonotonicNanoseconds now )
    {
        const Duration window = now - _start;
        if ( window <= Duration::zero() )
            return;
        const float64 utilization = static_cast<float64>( _busyNanoseconds ) / static_cast<float64>( window.toNanoseconds() );
        _start                    = now;
        _busyNanoseconds          = 0;
        if ( _pUtilizationGauge != nullptr )
            _pUtilizationGauge->set( utilization );
        const float64 warnRatio   = static_cast<float64>( _config._tickLoadWarnPercent ) / constant::ratio::kPercent<float64>;
        const bool    bOverloaded = warnRatio > 0.0 && utilization > warnRatio;
        const bool    bWarnDue    = now - _lastWarning >= _config._ops._loadWarningInterval;
        if ( bOverloaded && bWarnDue )
        {
            _lastWarning = now;
            SW_LOG_WARNING_ID( "Server.ServerTickLoadPercent", "Server tick load is %# percent of the tick budget (warn above %# percent) - the server is close to falling behind", static_cast<int32>( utilization * constant::ratio::kPercent<float64> ),
                               _config._tickLoadWarnPercent );
        }
    }

    ServerObservability::ServerObservability()
        : _pServerConfig{ nullptr }
        , _metricRegistry{ nullptr }
        , _healthRegistry{ nullptr }
        , _opsEndpoint{ nullptr }
        , _processMetrics{ nullptr }
        , _frameHistoryRecorder{ nullptr }
        , _loadWindow{ nullptr }
        , _pTickHistogram{ nullptr }
        , _pDroppedTickCounter{ nullptr }
        , _pServiceConnectionGauge{ nullptr }
        , _pTickUtilizationGauge{ nullptr }
        , _nextProcessSample{}
    {
    }

    ServerObservability::~ServerObservability() = default;

    bool ServerObservability::readOpsSettings( const ServerConfig& config, OpsHTTPEndpointDesc& outSettings )
    {
        if ( NetAddress::parse( config._opsListenAddress, static_cast<uint16>( config._opsPort ), outSettings._bindAddress ) == false )
        {
            SW_LOG_ERROR_ID( "Server.ServerConfigOpsListenAddressNot", "Server config _opsListenAddress '%#' is not an IP address", config._opsListenAddress.c_str() );
            return false;
        }
        outSettings._bindAddress._port = static_cast<uint16>( config._opsPort ); // 포트는 `_opsPort` 가 기준이다(주소 필드에 포트를 적어도 무시한다).
        // 토큰은 환경에서만 읽는다(관리 채널과 같다). 없으면 인증 없이 열고, 그때는 루프백 · 사설 바인드만 받는다.
        (void)SecretText::tryReadEnvironmentNonEmpty( config._opsTokenEnvironment, outSettings._bearerToken );
        if ( outSettings._bearerToken.empty() && OpsHTTPEndpoint::isBindAllowedWithoutToken( outSettings._bindAddress ) == false )
        {
            SW_LOG_ERROR_ID( "Server.CheckOpsBindNeedsToken", "Server config opens the ops endpoint on '%#' (not loopback or private) but the token environment variable '%#' is not set",
                             config._opsListenAddress.c_str(), config._opsTokenEnvironment.c_str() );
            return false;
        }
        return true;
    }

    bool ServerObservability::initialize( const ServerConfig& config, MonotonicNanoseconds processStart )
    {
        _pServerConfig       = &config;
        _metricRegistry      = make_unique<MetricRegistry>();
        _healthRegistry      = make_unique<ServiceHealthRegistry>( config._ops._livenessTimeout );
        _pTickHistogram      = _metricRegistry->registerHistogram( "server_tick_seconds", "Dedicated server tick body duration", MetricRegistry::makeLatencyBounds() );
        _pDroppedTickCounter = _metricRegistry->registerCounter( "server_dropped_ticks_total", "Ticks dropped because the server fell too far behind" );
        _pServiceConnectionGauge =
            _metricRegistry->registerGauge( "server_service_connections", "Connections held by the server services (online service host and others)" );
        _pTickUtilizationGauge = _metricRegistry->registerGauge( "server_tick_utilization_ratio", "Tick body time divided by wall time over the last second (1.0 = no idle time left)" );
        _frameHistoryRecorder  = make_unique<FrameHistoryRecorder>( config );
        _processMetrics        = make_unique<ProcessMetrics>();
        _processMetrics->initialize( _metricRegistry.get(), WallClock::nowUnixMilliseconds() - ( MonotonicClock::now() - processStart ) );
        if ( config._opsPort == 0 )
            return true;
        OpsHTTPEndpointDesc opsSettings;
        if ( readOpsSettings( config, opsSettings ) == false )
            return false;
        unique_ptr<IStreamTransport> opsTransport = StreamTransportFactory::createPlatformTransport();
        if ( opsTransport == nullptr )
        {
            SW_LOG_ERROR_ID( "Server.OpsHTTPEndpointNeeds", "Ops HTTP endpoint needs a stream transport and this platform has none" );
            return false;
        }
        StreamTransportDesc transportSettings;
        transportSettings._ioThreadCount  = 1;
        transportSettings._maxConnections = config._ops._maxConnections;
        transportSettings._idleTimeout    = config._ops._idleTimeout;
        opsSettings._requestTimeout       = config._ops._requestTimeout;
        _opsEndpoint                      = make_unique<OpsHTTPEndpoint>( ClockReference::realTime() ); // 바깥 감시자의 소켓을 기다린다 — 배속 실행의 엔진 시계로 재면 요청이 오기 전에 마감이 지난다
        if ( _opsEndpoint->initialize( std::move( opsTransport ), transportSettings, opsSettings, *_metricRegistry, _healthRegistry.get() ) == false )
        {
            _opsEndpoint.reset();
            return false; // 운영자가 켠 엔드포인트를 열지 못하면 서버를 시작하지 않는다. 감시자가 볼 수 없는 서버이기 때문이다.
        }
        return true;
    }

    void ServerObservability::shutdown()
    {
        if ( _opsEndpoint != nullptr )
            _opsEndpoint->shutdown();
        _opsEndpoint.reset();
        _processMetrics.reset();
        _pTickHistogram          = nullptr;
        _pDroppedTickCounter     = nullptr;
        _pServiceConnectionGauge = nullptr;
        _pTickUtilizationGauge   = nullptr;
        _loadWindow.reset();
        _frameHistoryRecorder.reset();
        _healthRegistry.reset();
        _metricRegistry.reset();
        _pServerConfig = nullptr;
    }

    void ServerObservability::beginLoadWindow( MonotonicNanoseconds now )
    {
        _loadWindow = make_unique<LoadWindow>( *_pServerConfig, _pTickUtilizationGauge, now );
    }

    void ServerObservability::recordTick( Duration tickTime, uint64 tickCount, int32 connectionCount, uint32 droppedTickTotal, MonotonicNanoseconds now )
    {
        _pTickHistogram->observe( tickTime.toSeconds() );
        _healthRegistry->markTick( now );
        if ( _loadWindow != nullptr )
            _loadWindow->addTick( tickTime );
        ServerFrameHistory::Sample sample;
        sample._tick             = tickCount;
        sample._bodyMicroseconds = tickTime.toMicroseconds();
        sample._connectionCount  = static_cast<uint32>( connectionCount );
        sample._droppedTickTotal = droppedTickTotal;
        _frameHistoryRecorder->record( sample, tickTime, now );
    }

    void ServerObservability::addDroppedTicks( uint32 dropped )
    {
        _pDroppedTickCounter->add( dropped );
    }

    void ServerObservability::markAlive( MonotonicNanoseconds now )
    {
        _healthRegistry->markTick( now );
    }

    void ServerObservability::updateEverySecond( MonotonicNanoseconds now, int32 connectionCount )
    {
        if ( now < _nextProcessSample )
            return;
        _nextProcessSample = now + _pServerConfig->_ops._processSampleInterval;
        if ( _loadWindow != nullptr )
            _loadWindow->update( now );
        if ( _opsEndpoint != nullptr )
            _opsEndpoint->update(); // 요청 마감을 본다. 마감 단위가 초라 이 간격이면 된다
        if ( _processMetrics != nullptr )
            _processMetrics->update();
        if ( _pServiceConnectionGauge != nullptr )
            _pServiceConnectionGauge->set( static_cast<float64>( connectionCount ) );
    }
} // namespace sw
