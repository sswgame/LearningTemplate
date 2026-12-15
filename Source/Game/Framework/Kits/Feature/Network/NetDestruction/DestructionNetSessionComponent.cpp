#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetDestruction/DestructionNetSessionComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Destruction/Fracture/FractureComponent.h"
#include "Engine/Network/NetSessionSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Scene/SceneObjectHash.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"

#include <algorithm>

namespace sw
{
    DestructionNetSessionComponent::DestructionNetSessionComponent()
        : _session{}
        , _hashSubscription{}
    {
        setCanEverTick( true );
    }

    void DestructionNetSessionComponent::onNetSessionBegin( const NetLinkValue& link, GameObjectManager& manager, const SceneIterationKey& key )
    {
        DestructionReplicationDesc settings;
        settings._hashInterval       = _hashInterval;
        settings._interpolationDelay = _interpolationDelay;
        const NetPeerRole side       = link._role;
        _session.initialize( *link._pPeers, *link._pRouter, manager, side, settings, key );
        // 해시 이력(`-gv_stateHashHistory`)이 켜져 있으면 파괴 구조 해시를 `destruction` 줄로 같은 틱에 남긴다 — 씬 해시가 같아도 구조가 갈린 틱을 찾는다.
        StateHashHistorySubsystem* pHistory       = game::findSubsystem<StateHashHistorySubsystem>();
        const bool                 bRecordsHashes = pHistory != nullptr && pHistory->isRecording() && _session.isActive();
        if ( bRecordsHashes )
            _hashSubscription = pHistory->registerChannel( "destruction", &_session );
    }

    void DestructionNetSessionComponent::onEndPlay()
    {
        _hashSubscription.reset();
        _session.shutdown();
        Component::onEndPlay();
    }

    void DestructionNetSessionComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _session.isActive() == false )
            return;
        // 복제는 남의 파괴 컴포넌트를 쓴다 — 틱 뒤에 돈다.
        context.deferPostTickOnComponent( *this, []( DestructionNetSessionComponent& component, GameObjectManager& manager )
        {
            (void)manager;
            component.updateSession();
        } );
    }

    void DestructionNetSessionComponent::updateSession()
    {
        if ( _session.isActive() == false )
            return;
        _session.update();
        reportReplicaStats();
    }

    void DestructionNetSessionComponent::reportReplicaStats()
    {
        // 복제 표(프로파일러의 `replicas=`)는 전역 세션의 것이다 - 이 월드의 링크가 전역 세션의 창구일 때만 올린다(가상 서버 하니스의 월드는 올리지 않는다).
        NetSessionSubsystem* pNetSession = game::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession == nullptr )
            return;
        // 누적 셈을 틱마다 올린다(같은 이름은 덮는다). 서버는 보낸 양, 클라이언트는 받아 적용한 자세 · 사건 수가 갱신 수이다.
        const DestructionReplicationStats& stats       = _session.getStats();
        const uint64                       updateCount = stats._eventMessageCount + stats._poseMessageCount + stats._restPoseCount + stats._snapshotCount + stats._hashMessageCount;
        (void)pNetSession->setWorldReplicaStats( *this, "destruction", updateCount, stats._sentBytes ); // 다른 월드(하니스 · 에디터의 가상 서버)면 올리지 않는다
    }
} // namespace sw

namespace sw
{
    DestructionNetSession::DestructionNetSession()
        : _server{}
        , _client{}
        , _listEntry{}
        , _mapEntryIndex{}
        , _listRecord{}
        , _pManager{ nullptr }
        , _routerSubscription{}
        , _pWorldClock{ nullptr }
        , _serverTick{ 0 }
        , _seenSpawnedRevision{ 0 }
        , _side{ NetPeerRole::Server }
    {
    }

    DestructionNetSession::~DestructionNetSession()
    {
        shutdown();
    }

