#include "pch.h"

#include "Dev/Game/Network/NetSimulation/NetSimulationHarness.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/NetSendThrottleSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameDefinition.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        /** @brief 시드 하나에서 엔드포인트마다 다른 시드를 만듭니다(splitmix64 한 단계). */
        uint64 mixNetSimulationSeed( uint64 seed, uint64 salt )
        {
            uint64 value = seed + RandomMix::kGoldenRatio64 * ( salt + 1u );
            return RandomMix::mix64( value );
        }
    } // namespace
} // namespace sw

namespace sw
{
    NetSimulationTrafficCounter::NetSimulationTrafficCounter( INetTransport* pInner )
        : _pInner{ pInner }
        , _listDestination{}
        , _traffic{}
    {
    }

    bool NetSimulationTrafficCounter::send( const NetAddress& to, const uint8* pData, int32 size )
    {
        if ( _pInner == nullptr )
            return false;
        _traffic._sentBytes += static_cast<uint64>( MathUtil::max( 0, size ) );
        ++_traffic._sentPacketCount;
        Destination* pDestination = VectorUtil::findBy<&Destination::_to>( _listDestination, to );
        if ( pDestination == nullptr )
        {
            _listDestination.push_back( Destination{ to, 0 } );
            pDestination = &_listDestination.back();
        }
        pDestination->_sentBytes += static_cast<uint64>( MathUtil::max( 0, size ) );
        return _pInner->send( to, pData, size );
    }

    bool NetSimulationTrafficCounter::receive( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        if ( _pInner == nullptr || _pInner->receive( outFrom, outBuffer ) == false )
            return false;
        _traffic._receivedBytes += static_cast<uint64>( outBuffer.size() );
        ++_traffic._receivedPacketCount;
        return true;
    }

    NetAddress NetSimulationTrafficCounter::getLocalAddress() const
    {
        return _pInner != nullptr ? _pInner->getLocalAddress() : NetAddress{};
    }

    void NetSimulationTrafficCounter::update( MonotonicNanoseconds now )
    {
        if ( _pInner != nullptr )
            _pInner->update( now );
    }

    bool NetSimulationTrafficCounter::waitForReceive( Duration timeout )
    {
        return _pInner != nullptr ? _pInner->waitForReceive( timeout ) : INetTransport::waitForReceive( timeout );
    }

    void NetSimulationTrafficCounter::wake()
    {
        if ( _pInner != nullptr )
            _pInner->wake();
        else
            INetTransport::wake(); // 안쪽 전송이 없으면 기본 대기에서 잔다(`waitForReceive`)
    }

    void NetSimulationTrafficCounter::markHandshakeComplete( const NetAddress& remote )
    {
        if ( _pInner != nullptr )
            _pInner->markHandshakeComplete( remote );
    }

    uint64 NetSimulationTrafficCounter::getSentBytesTo( const NetAddress& to ) const
    {
        const Destination* pDestination = VectorUtil::findBy<&Destination::_to>( _listDestination, to );
        return pDestination != nullptr ? pDestination->_sentBytes : 0;
    }
} // namespace sw

namespace sw
{
    NetSimulationWorld::NetSimulationWorld( const SceneEngineSubsystems& services, NetPeerRole role, int32 worldIndex, INetTransport* pTransport, INetSimulationSceneSource* pSceneSource,
                                            Scene* pBorrowedScene )
        : _counter{ pTransport }
        , _host{}
        , _router{}
        , _pOwnedScene{ pBorrowedScene == nullptr ? make_unique<Scene>( role == NetPeerRole::Server ? "NetSimulationServer" : "NetSimulationClient", services ) : unique_ptr<Scene>{} }
        , _pSceneSource{ pBorrowedScene != nullptr ? pSceneSource : nullptr }
        , _pScene{ pBorrowedScene != nullptr ? pBorrowedScene : _pOwnedScene.get() }
        , _pSession{}
        , _listEvent{}
        , _worldIndex{ worldIndex }
        , _localTick{ 0 }
        , _role{ role }
        , _bInputFocus{ SW_FALSE }
    {
    }

    NetSimulationWorld::~NetSimulationWorld()
    {
        stop();
    }

