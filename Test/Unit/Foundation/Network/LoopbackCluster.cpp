#include "pch.h"

#include "Unit/Foundation/Network/LoopbackCluster.h"

namespace sw::test
{
    LoopbackCluster::LoopbackCluster( uint32 seed )
        : _network{}
        , _emulations{}
        , _endpoints{}
        , _threads{}
        , _time{}
        , _seed{ seed }
    {
    }

    LoopbackCluster::~LoopbackCluster()
    {
        stopThreads();
    }

    optional<int32> LoopbackCluster::addEndpoint( uint16 port, const NetEndpointDesc& settings )
    {
        SW_ASSERT( _threads.empty() && "LoopbackCluster::addEndpoint called while endpoint threads run" );
        LoopbackTransport* pTransport = _network.createEndpoint( port );
        if ( pTransport == nullptr )
        {
            SW_LOG_ERROR_ID( "LoopbackCluster.PortTaken", "LoopbackCluster: port %# is taken", port );
            return nullopt;
        }
        const int32 endpointIndex = getEndpointCount();
        _emulations.emplace_back( pTransport, _seed + static_cast<uint32>( endpointIndex ) );
        _endpoints.emplace_back();
        if ( _endpoints.back().initialize( &_emulations.back(), settings ) == false )
        {
            _endpoints.pop_back(); // 틀린 송신 속도 계수 — initialize 가 알렸다
            _emulations.pop_back();
            return nullopt;
        }
        return endpointIndex;
    }

    bool LoopbackCluster::connectClients( int32 stepCount, float64 deltaTime )
    {
        if ( _endpoints.empty() || _endpoints.front().listen() == false )
            return false;
        const NetAddress serverAddress = _emulations.front().getLocalAddress();
        bool             bStarted      = true;
        for ( size_t index = 1; index < _endpoints.size(); ++index )
        {
            bStarted = _endpoints[index].connect( NetConnectDesc{ serverAddress } ) && bStarted;
        }
        for ( int32 index = 0; index < stepCount; ++index )
        {
            step( deltaTime );
        }
        return bStarted && isEveryLoopbackClientConnected();
    }

    void LoopbackCluster::enterWorld()
    {
        constexpr uint8 kGeneration = 1;
        getServer().setWorldGeneration( kGeneration );
        vector<int32> connections;
        getServer().collectConnected( connections );
        for ( const int32 connectionID : connections )
        {
            getServer().setInWorld( connectionID, true );
        }
        for ( int32 clientIndex = 0; clientIndex < getClientCount(); ++clientIndex )
        {
            getClient( clientIndex ).setWorldGeneration( kGeneration );
        }
    }

    bool LoopbackCluster::startThreads( const NetEndpointThreadDesc& settings )
    {
        SW_ASSERT( _threads.empty() && "LoopbackCluster::startThreads called twice" );
        bool bStarted = true;
        for ( NetEndpoint& endpoint : _endpoints )
        {
            _threads.emplace_back();
            bStarted = _threads.back().start( &endpoint, settings ) && bStarted;
        }
        return bStarted;
    }

    void LoopbackCluster::stopThreads()
    {
        for ( NetEndpointThread& thread : _threads )
        {
            thread.stop();
        }
        _threads.clear();
    }

    void LoopbackCluster::step( float64 deltaTime )
    {
        SW_ASSERT( _threads.empty() && "LoopbackCluster::step called while endpoint threads run" );
        _time += Duration::fromSeconds( deltaTime ); // 프레임 길이(실수 초)를 시계에 더한다
        // 흉내 줄을 먼저 모두 비운다 — 이 시각까지 닿을 패킷이 어느 엔드포인트가 받기 전에 배달된다.
        for ( NetEmulationTransport& emulation : _emulations )
        {
            emulation.update( _time );
        }
        for ( NetEndpoint& endpoint : _endpoints )
        {
            endpoint.update( _time );
        }
    }

    void LoopbackCluster::run( float64 seconds, float64 deltaTime )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) * deltaTime < seconds; ++frameIndex )
        {
            step( deltaTime );
        }
    }

    void LoopbackCluster::setConditions( const NetEmulationConditions& conditions )
    {
        for ( NetEmulationTransport& emulation : _emulations )
        {
            emulation.setDefaultConditions( conditions );
        }
    }

    NetEndpoint& LoopbackCluster::getEndpoint( int32 endpointIndex )
    {
        SW_ASSERT( 0 <= endpointIndex && endpointIndex < getEndpointCount() && "LoopbackCluster: no such endpoint" );
        return _endpoints[static_cast<size_t>( endpointIndex )];
    }

    NetEndpointThread& LoopbackCluster::getThread( int32 endpointIndex )
    {
        SW_ASSERT( 0 <= endpointIndex && endpointIndex < static_cast<int32>( _threads.size() ) && "LoopbackCluster: no such endpoint thread" );
        return _threads[static_cast<size_t>( endpointIndex )];
    }

    bool LoopbackCluster::isEveryLoopbackClientConnected() const
    {
        for ( size_t index = 1; index < _endpoints.size(); ++index )
        {
            if ( _endpoints[index].getConnectionState( 0 ) != NetConnectionState::Connected )
                return false;
        }
        return true;
    }
} // namespace sw::test