    void DestructionNetSession::initialize( INetPeers& host, NetMessageRouter& router, GameObjectManager& manager, NetPeerRole side,
                                            const DestructionReplicationDesc& settings, const SceneIterationKey& key )
    {
        shutdown();
        _side       = side;
        _serverTick = 0;
        _listEntry.clear();
        _mapEntryIndex.clear();
        _listRecord.clear();
        _pManager    = &manager;
        _pWorldClock = &router.getWorldClock();

        if ( side == NetPeerRole::Client )
        {
            // 피해를 내는 장치는 서버의 게임플레이다 — 클라이언트는 사건만 받는다.
            // 끄기가 등록을 바꿀 수 있어 먼저 모은다.
            vector<ExplosiveBarrelComponent*> listBarrel;
            for ( ExplosiveBarrelComponent* pBarrel : manager.getComponentRegistry().getAll<ExplosiveBarrelComponent>() )
            {
                listBarrel.push_back( pBarrel );
            }
            for ( ExplosiveBarrelComponent* pBarrel : listBarrel )
            {
                pBarrel->setActive( false );
            }
        }

        if ( side == NetPeerRole::Server )
            _server.initialize( &host, &manager, settings );
        else
            _client.initialize( &host, &manager, router.getWorldClock(), settings );
        NetObjectTableSubsystem& table = manager.getSubsystem<NetObjectTableSubsystem>();
        table.captureSceneObjects( key );
        _seenSpawnedRevision = table.getSpawnedRevision();
        registerNumberedObjects();
        INetMessageHandler* pHandler = side == NetPeerRole::Server ? static_cast<INetMessageHandler*>( &_server ) : static_cast<INetMessageHandler*>( &_client );
        _routerSubscription          = router.registerHandler( pHandler ); // 앞의 `shutdown` 이 이전 등록을 풀었다 — 다시 시작해도 겹치지 않는다
        SW_LOG_INFO_ID( "DestructionNetSession.DestructionNetSessionStarted", "Destruction net session started as %# with %# objects", side == NetPeerRole::Server ? "server" : "client", static_cast<uint32>( _listEntry.size() ) );
    }

    void DestructionNetSession::registerNumberedObjects()
    {
        vector<GameObject*> listObject;
        _pManager->getSubsystem<NetObjectTableSubsystem>().collectObjects( listObject );
        const NetObjectTableSubsystem& table = _pManager->getSubsystem<NetObjectTableSubsystem>();
        // 등록된 번호는 멤버 색인(`_mapEntryIndex`)으로 가린다 — 오브젝트마다 항목 목록을 훑지 않는다. 항목 순서는 오브젝트를 만나는 순서 그대로다.
        _mapEntryIndex.reserve( _listEntry.size() + listObject.size() );
        for ( GameObject* pObject : listObject )
        {
            FractureComponent* pFracture = pObject->getComponent<FractureComponent>();
            if ( pFracture == nullptr )
                continue;
            const NetObjectID netID       = table.findID( *pObject );
            const bool        bRegistered = ContainerUtil::contains( _mapEntryIndex, netID );
            if ( netID == 0 || bRegistered )
                continue;
            _mapEntryIndex.emplace( netID, static_cast<uint32>( _listEntry.size() ) );
            Entry entry{};
            entry._fracture = TComponentHandle<FractureComponent>{ pFracture };
            entry._name     = string{ pObject->getName().c_str() };
            entry._netID    = netID;
            _listEntry.push_back( entry );
            if ( _side == NetPeerRole::Server )
                _server.registerObject( netID, *pFracture );
            else
                _client.registerObject( netID, *pFracture );
        }
    }

    void DestructionNetSession::collectObjectIDs( vector<NetObjectID>& outListNetID ) const
    {
        outListNetID.clear();
        for ( const Entry& entry : _listEntry )
        {
            outListNetID.push_back( entry._netID );
        }
    }

    void DestructionNetSession::shutdown()
    {
        if ( _routerSubscription.isActive() == false )
            return;
        _routerSubscription.reset();
        if ( _side == NetPeerRole::Client )
        {
            [[maybe_unused]] const DestructionReplicationStats& stats = _client.getStats();
            SW_LOG_INFO_ID( "DestructionNetSession.ClientHashChecksMatched", "[DestructionNetSession] client hash checks matched %# mismatched %# snapshots applied %#", stats._hashMatchCount, stats._hashMismatchCount,
                            stats._snapshotAppliedCount );
        }
    }