    bool NetSimulationWorld::isConnected() const
    {
        return isServer() || _host.getConnectionState( 0 ) == NetConnectionState::Connected;
    }

    GameObjectManager& NetSimulationWorld::getObjectManager()
    {
        return *_pScene->getObjectManager();
    }

    bool NetSimulationWorld::instantiateMinigameMap( string_view minigame )
    {
        GamePack packConfig{};
        packConfig._packRoot = game::getSubsystem<const GameConfig>()._packRoot;
        MinigameDefinition definition{};
        if ( MinigameSubsystem::loadDefinitionFile( packConfig, minigame, definition ) == false )
            return false; // 이유는 읽기가 남겼다
        return instantiateScene( definition._map.get() );
    }

    bool NetSimulationWorld::instantiateScene( string_view scenePath )
    {
        SceneDocument document{};
        if ( document.load( AssetID{ scenePath } ) == false )
        {
            SW_LOG_ERROR_ID( "NetSimulationHarness.SceneNotLoaded", "넷 시뮬 월드 %#: 맵 '%#' 을 읽지 못했다 - 월드는 빈 채로 남는다", _worldIndex, scenePath );
            return false;
        }
        if ( _pScene->instantiate( document ) == false )
        {
            SW_LOG_ERROR_ID( "NetSimulationHarness.SceneNotInstantiated", "넷 시뮬 월드 %#: 맵 '%#' 을 풀지 못했다 - 월드는 덜 찬 채로 남는다", _worldIndex, scenePath );
            return false;
        }
        return true;
    }

    void NetSimulationWorld::start( INetSimulationGame* pGame )
    {
        // 이 월드의 넷 링크 — 게임 컴포넌트가 전역 세션이 아니라 자기 월드의 호스트 · 라우터를 보게 한다(세션 · 컴포넌트보다 먼저 올린다).
        NetLinkValue link;
        link._pPeers  = &_host;
        link._pRouter = &_router;
        link._role    = isServer() ? NetPeerRole::Server : NetPeerRole::Client;
        if ( getObjectManager().getSubsystem<SceneNetLinkSubsystem>().link( link, 0 ) == false )
            SW_LOG_ERROR_ID( "NetSimulationHarness.NetSimulationWorldCould", "Net sim world %# could not bind its net link", _worldIndex );
        if ( pGame != nullptr )
            _pSession = pGame->createSession( *this );
        getObjectManager().beginPlay();
    }

    void NetSimulationWorld::update( float32 deltaTime )
    {
        _listEvent.clear();
        vector<NetReceivedMessage> listDiscarded; // 받아 가면 라우터가 처리기 없는 메시지를 보류하지 않는다(같은 영역의 뒤 메시지가 막히지 않게)
        (void)_router.poll( _host, &listDiscarded, &_listEvent );
        if ( _pSession != nullptr )
        {
            for ( const NetEndpointEvent& event : _listEvent )
            {
                _pSession->onHostEvent( *this, event );
            }
            _pSession->onTickBegin( *this, deltaTime );
        }
        // 씬의 `tick` 이 아니라 매니저를 직접 틱한다. 씬은 오디오 리스너와 에미터를 프로세스에 하나뿐인 오디오 엔진에 넣으므로, 월드가 여럿이면 서로 덮어쓴다.
        getObjectManager().update( GameSeconds{ deltaTime } );
        if ( _pSession != nullptr )
            _pSession->onTickEnd( *this, deltaTime );
        ++_localTick;
    }

    void NetSimulationWorld::stop()
    {
        if ( _pScene == nullptr )
            return;
        if ( _pSession != nullptr )
            _pSession->onWorldStopping( *this );
        GameObjectManager& manager = getObjectManager();
        if ( manager.hasBegunPlay() )
        {
            manager.endPlay();
            manager.update( GameSeconds{} ); // 끝난 플레이의 물리 바디를 해제한다
        }
        _pSession.reset();
        manager.getSubsystem<SceneNetLinkSubsystem>().unlink();
        if ( _pSceneSource != nullptr )
            _pSceneSource->releaseScene( *_pScene );
        _pOwnedScene.reset();
        _pScene       = nullptr;
        _pSceneSource = nullptr;
    }
} // namespace sw

