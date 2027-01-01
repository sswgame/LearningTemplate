#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBotRunner.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Time/WallClock.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimitSettings.h"

#include "Programs/OnlineLoadBot/LoadBot.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"

#include <algorithm>

namespace sw
{
    LoadBotRunner::LoadBotRunner()
        : _listBot{}
        , _mapConnectionToBot{}
        , _scenario{}
        , _settings{}
        , _metrics{}
        , _arrivalSchedule{ 0, Duration::zero() }
        , _endpoint{}
        , _requestClient{}
        , _pTransport{ nullptr }
        , _start{}
        , _runID{ 0 }
        , _arrivedCount{ 0 }
        , _launchedCount{ 0 }
        , _bInitialized{ SW_FALSE }
    {
    }

    LoadBotRunner::~LoadBotRunner()
    {
        shutdown();
    }

    expected<void> LoadBotRunner::initialize( IStreamTransport* pTransport, const LoadBotScenario& scenario, const LoadBotRunnerDesc& settings )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        _scenario                 = scenario;
        _settings                 = settings;
        _runID                    = WallClock::nowUnixMilliseconds().count();
        const bool bDurationValid = _scenario._duration > Duration::zero() && _scenario._rampUp >= Duration::zero();
        if ( _scenario._botCount <= 0 || bDurationValid == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the scenario _load needs _clients > 0 and _duration > 0" } );
        if ( _scenario._executor == LoadBotExecutor::ConstantArrivalRate )
        {
            // 도착률은 길이 동안 고른 속도다 — 늘리는 시간을 받으면 그 값이 무엇을 뜻하는지 숨는다(조용히 버리지 않는다)
            if ( _scenario._rampUp != Duration::zero() || _scenario._arrivalRatePerSecond <= 0 )
                return unexpected( Error{ Error::Type::InvalidArgument, "constant_arrival_rate needs _load._rampUp 0 and _arrivalRatePerSecond > 0" } );
            _arrivalSchedule = LoadBotArrivalSchedule{ _scenario._arrivalRatePerSecond, _scenario._duration };
        }
        StreamTransportDesc transportSettings;
        transportSettings._ioThreadCount  = 0;
        transportSettings._maxConnections = MathUtil::max( transportSettings._maxConnections, _scenario._botCount + kSpareConnectionCount );
        StreamEndpointDesc endpointSettings;
        endpointSettings._pTLSContext      = settings._pTLSContext;
        endpointSettings._maxFrameBodySize = OnlineLimitSettings::kMaxFrameBytes; // 서버가 정한 상한을 받기 전에 선다 — 설정의 최대까지 받는다
        const bool bTransportSetupFailed   = pTransport == nullptr || _endpoint.initialize( pTransport, endpointSettings ) == false || pTransport->initialize( &_endpoint, transportSettings ) == false;
        if ( bTransportSetupFailed )
            return unexpected( Error{ Error::Type::ExternalFailure, "load bot runner could not start its stream transport" } );
        _pTransport = pTransport;
        _requestClient.initialize( &_endpoint );
        _listBot.reserve( static_cast<size_t>( _scenario._botCount ) );
        for ( int32 botIndex = 0; botIndex < _scenario._botCount; ++botIndex )
        {
            _listBot.push_back( make_unique<LoadBot>( this, botIndex ) );
        }
        _bInitialized = SW_TRUE;
        return {};
    }

    void LoadBotRunner::shutdown()
    {
        if ( _bInitialized == SW_FALSE )
            return;
        _bInitialized = SW_FALSE;
        for ( unique_ptr<LoadBot>& bot : _listBot )
        {
            bot->shutdown();
        }
        _requestClient.shutdown();
        _pTransport->shutdown();
        _endpoint.shutdown();
        _mapConnectionToBot.clear();
        _listBot.clear();
        _pTransport = nullptr;
    }

    MonotonicNanoseconds LoadBotRunner::getNow() const
    {
        return _start.has_value() ? kRunStart + ( _settings._clock.now() - *_start ) : kRunStart;
    }

    Duration LoadBotRunner::computeLaunchOffset( int32 botIndex ) const
    {
        return _scenario._rampUp * botIndex / MathUtil::max( 1, _scenario._botCount );
    }