    void DestructionNetSession::update()
    {
        if ( _routerSubscription.isActive() == false )
            return;
        // 플레이 중에 번호를 받은 파괴 오브젝트(서버의 registerSpawned · 클라이언트의 registerSpawnedWithID)를 등록한다.
        const uint32 spawnedRevision = _pManager->getSubsystem<NetObjectTableSubsystem>().getSpawnedRevision();
        if ( spawnedRevision != _seenSpawnedRevision )
        {
            _seenSpawnedRevision = spawnedRevision;
            registerNumberedObjects();
        }
        if ( _side == NetPeerRole::Server )
        {
            _serverTick = _pWorldClock->getWholeTick();
            _server.update( _serverTick );
        }
        else
        {
            _client.update();
        }
        // 해시 로그는 교차 플랫폼 비교 도구의 몫이다 — 검사가 꺼진 구성(Shipping)은 오브젝트마다 해시를 계산하지 않는다.
        if constexpr ( build::kDoChecks )
            recordChangedHashes();
    }

    const DestructionReplicationStats& DestructionNetSession::getStats() const
    {
        return _side == NetPeerRole::Server ? _server.getStats() : _client.getStats();
    }

    uint64 DestructionNetSession::computeStateHash() const
    {
        // 등록 순서가 아니라 번호 순으로 접는다 — 서버와 클라이언트가 번호를 받는 순서가 달라도 같은 값이다.
        vector<DestructionHashRecord> listEntryHash;
        listEntryHash.reserve( _listEntry.size() );
        for ( const Entry& entry : _listEntry )
        {
            const FractureComponent* const pFracture = _pManager->resolveComponent( entry._fracture );
            if ( pFracture == nullptr )
                continue; // 지워진 오브젝트 — 두 쪽 모두 같은 지움을 복제받으므로 빼도 같은 값이다
            listEntryHash.push_back( DestructionHashRecord{ pFracture->getState().computeStateHash(), entry._netID, 0 } );
        }
        VectorUtil::sort( listEntryHash, []( const DestructionHashRecord& left, const DestructionHashRecord& right )
        { return left._netID < right._netID; } );
        Hasher builder;
        for ( const DestructionHashRecord& record : listEntryHash )
        {
            builder.add( record._netID );
            builder.add( record._hash );
        }
        return builder.finish();
    }

    bool DestructionNetSession::sampleStateHash( uint64 hostTick, StateHashSample& outSample ) const
    {
        if ( isActive() == false )
            return false;
        outSample = StateHashSample{ hostTick, computeStateHash() };
        return true;
    }

    string_view DestructionNetSession::findObjectName( NetObjectID netID ) const
    {
        const auto it = _mapEntryIndex.find( netID );
        return it != _mapEntryIndex.end() ? string_view{ _listEntry[it->second]._name } : string_view{};
    }

    string DestructionNetSession::formatHashLine( NetPeerRole side, const DestructionHashRecord& record, string_view objectName )
    {
        constexpr int32                          kHashHexDigits = static_cast<int32>( sizeof( record._hash ) * 2 ); ///< 64 비트 해시의 16 진수 자리 수
        StringBuilder<constant::buffer::kMax256> text;
        string                                   escapedName;
        StringUtil::appendJSONEscaped( escapedName, objectName );
        text.appendFormat( "{\"side\":\"%#\",\"id\":%#,\"events\":%#,\"hash\":\"%#\",\"name\":\"%#\"}", side == NetPeerRole::Server ? "server" : "client", record._netID, record._eventCount,
                           Fmt( record._hash, Format( kHashHexDigits, Format::Padding::Zero ).hex() ), escapedName );
        return string( text.c_str(), text.size() );
    }

    void DestructionNetSession::recordChangedHashes()
    {
        for ( Entry& entry : _listEntry )
        {
            const FractureComponent* const pFracture = _pManager->resolveComponent( entry._fracture );
            if ( pFracture == nullptr )
                continue;
            const DestructionState& state      = pFracture->getState();
            const uint32            eventCount = state.getEventCount();
            if ( eventCount == entry._loggedCount )
                continue;
            entry._loggedCount = eventCount;
            const DestructionHashRecord record{ state.computeStateHash(), entry._netID, eventCount };
            if ( _listRecord.size() >= kMaxHashRecordCount )
                _listRecord.erase( _listRecord.begin(), _listRecord.begin() + static_cast<std::ptrdiff_t>( kMaxHashRecordCount / 2 ) );
            _listRecord.push_back( record );
            SW_LOG_INFO_ID( "DestructionNetSession.HashLine", "%#", formatHashLine( _side, record, entry._name ).c_str() );
        }
    }
} // namespace sw
