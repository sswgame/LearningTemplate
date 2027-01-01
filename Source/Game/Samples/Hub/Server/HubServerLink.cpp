#include "pch.h"

#include "Game/Samples/Hub/Server/HubServerLink.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Deadline.h"

#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /**
         * @brief MMO 복제에 올리는 아바타 자리의 간격(m)입니다. 여기의 자리는 관심 영역 중심 · 보이는 목록에만 쓴다 — 걷는 동안 틱마다 다시 올리지 않게 굵게 자른다.
         *        보이는 움직임은 폰 복제(`HubPawnReplicationComponent`)가 틱마다 싣는다.
         */
        constexpr float32  kAvatarInterestStep = 1.0f;
        constexpr uint32   kLootSeedSalt       = 0x4C6F6F74u;                ///< 전리품 난수를 같은 씨앗의 다른 난수와 가른다
        constexpr Duration kReplacedFlush      = Duration::fromSeconds( 2 ); ///< 같은 계정이 다시 붙어 닫는 앞 연결에 남은 신뢰 메시지(행동 결과)를 비울 시간

        AbsolutePosition makeInterestPosition( const float3& position )
        {
            return AbsolutePosition{
                float3{ MathUtil::floor( position._x / kAvatarInterestStep ) * kAvatarInterestStep, position._y,
                       MathUtil::floor( position._z / kAvatarInterestStep ) * kAvatarInterestStep }
            };
        }
    } // namespace

    // ------------------------------------------------------------------------------
    // HubServerLink
    // ------------------------------------------------------------------------------
    HubServerLink::HubServerLink()
        : _world{}
        , _profiles{}
        , _netEvents{ *this }
        , _bagEvents{ *this }
        , _remoteCalls{}
        , _grid{}
        , _replicator{}
        , _mapAgent{}
        , _mapPendingAccount{}
        , _listLoadScratch{}
        , _listStateScratch{}
        , _bagWriter{}
        , _bagQueue{}
        , _groundItems{}
        , _pLoot{}
        , _lootRandom{ DeterministicRandom32::deriveSeed( static_cast<uint32>( SecureRandom::nextUint64() ), kLootSeedSalt ) }
        , _loadedGround{}
        , _mapPublished{}
        , _listSubscription{}
        , _stats{}
        , _beforeWithdraw{}
        , _sessionKick{}
        , _minSessionKickVote{ 0 }
        , _maxSessionKickBan{ 0 }
        , _pPeers{ nullptr }
        , _pRouter{ nullptr }
        , _autosaveTimer{}
        , _bGroundReady{ SW_FALSE }
        , _bGroundLoadDue{ SW_FALSE }
    {
    }

    HubServerLink::~HubServerLink()
    {
        shutdown();
    }

    bool HubServerLink::initialize( INetPeers& peers, NetMessageRouter& router, const HubRules& rules, const StreamingCellGridDef& gridDef, HubServiceStoreSource storeSource, GameObjectManager& manager )
    {
        if ( storeSource.isBound() == false || _world.initialize( rules ) == false )
            return false;
        if ( loadLoot() == false )
            return false;
        if ( StreamingCellGrid::tryCreate( gridDef, _grid ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.InterestGridInvalid", "[Hub] the interest grid (cell %# m, loading radius %# m) cannot be built", gridDef._cellSize, gridDef._loadingRadius );
            return false;
        }
        if ( _replicator.initialize( &peers, MMOReplicatorDesc{}, _grid ) == false )
            return false;
        _mapPublished.clear(); // 복제기를 새로 세웠다 — 모두 다시 올린다
        if ( _remoteCalls.initialize( &peers, router, RemoteCallServer::Desc{ rules._remoteCallBurstCount, rules._remoteCallRefill, rules._listRemoteCallRate } ) == false )
            return false;
        _listSubscription.push_back( router.registerHandler( &_remoteCalls ) );
        _listSubscription.push_back( router.registerHandler( &_replicator ) );
        _listSubscription.push_back( router.registerHandler( &_netEvents ) );
        _listSubscription.push_back( router.registerHandler( &_bagEvents ) );
        for ( const Subscription& subscription : _listSubscription )
        {
            if ( subscription.isActive() )
                continue;
            SW_LOG_ERROR_ID( "Hub.ServerRouterTaken", "[Hub] a message range of the hub server is already handled - the server link does not start" );
            _listSubscription.clear();
            return false;
        }
        if ( _sessionKick.open( peers, router, _minSessionKickVote, _maxSessionKickBan ) == false )
            return false;
        _profiles.linkStoreSource( std::move( storeSource ) );
        _groundItems.linkScene( manager );
        reloadGround();
        _pPeers  = &peers;
        _pRouter = &router;
        _autosaveTimer.start( rules._autosave );
        // 핫 리로드로 다시 선 링크는 이미 붙은 연결의 열림 사건을 받지 못한다(`NetSessionSubsystem` 경고) — 붙어 있는 연결을 들인다.
        vector<int32> listConnection;
        peers.collectConnected( listConnection );
        for ( const int32 connectionID : listConnection )
        {
            onConnectionOpened( connectionID );
        }
        SW_LOG_INFO_ID( "Hub.ServerStarted", "[Hub] hub server started - %# creatures and herbs", static_cast<uint32>( _world.getPlacements().size() ) );
        return true;
    }

    void HubServerLink::shutdown()
    {
        if ( _pPeers == nullptr )
            return;
        _beforeWithdraw.reset();
        // 모듈 리로드는 저장소보다 링크를 먼저 내린다. 합쳐 둔 쓰기까지 저장소에 닿게 기다린다. 저장소가 먼저 내려갔으면(서버 종료) 이미 맡겨 바뀐 것이 없다.
        flushProfiles();
        for ( const auto& entry : _mapAgent )
        {
            _world.removeAvatar( entry.second._pAgent->_avatarID );
        }
        _mapAgent.clear();
        _mapPendingAccount.clear();
        _bagQueue.clear();
        _listSubscription.clear();
        _sessionKick.close();
        // 맡긴 쓰기는 저장소가 끝내고 그 일이 결과를 로그로 남긴다 — 저장소는 온라인 조립의 것이라 여기서 닫지 않는다.
        _profiles.linkStoreSource( HubServiceStoreSource{} );
        _pPeers  = nullptr;
        _pRouter = nullptr;
    }

    void HubServerLink::pollProfiles()
    {
        _listLoadScratch.clear();
        _profiles.poll( _listLoadScratch );
        for ( const HubProfileLoad& load : _listLoadScratch )
        {
            completeAdmission( load );
        }
        HubGroundUpdate ground = _profiles.takeGroundUpdate();
        if ( ground._loadedRecord.has_value() )
            _loadedGround = std::move( ground._loadedRecord );
        if ( ground._bLost == SW_FALSE )
            return;
        // 저장소의 바닥 · 진행이 정본이다. 바닥은 다시 읽어 세우고, 버리거나 주운 사람은 다시 접속해 저장된 가방을 읽는다
        reloadGround();
        for ( const uint64 accountID : ground._listFailedAccount )
        {
            const int32 connectionID = findConnection( accountID );
            if ( connectionID >= 0 )
                disconnectPlayer( connectionID, NetLinger::none() );
        }
    }

    void HubServerLink::reloadGround()
    {
        _bGroundReady   = SW_FALSE;
        _bGroundLoadDue = SW_TRUE;
        _loadedGround.reset();
        _groundItems.removeAll();
    }

    bool HubServerLink::loadLoot()
    {
        const HubRules& rules = _world.getRules();
        _pLoot.reset();
        for ( const HubPlacement& placement : rules._listPlacement )
        {
            if ( placement._lootTable.empty() )
                continue;
            if ( _pLoot == nullptr )
                _pLoot = rules._loot.load();
            const bool bTable = _pLoot != nullptr && _pLoot->find( placement._lootTable ) != nullptr;
            if ( bTable && rules._lootPrefab.empty() == false )
                continue;
            SW_LOG_ERROR_ID( "Hub.LootMissing", "[Hub] 전리품 표 '%#' 가 카탈로그 '%#' 에 없거나 바닥에 놓을 프리팹(_lootPrefab)이 없다", placement._lootTable.c_str(), rules._loot.path().c_str() );
            return false;
        }
        return true;
    }

    CharacterEquipmentComponent* HubServerLink::findBag( uint32 avatarID ) const
    {
        for ( const auto& entry : _mapAgent )
        {
            CharacterEquipmentComponent* const pBag = entry.second._bag._equipment.get();
            if ( entry.second._pAgent->_avatarID == avatarID && pBag != nullptr )
                return pBag->isStarted() ? pBag : nullptr;
        }
        return nullptr;
    }

    void HubServerLink::giveLoot()
    {
        const string& prefabPath = _world.getRules()._lootPrefab.path();
        for ( const HubHarvest& harvest : _world.takeHarvests() )
        {
            // 전리품 줄의 조건은 서버가 가진 거둔 사람의 상태로 본다. 그 사람이 나갔으면 빈 문맥이라 조건 줄은 모두 닫힌다.
            CharacterEquipmentComponent* const pHarvester = findBag( harvest._avatarID );
            GameplayContext                    context;
            if ( pHarvester != nullptr )
                PlayerConditions::fill( pHarvester->getOwner(), pHarvester->getOwner().getManager(), context );
            ItemStackList items;
            if ( harvest._def._lootTable.empty() || _pLoot->roll( harvest._def._lootTable, &context, _lootRandom, items ) == false )
                continue;
            CharacterEquipmentComponent* const pBag = harvest._def._type == HubPlacementType::Herb ? pHarvester : nullptr;
            for ( const ItemStack& stack : items.getItems() )
            {
                if ( pBag == nullptr || pBag->receiveItem( stack._item.key(), stack._count ) != ItemGrantResult::Granted )
                    _groundItems.drop( prefabPath, stack, AbsolutePosition{ harvest._def._position } );
            }
        }
    }

    void HubServerLink::updateGroundItems()
    {
        if ( _loadedGround.has_value() )
        {
            _groundItems.spawnAll( *_loadedGround );
            _loadedGround.reset();
            _bGroundReady = SW_TRUE;
        }
        if ( _bGroundReady == SW_FALSE )
            return;
        giveLoot(); // 바닥이 선 뒤에 준다. 그 전에 놓으면 저장된 바닥을 세울 때 거두어진다
        _groundItems.removeExpired( DeterministicRunUtil::nowUnixMilliseconds(), _world.getRules()._groundItemLifetime, _world.getRules()._groundItemCapacity );
    }

    void HubServerLink::flushProfiles()
    {
        if ( _pPeers == nullptr )
            return;
        saveAll();
        const Deadline deadline = Deadline::after( ClockReference::realTime(), ServiceStore::kStopDrain );
        while ( _profiles.getPendingCount() > 0 && deadline.isExpired() == false )
        {
            if ( _profiles.waitCompletions( deadline ) == false )
                break;
            pollProfiles(); // 쓰는 중에 들어온 바이트(쓰기 합치기)를 이어 맡긴다
        }
        if ( _profiles.getPendingCount() > 0 )
            SW_LOG_ERROR_ID( "Hub.ProfileFlushTimedOut", "[Hub] %# profile job(s) did not finish before the store stopped - the last progress may be lost", _profiles.getPendingCount() );
    }

    void HubServerLink::update( float32 deltaSeconds )
    {
        if ( _pPeers == nullptr )
            return;
        _world.update( deltaSeconds );
        pollProfiles();
        if ( _bGroundLoadDue == SW_TRUE && _profiles.requestGroundLoad() )
            _bGroundLoadDue = SW_FALSE;
        for ( const auto& entry : _mapAgent )
        {
            if ( _world.consumeDirtyFlag( entry.second._pAgent->_avatarID ) )
                sendProgress( *entry.second._pAgent );
        }
        syncBags();
        vector<int32> listUnreadable; // 끊기는 `_mapAgent` 을 바꾼다 — 다 돈 뒤에 한다
        for ( const auto& entry : _mapAgent )
        {
            if ( entry.second._bag._bUnreadable == SW_TRUE )
                listUnreadable.push_back( entry.first );
        }
        for ( const int32 connectionID : listUnreadable )
        {
            disconnectPlayer( connectionID, NetLinger::none() );
        }
        if ( _autosaveTimer.updateRepeat( GameSeconds{ deltaSeconds }, _world.getRules()._autosave, true ) )
        {
            saveAll();
            if ( _bGroundReady == SW_FALSE && _loadedGround.has_value() == false )
                _bGroundLoadDue = SW_TRUE; // 읽지 못한 바닥을 다시 읽는다
        }
        publishNetObjects();
        _replicator.update( deltaSeconds );
    }

    void HubServerLink::collectAvatars( vector<HubAvatarSession>& outListSession ) const
    {
        outListSession.clear();
        for ( const auto& entry : _mapAgent )
        {
            const HubSimulation::Avatar* pAvatar = _world.findAvatar( entry.second._pAgent->_avatarID );
            if ( pAvatar != nullptr )
                outListSession.push_back( HubAvatarSession{ AbsolutePosition{ pAvatar->_profile._position }, pAvatar->_avatarID, entry.first } );
        }
        VectorUtil::sort( outListSession, Ascending<&HubAvatarSession::_avatarID>{} );
    }

    Subscription HubServerLink::registerEquipment( uint32 avatarID, int32 connectionID, CharacterEquipmentComponent& equipment )
    {
        const auto iter = _mapAgent.find( connectionID );
        if ( iter == _mapAgent.end() || iter->second._pAgent->_avatarID != avatarID )
        {
            SW_LOG_ERROR_ID( "Hub.BagWithoutPlayer", "[Hub] 연결 %# 은 아바타 %# 로 들인 접속이 아니다 - 가방을 올리지 않는다", connectionID, avatarID );
            return Subscription{};
        }
        Subscription target = _remoteCalls.registerTarget( avatarID, *CharacterEquipmentComponent::StaticType(), &equipment, connectionID );
        if ( target.isActive() == false )
            return target;
        AdmittedPlayer& player = iter->second;
        syncBag( connectionID, player ); // 폰을 다시 세웠으면 앞 폰의 마지막 가방을 먼저 적는다. 읽지 못한 가방은 새 폰에서 다시 판정한다
        player._bag            = PlayerBag{};
        player._bag._equipment = WeakRef<CharacterEquipmentComponent>{ equipment };
        vector<uint8> bagBytes = _world.findAvatar( avatarID )->_profile._bag; // 들인 접속에는 아바타가 있다
        if ( bagBytes.empty() == false )
            equipment.getDeferredStateRestore().receive( equipment, std::move( bagBytes ) );
        return target;
    }

    void HubServerLink::syncBag( int32 connectionID, AdmittedPlayer& player )
    {
        PlayerBag&                         bag        = player._bag;
        CharacterEquipmentComponent* const pEquipment = bag._equipment.get();
        const HubSimulation::Avatar* const pAvatar    = _world.findAvatar( player._pAgent->_avatarID );
        const bool                         bStarted   = pEquipment != nullptr && pEquipment->isStarted();
        if ( bStarted == false || pAvatar == nullptr )
            return;
        const bool bFirst    = bag._bOpened == SW_FALSE;
        const bool bRestored = pAvatar->_profile._bag.empty() || pEquipment->getDeferredStateRestore().isFreshGame() == false;
        if ( bFirst && bRestored == false )
        {
            SW_LOG_ERROR_ID( "Hub.BagUnreadable", "[Hub] 계정 %# 의 저장된 가방(%# 바이트)을 읽지 못했다 - 빈 가방으로 덮지 않고 접속을 끊는다", pAvatar->_accountID,
                             static_cast<uint32>( pAvatar->_profile._bag.size() ) );
            bag._equipment.reset();
            bag._bUnreadable = SW_TRUE;
            return;
        }
        const InventoryCommandReport& report            = pEquipment->getLastReport();
        const uint32                  bagRevision       = pEquipment->requireBag().getRevision();
        const uint32                  equipmentRevision = pEquipment->requireEquipment().getRevision();
        const bool                    bItemsChanged     = bFirst || bagRevision != bag._bagRevision || equipmentRevision != bag._equipmentRevision;
        // 실패한 강화는 아이템을 바꾸지 않아도 난수를 굴린다 — 명령마다 적어야 다시 접속해 같은 굴림을 되풀이하지 못한다.
        if ( bItemsChanged || report._count != bag._savedReportCount )
        {
            vector<uint8> bagBytes;
            const int32   maxBagBytes = _profiles.getMaxBagBytes();
            if ( StateIO::writeBytes( *pEquipment, bagBytes ) && bagBytes.size() <= static_cast<size_t>( maxBagBytes ) )
                _world.setAvatarBag( pAvatar->_avatarID, std::move( bagBytes ) );
            else
                SW_LOG_ERROR_ID( "Hub.BagNotSaved", "[Hub] 계정 %# 의 가방이 저장 상한 %# 바이트를 넘는다 - 앞서 적은 가방이 남는다", pAvatar->_accountID, maxBagBytes );
        }
        if ( bFirst )
            bag._sentReportCount = report._count;
        if ( bItemsChanged )
            bag._bStatePending = SW_TRUE;
        if ( bItemsChanged && bFirst == false )
            player._bBagChanged = SW_TRUE;
        bag._bOpened           = SW_TRUE;
        bag._bagRevision       = bagRevision;
        bag._equipmentRevision = equipmentRevision;
        bag._savedReportCount  = report._count;

        const bool bNothingToSend = bag._bStatePending == SW_FALSE && report._count == bag._sentReportCount;
        if ( bNothingToSend || _pPeers->isInWorld( connectionID ) == false )
            return; // 월드에 들어오면 `markBagPending` 가 처음부터 보내게 한다
        if ( _bagQueue.isPending( connectionID ) )
            return; // 앞 소식이 다 나간 뒤에 그때의 가방과 결과를 보낸다 — 줄 선 소식을 바꿔치우면 그 안의 명령 결과를 잃는다
        HubBagBody body;
        if ( bag._bStatePending == SW_TRUE )
        {
            const bool bWritten = pEquipment->writeOwnerState( body._state ) && body._state.size() <= static_cast<size_t>( HubProfile::kMaxBagBytes );
            if ( bWritten == false )
                body._state.clear(); // 위에서 오류를 남겼다. 결과만 보낸다
        }
        if ( report._count != bag._sentReportCount )
            body._report = report;
        BitWriter writer;
        if ( LayoutSerializer::write( body, writer ) && _bagQueue.tryPush( connectionID, 0, sw::make_shared<const vector<uint8>>( writer.releaseBytes() ) ) )
        {
            bag._bStatePending   = SW_FALSE;
            bag._sentReportCount = report._count;
        }
    }

    void HubServerLink::flushBagQueue()
    {
        _bagQueue.flush( [this]( int32 connectionID, uint64 /*key*/, NetStatePiece&& piece )
        {
            return _pPeers->isInWorld( connectionID ) && _bagWriter.writeMessage<HubNetMessage::Table, HubBagUpdateMessage>( piece ) &&
                   _bagWriter.send( *_pPeers, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) > 0;
        } );
    }

    void HubServerLink::syncBags()
    {
        for ( auto& entry : _mapAgent )
        {
            syncBag( entry.first, entry.second );
        }
        flushBagQueue();
        if ( _bGroundReady == SW_FALSE )
            return; // 읽는 사이 놓인 것은 바닥이 선 뒤 첫 맞춤이 싣는다
        const UnixMilliseconds     now            = DeterministicRunUtil::nowUnixMilliseconds();
        const bool                 bGroundChanged = _groundItems.collectChanges( now );
        vector<HubExchangeProfile> listProfile;
        // 이번에 놓인 것까지 수를 맞춘 뒤 적는다. 넘겨 적은 바닥 레코드(`MaxCount`)는 다시 읽을 때 통째로 거절된다
        _groundItems.removeExpired( now, _world.getRules()._groundItemLifetime, _world.getRules()._groundItemCapacity );
        for ( auto& entry : _mapAgent )
        {
            const HubSimulation::Avatar* const pAvatar = _world.findAvatar( entry.second._pAgent->_avatarID );
            const bool                         bJoins  = bGroundChanged && entry.second._bBagChanged == SW_TRUE;
            entry.second._bBagChanged                  = SW_FALSE;
            if ( bJoins && pAvatar != nullptr )
                listProfile.push_back( HubExchangeProfile{ pAvatar->_profile, pAvatar->_accountID } );
        }
        if ( bGroundChanged )
            _profiles.requestExchange( _groundItems.makeRecord(), listProfile );
    }

    int32 HubServerLink::findConnection( uint64 accountID ) const
    {
        for ( const auto& entry : _mapAgent )
        {
            const HubSimulation::Avatar* const pAvatar = _world.findAvatar( entry.second._pAgent->_avatarID );
            if ( pAvatar != nullptr && pAvatar->_accountID == accountID )
                return entry.first;
        }
        return constant::InvalidIndex::kInt32;
    }

    void HubServerLink::disconnectPlayer( int32 connectionID, NetLinger linger )
    {
        releaseAgent( connectionID );
        _sessionKick.leave( connectionID );
        _pPeers->disconnect( connectionID, linger );
    }

    void HubServerLink::markBagPending( int32 connectionID )
    {
        const auto iter = _mapAgent.find( connectionID );
        _bagQueue.remove( connectionID ); // 앞 월드에서 보내던 조각은 이어지지 않는다
        if ( iter != _mapAgent.end() )
            iter->second._bag._bStatePending = SW_TRUE;
    }

    void HubServerLink::acceptConnection( int32 connectionID, uint64 accountID )
    {
        // 이미 들였거나 읽는 중인 연결은 다시 들이지 않는다(열림 사건과 핫 리로드의 `collectConnected` 가 겹칠 수 있다).
        const bool bKnownConnection = ContainerUtil::contains( _mapAgent, connectionID ) || ContainerUtil::contains( _mapPendingAccount, connectionID );
        if ( _pPeers == nullptr || bKnownConnection )
            return;
        // 앞서 거절해 끊는 중인 연결의 늦은 열림 사건도 들이지 않는다 — 다시 들이면 같은 연결을 두 번 거절한다.
        if ( _pPeers->getConnectionState( connectionID ) != NetConnectionState::Connected )
            return;
        if ( accountID == 0 )
        {
            ++_stats._refusedCount;
            // 허브 서버는 티켓을 요구하는 세션에서만 선다(`HubSimulationComponent`) — 여기까지 온 주체 없는 연결은 인증기가 걸렀어야 할 것이라 끊는다(심층 방어).
            SW_LOG_WARNING_ID( "Hub.NoAccount", "[Hub] connection %# has no account - the hub needs a game connect ticket (server config _bGameConnectTicket); disconnecting it", connectionID );
            _pPeers->disconnect( connectionID, NetLinger::none() );
            return;
        }
        // 이 세션에서 내보낸 계정은 다시 들이지 않는다. 앞 연결을 빼기 전에 들여야 방이 잠깐 비어 차단이 지워지지 않는다.
        if ( _sessionKick.accept( connectionID, accountID ) == false )
        {
            ++_stats._refusedCount;
            return;
        }
        // 같은 계정이 이미 들어와 있거나 읽는 중이면 앞 연결을 저장하고 끊는다 — 저장이 읽기보다 먼저 맡겨지므로 새 연결은 그 진행을 읽는다.
        int32 previousConnectionID = findPendingConnection( accountID );
        if ( previousConnectionID < 0 )
            previousConnectionID = findConnection( accountID );
        if ( previousConnectionID >= 0 && previousConnectionID != connectionID )
        {
            ++_stats._replacedCount;
            SW_LOG_INFO_ID( "Hub.SessionReplaced", "[Hub] account %# connected again on %# - the session on %# is saved and closed", accountID, connectionID, previousConnectionID );
            _mapPendingAccount.erase( previousConnectionID );
            disconnectPlayer( previousConnectionID, NetLinger::waitUpTo( kReplacedFlush ) );
        }
        _mapPendingAccount[connectionID] = accountID;
        _profiles.requestLoad( accountID );
    }

    uint32 HubServerLink::computeAttackReadyTick( uint32 avatarID ) const
    {
        // 대기와 월드 시계는 같은 게임 시간으로 흐른다. 올린 뒤 한 틱을 더해 실수 반올림으로 이른 쪽에 서지 않게 한다.
        const HubSimulation::Avatar* const pAvatar      = _world.findAvatar( avatarID );
        const float32                      cooldown     = pAvatar != nullptr ? pAvatar->_attackCooldown.getRemaining() : 0.0f;
        const uint32                       cooldownTick = cooldown > 0.0f ? MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( cooldown / NetClock::kTickStep ) ) + 1 : 0;
        return _pRouter->getWorldClock().getWholeTick( 1u ) + cooldownTick;
    }

    void HubServerLink::reportAction( HubPlayerController& agent, HubActionResult result )
    {
        ++_stats._actionCount;
        (void)_remoteCalls.callSession( agent._connectionID, "receiveActionResult", { ReflectedValue::make( result ), ReflectedValue::make( computeAttackReadyTick( agent._avatarID ) ) } );
        if ( _world.consumeDirtyFlag( agent._avatarID ) )
            sendProgress( agent );
    }

    NetHandleResult HubServerLink::NetEvents::handleNetMessage( const NetMessageContext& /*context*/, BitReader& /*body*/ )
    {
        return NetHandleResult::NotMine; // 마스크 0 — 사건만 받는다
    }

    void HubServerLink::onConnectionOpened( int32 connectionID )
    {
        if ( _pPeers != nullptr )
            acceptConnection( connectionID, _pPeers->getConnectionPrincipal( connectionID ) );
    }

    void HubServerLink::onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
    {
        const auto pendingIt = _mapPendingAccount.find( connectionID );
        if ( pendingIt != _mapPendingAccount.end() )
        {
            _profiles.releaseAccount( pendingIt->second ); // 읽는 중에 떠났다. 놓지 않으면 저장소가 그 계정을 끝없이 기억한다
            _mapPendingAccount.erase( pendingIt );
        }
        releaseAgent( connectionID );
        _sessionKick.leave( connectionID );
    }

    void HubServerLink::completeAdmission( const HubProfileLoad& load )
    {
        const int32 connectionID = findPendingConnection( load._accountID );
        if ( connectionID < 0 )
            return; // 읽는 사이 연결이 닫혔다
        _mapPendingAccount.erase( connectionID );
        if ( load._bOk == SW_FALSE )
        {
            rejectAdmission( connectionID, load._accountID );
            return;
        }
        HubProfile profile = load._profile;
        if ( load._bFound == SW_FALSE )
            profile._position = _world.chooseAvatarStart(); // 새 계정은 빈 시작 자리에서 시작한다
        unique_ptr<HubPlayerController> pAgent = make_unique<HubPlayerController>();
        pAgent->_pWorld                        = &_world;
        pAgent->_onAction                      = SW_DELEGATE_METHOD( decltype( pAgent->_onAction ), &HubServerLink::reportAction, this );
        pAgent->_connectionID                  = connectionID;
        pAgent->_avatarID                      = _world.addAvatar( load._accountID, profile );
        Subscription sessionTarget             = _remoteCalls.registerSessionTarget( connectionID, *HubPlayerController::StaticType(), pAgent.get() );
        if ( sessionTarget.isActive() == false )
        {
            _world.removeAvatar( pAgent->_avatarID );
            rejectAdmission( connectionID, load._accountID );
            return;
        }
        _replicator.setObserver( connectionID, pAgent->_avatarID );
        ++_stats._admittedCount;
        SW_LOG_INFO_ID( "Hub.Admitted", "[Hub] account %# entered the hub as avatar %# on connection %# (level %#, %#)", load._accountID, pAgent->_avatarID, connectionID,
                        profile._level, load._bFound != SW_FALSE ? "stored progress" : "new account" );
        sendProgress( *pAgent );
        (void)_world.consumeDirtyFlag( pAgent->_avatarID );
        _mapAgent[connectionID] = AdmittedPlayer{ std::move( pAgent ), std::move( sessionTarget ), PlayerBag{} };
    }

    int32 HubServerLink::findPendingConnection( uint64 accountID ) const
    {
        for ( const auto& entry : _mapPendingAccount )
        {
            if ( entry.second == accountID )
                return entry.first;
        }
        return constant::InvalidIndex::kInt32;
    }

    void HubServerLink::rejectAdmission( int32 connectionID, uint64 accountID )
    {
        ++_stats._refusedCount;
        _profiles.releaseAccount( accountID );
        _pPeers->disconnect( connectionID, NetLinger::none() );
    }

    void HubServerLink::releaseAgent( int32 connectionID )
    {
        const auto iter = _mapAgent.find( connectionID );
        if ( iter == _mapAgent.end() )
            return;
        syncBags(); // 마지막 맞춤 뒤의 명령까지 적는다. 읽지 못한 가방은 진행에 그대로 남는다
        iter->second._sessionTarget.reset();
        _bagQueue.remove( connectionID );
        _replicator.removeObserver( connectionID );
        const uint32                 avatarID = iter->second._pAgent->_avatarID;
        const HubSimulation::Avatar* pAvatar  = _world.findAvatar( avatarID );
        if ( pAvatar != nullptr )
        {
            _profiles.requestSave( pAvatar->_accountID, pAvatar->_profile );
            _profiles.releaseAccount( pAvatar->_accountID );
        }
        removePublishedNetObject( avatarID );
        _world.removeAvatar( avatarID );
        _mapAgent.erase( iter );
    }

    void HubServerLink::sendProgress( const HubPlayerController& agent )
    {
        const HubSimulation::Avatar* pAvatar = _world.findAvatar( agent._avatarID );
        if ( pAvatar == nullptr )
            return;
        const HubProfile& profile = pAvatar->_profile;
        (void)_remoteCalls.callSession( agent._connectionID, "receiveProgress",
                                        { ReflectedValue::make( pAvatar->_avatarID ), ReflectedValue::make( profile._level ), ReflectedValue::make( profile._experience ),
                                          ReflectedValue::make( profile._coins ), ReflectedValue::make( profile._herbCount ), ReflectedValue::make( profile._defeatCount ),
                                          ReflectedValue::make( _world.getPartySize( pAvatar->_avatarID ) ), ReflectedValue::make( pAvatar->_inviteFromID ) } );
    }

    void HubServerLink::saveAll()
    {
        syncBags();
        _world.forEachAvatar( [this]( const HubSimulation::Avatar& avatar )
        {
            _profiles.requestSave( avatar._accountID, avatar._profile );
        } );
    }

    void HubServerLink::publishNetObjects()
    {
        // 매 틱 모두를 다시 싣지 않는다 — 위치 · 상태 값이 지난번 올린 것과 다른 복제 객체만 올린다(가만히 있는 아바타 · 짐승 · 버섯은 건너뛴다).
        _world.forEachAvatar( [this]( const HubSimulation::Avatar& avatar )
        {
            publishNetObject( avatar._avatarID, PublishedNetObject{ makeInterestPosition( avatar._profile._position ), avatar._profile._level, HubNetTypeTable::get<HubAvatarNetType>() }, 2.0f ); // 다른 플레이어는 짐승보다 먼저 보인다
        } );
        for ( const HubSimulation::PlacementState& spawn : _world.getPlacements() )
        {
            if ( spawn._bPresent == SW_FALSE )
            {
                removePublishedNetObject( spawn._placementID );
                continue;
            }
            const NetObjectTypeID typeID = spawn._def._type == HubPlacementType::Creature ? HubNetTypeTable::get<HubCreatureNetType>() : HubNetTypeTable::get<HubHerbNetType>();
            publishNetObject( spawn._placementID, PublishedNetObject{ AbsolutePosition{ spawn._def._position }, spawn._health, typeID }, 1.0f );
        }
    }

    void HubServerLink::publishNetObject( uint32 netObjectID, const PublishedNetObject& value, float32 importance )
    {
        const auto iter = _mapPublished.find( netObjectID );
        if ( iter != _mapPublished.end() && iter->second == value )
            return;
        // 상태 바이트는 칸 선언(`HubNetObjectState`)이 정한다. 위치 · 종류는 복제 객체 칸이 싣는다.
        HubNetObjectState state;
        state._stateValue = value._stateValue;
        if ( ReplicatedLayout::writeFullBytes( state, _listStateScratch ) == false )
        {
            SW_LOG_ERROR_ID( "HubServerLink.NetObjectStateOutOfRange", "HubServerLink: entity %# has a state outside the replicated range - not published", netObjectID );
            return;
        }
        MMONetObject netObject{ value._typeID };
        netObject._listState   = _listStateScratch;
        netObject._position    = value._position;
        netObject._netObjectID = netObjectID;
        netObject._importance  = importance;
        _replicator.setNetObject( netObject );
        _mapPublished.insert_or_assign( netObjectID, value );
        ++_stats._publishCount;
    }

    void HubServerLink::removePublishedNetObject( uint32 netObjectID )
    {
        if ( _mapPublished.erase( netObjectID ) != 0 )
            _replicator.removeNetObject( netObjectID );
    }

    // ------------------------------------------------------------------------------
    // HubServerFactory — 씬 오브젝트는 이 창구(`IHubServerFactory`)로만 닿고 이름으로 부르는 곳이 없어 헤더를 두지 않는다.
    // 진행 저장소는 전용 서버의 온라인 조립 저장소다 — 서버를 세울 때 확인하고(없으면 세우지 않는다) 맡길 때마다 조립에서 받는다(조립은 리로드 · 종료마다 다시 선다).
    // ------------------------------------------------------------------------------
    /** @brief 허브 서버가 받는 서버 키트 인터페이스 형식 목록입니다. 진행 저장소와 서버 id 는 필수다(조립이 섰는데 없으면 서버를 세우지 않는다). */
    using HubServerKits = ServerKitDependencies<ServerKitRequired<ServiceStore, ServerBus>, ServerKitOptional<>>;

    /** @class HubServerFactory @brief 서버 링크를 만드는 모듈 창구입니다(`SW_MODULE_PROVIDER`). 이름 해시가 함수 서명 글이라 `sw` 에 둔다. */
    class HubServerFactory final : public IHubServerFactory
    {
    public:
        static constexpr const utf8* kModuleProviderName = "HubServerFactory";

        unique_ptr<IHubServer> createServer( INetPeers& peers, NetMessageRouter& router, const HubRules& rules, const StreamingCellGridDef& gridDef, GameObjectManager& manager ) override
        {
            const expected<void> verified = HubServerKits::validateRequiredKits( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
            if ( verified.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Hub.ServerKitMissing", "[Hub] the server was not started: %#", verified.error() );
                return {};
            }
            unique_ptr<HubServerLink> pServer = make_unique<HubServerLink>();
            if ( const GameSettings* const pSettings = GameInstanceSubsystem::findSubsystem<GameSettings>() )
                pServer->setSessionKickPolicy( pSettings->_minSessionKickVote, pSettings->_maxSessionKickBan );
            const HubServiceStoreSource source = SW_DELEGATE_LAMBDA( HubServiceStoreSource, []() -> HubServiceStorage
            {
                const optional<HubServerKits> kits = HubServerKits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                return kits.has_value() ? HubServiceStorage{ &kits->get<ServiceStore>(), kits->get<ServerBus>().getServerID() } : HubServiceStorage{};
            } );
            if ( pServer->initialize( peers, router, rules, gridDef, source, manager ) == false )
                return {};
            if ( IServerKitLocator* const pLocator = GameInstanceSubsystem::findSubsystem<IServerKitLocator>() )
                pServer->holdBeforeWithdraw( pLocator->subscribeBeforeWithdraw( SW_DELEGATE_METHOD( Delegate<void()>, &HubServerLink::flushProfiles, pServer.get() ) ) );
            return pServer;
        }
    };

    SW_MODULE_PROVIDER( Engine, HubServerFactory, IHubServerFactory );
} // namespace sw
