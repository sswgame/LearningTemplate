#include "pch.h"

#include "Engine/Net/Server/ServerObservability.h"

#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Diagnostics/Observability/ProcessMetrics.h"
#include "Engine/Net/Network/NetSessionSubsystem.h"
#include "Engine/Net/Server/OpsHTTPEndpoint.h"
#include "Engine/Net/Server/ServerFrameHistory.h"
#include "Engine/Net/Server/ServiceHealthRegistry.h"
#include "Engine/System/Config/ServerConfig.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/IStreamTransport.h"

namespace sw
{
    namespace
    {
        struct ServerObservabilityInternal
        {
            /** @brief 프레임 이력 덤프(`dumpFrameHistory`)가 놓이는 폴더 이름입니다. 로그 폴더(`Logs`) 옆에 둔다(`Crashes` 묶음 폴더와 같은 자리). */
            static constexpr const utf8* kServerReportsFolderName = "ServerReports";
        };
    } // namespace

    ServerObservability::ServerObservability()
        : _pServerConfig{ nullptr }
        , _metricRegistry{ nullptr }
        , _healthRegistry{ nullptr }
        , _opsEndpoint{ nullptr }
        , _processMetrics{ nullptr }
        , _pTickHistogram{ nullptr }
        , _pDroppedTickCounter{ nullptr }
        , _pServiceConnectionGauge{ nullptr }
        , _pTickUtilizationGauge{ nullptr }
        , _frameHistory{ nullptr }
        , _crashExtraTextSource{ &ServerObservability::writeFrameCrashTail, this }
        , _crashExtraTextSubscription{}
        , _lastFrameDump{}
        , _loadWindowStart{}
        , _loadWindowBusyNanoseconds{ 0 }
        , _lastLoadWarning{}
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

    uint32 ServerObservability::writeFrameCrashTail( void* pUser, utf8* pOutText, uint32 capacity )
    {
        // 이력 링 버퍼를 직접 읽는다 — 할당 · 잠금 없음. 실을 틱 수는 설정이 정한다(문맥 파일 버퍼 8KB 안).
        const ServerObservability* pSelf  = static_cast<const ServerObservability*>( pUser );
        const bool                 bReady = pSelf != nullptr && pSelf->_frameHistory != nullptr && pSelf->_pServerConfig != nullptr;
        if ( bReady == false )
            return 0u;
        return pSelf->_frameHistory->writeCrashTail( pOutText, capacity, static_cast<uint32>( pSelf->_pServerConfig->_ops._crashTailTicks ) );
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
        _frameHistory          = make_unique<ServerFrameHistory>();
        _frameHistory->initialize( static_cast<uint32>( config._frameHistoryTicks ) );
        // 크래시 때 이력을 새 파일로 쓰지 않고, 크래시 핸들러가 문맥 파일을 쓰며 이 링 버퍼를 읽어 끝에 싣는다(풀기는 `shutdown`).
        if ( _frameHistory->getCapacity() > 0 )
            _crashExtraTextSubscription = engine::getSubsystem<CrashHandler>().registerExtraTextWriter( &_crashExtraTextSource );
        _processMetrics = make_unique<ProcessMetrics>();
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
        _opsEndpoint                      = make_unique<OpsHTTPEndpoint>( engine::getSubsystem<DeterministicRunSubsystem>().getClock() );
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
        _crashExtraTextSubscription.reset(); // 이력을 지우기 전에 푼다 — 크래시 경로가 지운 버퍼를 읽지 않게
        _frameHistory.reset();
        _healthRegistry.reset();
        _metricRegistry.reset();
        _pServerConfig = nullptr;
    }

    void ServerObservability::beginLoadWindow( MonotonicNanoseconds now )
    {
        _loadWindowStart           = now;
        _loadWindowBusyNanoseconds = 0;
    }

    void ServerObservability::recordTick( const ScopedMemoryTag& /*memoryScope*/, Duration tickTime, uint64 tickCount, int32 connectionCount, uint32 droppedTickTotal, MonotonicNanoseconds now )
    {
        _pTickHistogram->observe( tickTime.toSeconds() );
        _healthRegistry->markTick( now );
        _loadWindowBusyNanoseconds += tickTime.toNanoseconds();
        if ( _frameHistory == nullptr )
            return;
        ServerFrameSample sample;
        sample._tick             = tickCount;
        sample._bodyMicroseconds = tickTime.toMicroseconds();
        sample._connectionCount  = static_cast<uint32>( connectionCount );
        sample._droppedTickTotal = droppedTickTotal;
        _frameHistory->record( sample );
        const Duration slowTick  = _pServerConfig->_slowTickDump;
        const bool     bSlowTick = slowTick > Duration::zero() && tickTime >= slowTick;
        const bool     bDumpDue  = now - _lastFrameDump >= _pServerConfig->_ops._minFrameDumpInterval;
        if ( bSlowTick && bDumpDue )
        {
            _lastFrameDump = now;
            dumpFrameHistory( "slow_tick", tickCount );
        }
    }