    bool LoadBotRunner::update()
    {
        if ( _bInitialized == SW_FALSE )
            return false;
        if ( _start.has_value() == false )
            _start = _settings._clock.now();
        const MonotonicNanoseconds now = getNow();
        (void)_pTransport->pollIO( 0 );
        (void)_endpoint.poll( *this );
        _requestClient.update();

        const bool bArrivalsDone = launchDueBots( now );
        int32      runningCount  = 0;
        for ( int32 botIndex = 0; botIndex < _launchedCount; ++botIndex )
        {
            runningCount += _listBot[static_cast<size_t>( botIndex )]->update( now ) ? 1 : 0;
        }

        const bool     bArrival  = _scenario._executor == LoadBotExecutor::ConstantArrivalRate;
        const Duration runLength = bArrival ? _scenario._duration + _scenario._gracefulStop : _scenario._rampUp + _scenario._duration;
        const bool     bAllDone  = bArrivalsDone && runningCount == 0;
        const bool     bTimedOut = now >= kRunStart + runLength;
        if ( bTimedOut )
        {
            for ( int32 botIndex = 0; botIndex < _launchedCount; ++botIndex )
            {
                _listBot[static_cast<size_t>( botIndex )]->fail( "run.timeout" );
            }
        }
        return bAllDone == false && bTimedOut == false;
    }

    bool LoadBotRunner::launchDueBots( MonotonicNanoseconds now )
    {
        if ( _scenario._executor == LoadBotExecutor::PerUserIterations )
        {
            while ( _launchedCount < getBotCount() && kRunStart + computeLaunchOffset( _launchedCount ) <= now )
            {
                _listBot[static_cast<size_t>( _launchedCount )]->start();
                ++_launchedCount;
            }
            return _launchedCount == getBotCount();
        }
        const int64 dueCount = _arrivalSchedule.computeDueCount( now - kRunStart );
        while ( _arrivedCount < dueCount )
        {
            ++_arrivedCount;
            if ( _launchedCount < getBotCount() )
            {
                _listBot[static_cast<size_t>( _launchedCount )]->start();
                ++_launchedCount;
            }
            else
            {
                _metrics.recordDroppedArrival(); // 풀이 바닥났다 — 도착을 미루지 않는다(미루면 닫힌 모델이 된다)
            }
        }
        return _arrivedCount == _arrivalSchedule.getTotalCount();
    }

    LoadBot* LoadBotRunner::findBot( int32 botIndex ) const
    {
        if ( botIndex < 0 || botIndex >= getBotCount() )
            return nullptr;
        return _listBot[static_cast<size_t>( botIndex )].get();
    }

    StreamConnectionHandle LoadBotRunner::connectBot( int32 botIndex )
    {
        const StreamConnectionHandle handle = _endpoint.connect( _settings._serverAddress );
        if ( handle.isValid() )
            _mapConnectionToBot[handle.getPacked()] = botIndex;
        else
            _metrics.recordConnection( false );
        return handle;
    }

    void LoadBotRunner::closeBot( StreamConnectionHandle handle )
    {
        _endpoint.close( handle, StreamCloseMode::Graceful );
    }

    LoadBot* LoadBotRunner::findBotByConnection( StreamConnectionHandle handle ) const
    {
        const auto botIt = _mapConnectionToBot.find( handle.getPacked() );
        return botIt != _mapConnectionToBot.end() ? findBot( botIt->second ) : nullptr;
    }

    void LoadBotRunner::onEndpointOpened( StreamConnectionHandle handle, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ )
    {
        LoadBot* pBot = findBotByConnection( handle );
        if ( pBot == nullptr )
            return;
        _metrics.recordConnection( true );
        pBot->handleOpened( &_endpoint, &_requestClient, handle );
    }

    void LoadBotRunner::onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize )
    {
        if ( _requestClient.handleFrame( handle, type, pBody, bodySize ) )
            return;
        if ( type == StreamFrameType::Message && bodySize >= static_cast<int32>( sizeof( uint16 ) ) )
        {
            ByteReader header{ pBody, static_cast<size_t>( bodySize ) };
            _metrics.recordPush( header.readUint16() ); // 알림 머리 — 종류 u16(리틀 엔디언)
        }
        LoadBot* pBot = findBotByConnection( handle );
        if ( pBot != nullptr )
            pBot->handleFrame( type, pBody, bodySize );
    }

    void LoadBotRunner::onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        _requestClient.onConnectionClosed( handle ); // 날아가던 요청은 ConnectionLost
        LoadBot* pBot = findBotByConnection( handle );
        _mapConnectionToBot.erase( handle.getPacked() );
        if ( pBot == nullptr )
            return;
        if ( pBot->getConnection() == handle && pBot->isConnectionOpen() == false )
            _metrics.recordConnection( false ); // 열리지도 못했다
        else
            _metrics.recordDisconnect();
        if ( pBot->getConnection() == handle )
            pBot->handleClosed( reason );
    }
} // namespace sw