namespace sw
{
    NetSimulationHarness::NetSimulationHarness()
        : _settings{}
        , _services{}
        , _pNetwork{}
        , _listLink{}
        , _pServer{}
        , _listClient{}
        , _pGame{ nullptr }
        , _time{}
        , _tick{ 0 }
        , _nextWorldIndex{ 1 }
        , _bStepping{ SW_FALSE }
    {
    }

    NetSimulationHarness::~NetSimulationHarness()
    {
        shutdown();
    }

    bool NetSimulationHarness::initialize( const SceneEngineSubsystems& services, const NetSimulationDesc& settings, INetSimulationGame* pGame )
    {
        shutdown();
        if ( settings._tickInterval <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "NetSimulationHarness.NetSimulationHarnessTickIntervalMust", "NetSimulationHarness: tick interval must be positive (%# ns)", settings._tickInterval.toNanoseconds() );
            return false;
        }
        _settings = settings;
        NetSendThrottleSettings::applyEngineConfigTo( _settings._hostSettings ); // 게임 세션과 같은 송신 속도 조절(읽어 둔 엔진 설정, 플랫폼 · 품질 층 포함)
        _services       = services;
        _pGame          = pGame;
        _time           = MonotonicNanoseconds{};
        _tick           = 0;
        _nextWorldIndex = 1;
        _pNetwork       = make_unique<LoopbackNetwork>();
        Link* pLink     = createLink( 0 );
        if ( pLink == nullptr )
            return false;
        _pServer = createWorld( NetPeerRole::Server, 0, *pLink );
        if ( _pServer == nullptr )
        {
            shutdown();
            return false; // 씬을 빌리지 못했다 — createWorld 가 알렸다
        }
        if ( _pServer->_host.listen() == false )
        {
            SW_LOG_ERROR_ID( "NetSimulationHarness.NetSimulationHarnessServerHostFailed", "NetSimulationHarness: server host failed to listen" );
            shutdown();
            return false;
        }
        _pServer->start( _pGame );
        return true;
    }

    void NetSimulationHarness::shutdown()
    {
        SW_ASSERT( _bStepping == false && "NetSimulationHarness::shutdown called from inside step" );
        _listClient.clear();
        _pServer.reset();
        _listLink.clear();
        _pNetwork.reset();
        _pGame = nullptr;
    }

    NetSimulationHarness::Link* NetSimulationHarness::createLink( int32 worldIndex )
    {
        const uint32       portOffset = static_cast<uint32>( worldIndex );
        const uint16       port       = static_cast<uint16>( static_cast<uint32>( _settings._serverPort ) + portOffset );
        LoopbackTransport* pEndpoint  = _pNetwork->createEndpoint( port );
        if ( pEndpoint == nullptr )
        {
            SW_LOG_ERROR_ID( "NetSimulationHarness.NetSimulationHarnessPortTaken", "NetSimulationHarness: port %# is taken", port );
            return nullptr;
        }
        unique_ptr<Link> pLink = make_unique<Link>();
        pLink->_pEmulation     = make_unique<NetEmulationTransport>( pEndpoint, static_cast<uint32>( mixNetSimulationSeed( _settings._seed, portOffset ) ) );
        pLink->_address        = pEndpoint->getLocalAddress();
        pLink->_worldIndex     = worldIndex;
        _listLink.push_back( std::move( pLink ) );
        return _listLink.back().get();
    }

    NetSimulationHarness::Link* NetSimulationHarness::findLink( int32 worldIndex )
    {
        return VectorUtil::findBy<&Link::_worldIndex>( _listLink, worldIndex );
    }

    unique_ptr<NetSimulationWorld> NetSimulationHarness::createWorld( NetPeerRole role, int32 worldIndex, Link& link )
    {
        NetEndpointDesc hostSettings = _settings._hostSettings;
        hostSettings._saltSeed       = mixNetSimulationSeed( _settings._seed, 0x10000u + static_cast<uint64>( worldIndex ) ) | 1u;
        // 송신 간격이 틱의 배수일 때 틱 시각(틱 × 간격)의 반올림 오차로 한 틱 늦게 나갈 수 있다. 반 틱 앞당겨서 "k 틱마다 한 번" 이 정확히 지켜지게 한다.
        hostSettings._sendInterval = MathUtil::max( Duration::zero(), hostSettings._sendInterval - _settings._tickInterval / 2 );
        Scene* pBorrowedScene      = nullptr;
        if ( _settings._pSceneSource != nullptr )
        {
            pBorrowedScene = _settings._pSceneSource->acquireScene( role, worldIndex );
            if ( pBorrowedScene == nullptr )
            {
                SW_LOG_ERROR_ID( "NetSimulationHarness.NetSimulationHarnessSceneSourceGave", "NetSimulationHarness: the scene source gave no scene for world %#", worldIndex );
                return {};
            }
        }
        unique_ptr<NetSimulationWorld> pWorld = make_unique<NetSimulationWorld>( _services, role, worldIndex, link._pEmulation.get(), _settings._pSceneSource, pBorrowedScene );
        if ( pWorld->_host.initialize( &pWorld->_counter, hostSettings ) == false )
            return {}; // initialize 가 알렸다 — 빌린 씬은 월드 소멸(`stop`)이 돌려준다
        return pWorld;
    }

    expected<int32> NetSimulationHarness::addClient( const NetSimulationLinkConditions& conditions )
    {
        SW_ASSERT( _bStepping == false && "NetSimulationHarness::addClient called from inside step" );
        if ( _pServer == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "the harness has no server world (initialize first)" } );
        const int32 worldIndex = _nextWorldIndex;
        Link*       pLink      = createLink( worldIndex );
        if ( pLink == nullptr )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not create the client link" } );
        ++_nextWorldIndex;
        setLinkConditions( worldIndex, conditions );
        unique_ptr<NetSimulationWorld> pWorld = createWorld( NetPeerRole::Client, worldIndex, *pLink );
        if ( pWorld == nullptr )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not borrow a scene for the client world (see the log)" } ); // createWorld 가 알렸다
        if ( pWorld->_host.connect( NetConnectDesc{ _pServer->getAddress() } ) == false )
        {
            SW_LOG_ERROR_ID( "NetSimulationHarness.NetSimulationHarnessClientFailedStart", "NetSimulationHarness: client %# failed to start connecting", worldIndex );
            return unexpected( Error{ ErrorKind::ExternalFailure, "the client failed to start connecting" } );
        }
        pWorld->start( _pGame );
        _listClient.push_back( std::move( pWorld ) );
        return worldIndex;
    }

    void NetSimulationHarness::removeClient( int32 worldIndex )
    {
        SW_ASSERT( _bStepping == false && "NetSimulationHarness::removeClient called from inside step" );
        for ( size_t index = 0; index < _listClient.size(); ++index )
        {
            NetSimulationWorld& world = *_listClient[index];
            if ( world.getWorldIndex() != worldIndex )
                continue;
            // 끊김 알림을 흉내 큐에 넣는다. 엔드포인트(Link)는 남아 있으므로 이후 망 단계에서 마저 내보낸다.
            world._host.disconnectAll();
            world._host.update( _time );
            VectorUtil::removeAt( _listClient, static_cast<size_t>( index ) );
            return;
        }
    }

    void NetSimulationHarness::setLinkConditions( int32 worldIndex, const NetSimulationLinkConditions& conditions )
    {
        Link*      pClientLink   = findLink( worldIndex );
        Link*      pServerLink   = findLink( 0 );
        const bool bInvalidLinks = pClientLink == nullptr || pServerLink == nullptr || worldIndex == 0;
        if ( bInvalidLinks )
            return;
        pClientLink->_pEmulation->setDefaultConditions( conditions._upstream );
        pServerLink->_pEmulation->setConditions( pClientLink->_address, conditions._downstream );
    }

    bool NetSimulationHarness::setInputFocus( int32 worldIndex )
    {
        NetSimulationWorld* const pTarget = findWorld( worldIndex );
        if ( worldIndex != constant::invalid_index::kInt32 && pTarget == nullptr )
            return false;
        if ( _pServer != nullptr )
            _pServer->_bInputFocus = SW_FALSE;
        for ( unique_ptr<NetSimulationWorld>& pWorld : _listClient )
        {
            pWorld->_bInputFocus = SW_FALSE;
        }
        if ( pTarget != nullptr )
            pTarget->_bInputFocus = SW_TRUE;
        return true;
    }

    int32 NetSimulationHarness::getInputFocus() const
    {
        if ( _pServer != nullptr && _pServer->_bInputFocus )
            return 0;
        for ( const unique_ptr<NetSimulationWorld>& pWorld : _listClient )
        {
            if ( pWorld->_bInputFocus )
                return pWorld->getWorldIndex();
        }
        return constant::invalid_index::kInt32;
    }

    NetSimulationWorld* NetSimulationHarness::findClient( int32 worldIndex ) const
    {
        return VectorUtil::findBy<&NetSimulationWorld::getWorldIndex>( _listClient, worldIndex );
    }

    NetSimulationWorld* NetSimulationHarness::findWorld( int32 worldIndex ) const
    {
        if ( worldIndex == 0 )
            return _pServer.get();
        return worldIndex > 0 ? findClient( worldIndex ) : nullptr;
    }

    void NetSimulationHarness::collectClients( vector<NetSimulationWorld*>& outListWorld ) const
    {
        outListWorld.clear();
        for ( const unique_ptr<NetSimulationWorld>& pWorld : _listClient )
        {
            outListWorld.push_back( pWorld.get() );
        }
    }

    void NetSimulationHarness::collectWorldIndices( vector<int32>& outListWorldIndex ) const
    {
        outListWorldIndex.clear();
        outListWorldIndex.push_back( 0 );
        for ( const unique_ptr<NetSimulationWorld>& pWorld : _listClient )
        {
            outListWorldIndex.push_back( pWorld->getWorldIndex() );
        }
    }

    bool NetSimulationHarness::isEveryClientConnected() const
    {
        for ( const unique_ptr<NetSimulationWorld>& pWorld : _listClient )
        {
            if ( pWorld->isConnected() == false )
                return false;
        }
        return true;
    }

    void NetSimulationHarness::step()
    {
        if ( _pServer == nullptr )
            return;
        _bStepping = SW_TRUE;
        ++_tick;
        _time                   = MonotonicNanoseconds{} + _settings._tickInterval * static_cast<int64>( _tick ); // 틱 수에서 셈해 흘림이 쌓이지 않는다
        const float32 deltaTime = _settings._tickInterval.toSecondsFloat32();
        _pServer->update( deltaTime );
        for ( unique_ptr<NetSimulationWorld>& pWorld : _listClient )
        {
            pWorld->update( deltaTime );
        }
        updateNetwork();
        _bStepping = SW_FALSE;
    }

    void NetSimulationHarness::updateNetwork()
    {
        const auto updateEndpoints = [this]()
        {
            _pServer->_host.update( _time );
            for ( unique_ptr<NetSimulationWorld>& pWorld : _listClient )
            {
                pWorld->_host.update( _time );
            }
        };
        // 1) 송신: 이번 틱에 쌓인 메시지가 패킷이 되어 흉내 큐로 간다.
        updateEndpoints();
        // 2) 흉내 큐에서 전달 시각이 된 패킷을 망에 싣고 망이 배달한다. 떠난 클라이언트의 엔드포인트도 처리한다. 끊김 알림이 아직 큐에 있을 수 있기 때문이다.
        for ( unique_ptr<Link>& pLink : _listLink )
        {
            pLink->_pEmulation->update( _time );
        }
        _pNetwork->deliverInFlight();
        // 3) 수신: 같은 시각이므로 송신 간격에 막혀 다시 보내지는 않는다.
        updateEndpoints();
    }

    void NetSimulationHarness::stepTicks( uint32 tickCount )
    {
        for ( uint32 index = 0; index < tickCount; ++index )
        {
            step();
        }
    }

    optional<uint32> NetSimulationHarness::stepUntil( bool ( *pPredicate )( const NetSimulationHarness&, void* ), void* pContext, uint32 maxTicks )
    {
        SW_ASSERT( pPredicate != nullptr );
        for ( uint32 index = 0; index <= maxTicks; ++index )
        {
            if ( pPredicate( *this, pContext ) )
                return index;
            if ( index < maxTicks )
                step();
        }
        return nullopt;
    }
} // namespace sw