    void ServerObservability::addDroppedTicks( uint32 dropped )
    {
        _pDroppedTickCounter->add( dropped );
    }

    void ServerObservability::markAlive( const ScopedMemoryTag& /*memoryScope*/, MonotonicNanoseconds now )
    {
        _healthRegistry->markTick( now );
    }

    void ServerObservability::dumpFrameHistory( const utf8* pReason, uint64 tickCount )
    {
        if ( _frameHistory == nullptr || _frameHistory->getCount() == 0 )
            return;
        const AbsolutePath crashFolder = engine::getSubsystem<CrashHandler>().getReportFolder();
        if ( crashFolder.empty() )
            return; // 로그 폴더가 서지 않았다 — 덤프를 놓을 곳이 없다
        const AbsolutePath   reportsFolder = crashFolder.getParent().join( ServerObservabilityInternal::kServerReportsFolderName );
        string               netStatsLine;
        NetSessionSubsystem* pNetSession = engine::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession != nullptr )
            netStatsLine = pNetSession->makeStatsReport().makeLine(); // 메시지 종류별 누적 셈 — 덤프 순간 한 번만 읽는다(틱마다 읽으면 Profiler 탭의 "지난 보고" 상태를 건드린다)
        string text;
        _frameHistory->writeReport( text, pReason, Process::getSessionID(), netStatsLine );
        string fileName{ "frames_" };
        fileName.append( Process::getSessionID() ).append( "_tick" ).append( to_string( tickCount ) ).append( "_" ).append( pReason ).append( ".txt" );
        const AbsolutePath path = reportsFolder.join( fileName );
        if ( FileUtil::writeFile( path, text ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "Server.FrameHistoryCouldNot", "Frame history could not be written to '%#'", path.c_str() );
            return;
        }
        SW_LOG_INFO_ID( "Server.FrameHistoryWrittenTicks", "Frame history (%#) written to '%#' (%# ticks)", pReason, path.c_str(), _frameHistory->getCount() );
    }

    void ServerObservability::updateLoad( MonotonicNanoseconds now )
    {
        const Duration window = now - _loadWindowStart;
        if ( window <= Duration::zero() )
            return;
        const float64 utilization  = static_cast<float64>( _loadWindowBusyNanoseconds ) / static_cast<float64>( window.toNanoseconds() );
        _loadWindowStart           = now;
        _loadWindowBusyNanoseconds = 0;
        if ( _pTickUtilizationGauge != nullptr )
            _pTickUtilizationGauge->set( utilization );
        const float64 warnRatio   = static_cast<float64>( _pServerConfig->_tickLoadWarnPercent ) * 0.01;
        const bool    bOverloaded = warnRatio > 0.0 && utilization > warnRatio;
        const bool    bWarnDue    = now - _lastLoadWarning >= _pServerConfig->_ops._loadWarningInterval;
        if ( bOverloaded && bWarnDue )
        {
            _lastLoadWarning = now;
            SW_LOG_WARNING_ID( "Server.ServerTickLoadPercent", "Server tick load is %# percent of the tick budget (warn above %# percent) - the server is close to falling behind", static_cast<int32>( utilization * constant::ratio::kPercent<float64> ),
                               _pServerConfig->_tickLoadWarnPercent );
        }
    }

    void ServerObservability::updateEverySecond( const ScopedMemoryTag& /*memoryScope*/, MonotonicNanoseconds now, int32 connectionCount )
    {
        if ( now < _nextProcessSample )
            return;
        _nextProcessSample = now + _pServerConfig->_ops._processSampleInterval;
        updateLoad( now );
        if ( _opsEndpoint != nullptr )
            _opsEndpoint->update(); // 요청 마감을 본다. 마감 단위가 초라 이 간격이면 된다
        if ( _processMetrics != nullptr )
            _processMetrics->update();
        if ( _pServiceConnectionGauge != nullptr )
            _pServiceConnectionGauge->set( static_cast<float64>( connectionCount ) );
    }
} // namespace sw
