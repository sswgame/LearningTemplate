#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/Clock.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Samples/Hub/Server/HubServerLink.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestHubServerLink )

// 허브 서버 · 클라이언트를 루프백으로 잇는다 — 계정으로 들이기 → 반사 함수 호출로 전투 · 파티 → 서버가 알린 진행 → 검증 실패 끊기 → 저장 후 재접속 · 서버 재시작.

using namespace sw;

namespace
{
    /** @struct CharacterEquipmentComponentTestAccess @brief `CharacterEquipmentComponent` 의 비공개 값을 테스트에 엽니다. */
    struct CharacterEquipmentComponentTestAccess
    {
        static constexpr const utf8* kBagField = "_bag";

        static int32 countUsedBagSlots( const CharacterEquipmentComponent& self )
        { return test::ReflectedFieldRead::readReference<optional<Inventory>>( self, kBagField ).has_value() ? test::ReflectedFieldRead::readReference<optional<Inventory>>( self, kBagField )->getSlotCount() - test::ReflectedFieldRead::readReference<optional<Inventory>>( self, kBagField )->countEmptySlots() : 0; }
    };

    /** @struct HubClientLinkTestAccess @brief `HubClientLink` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubClientLinkTestAccess
    {
        static constexpr const utf8* kCallEquipmentFunction = "callEquipmentFunction";

        static uint32 callEquipmentFunction( HubClientLink& self, string_view functionName, const vector<ReflectedValue>& listArgument ) { return test::ReflectedMethod<uint32( string_view, const vector<ReflectedValue>& )>::call( self, kCallEquipmentFunction, functionName, listArgument ); }
    };

    /** @struct HubServerLinkTestAccess @brief `HubServerLink` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubServerLinkTestAccess
    {
        static constexpr const utf8* kWorldField = "_world";
        static constexpr const utf8* kStatsField = "_stats";
        static constexpr const utf8* kProfilesField = "_profiles";
        static constexpr const utf8* kMapAgentField = "_mapAgent";
        static constexpr const utf8* kAcceptConnection = "acceptConnection";
        static constexpr const utf8* kOnConnectionClosed = "onConnectionClosed";

        static HubSimulation&         getWorld( HubServerLink& self ) { return test::ReflectedFieldRead::edit<HubSimulation>( self, kWorldField ); }
        static const HubServerStats&  getStats( const HubServerLink& self ) { return test::ReflectedFieldRead::readReference<HubServerStats>( self, kStatsField ); }
        static const HubProfileStore& getProfiles( const HubServerLink& self ) { return test::ReflectedFieldRead::readReference<HubProfileStore>( self, kProfilesField ); }
        static int32                  getOnlineCount( const HubServerLink& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<unordered_map<int32, HubServerLink::AdmittedPlayer>>( self, kMapAgentField ).size() ); }
        static void                   acceptConnection( HubServerLink& self, int32 connectionID, uint64 accountID ) { test::ReflectedMethod<void( int32, uint64 )>::call( self, kAcceptConnection, connectionID, accountID ); }
        static void                   onConnectionClosed( HubServerLink& self, int32 connectionID, NetDisconnectReason reason ) { test::ReflectedMethod<void( int32, NetDisconnectReason )>::call( self, kOnConnectionClosed, connectionID, reason ); }
    };

    /** @struct HubProfileStoreTestAccess @brief `HubProfileStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubProfileStoreTestAccess
    {
        static constexpr const utf8* kSavedCountField = "_savedCount";
        static constexpr const utf8* kSkippedSaveCountField = "_skippedSaveCount";
        static constexpr const utf8* kMapAccountField = "_mapAccount";

        static uint64 getSavedCount( const HubProfileStore& self ) { return test::ReflectedFieldRead::read<uint64>( self, kSavedCountField ); }
        static uint64 getSkippedSaveCount( const HubProfileStore& self ) { return test::ReflectedFieldRead::read<uint64>( self, kSkippedSaveCountField ); }
        static size_t getKnownAccountCount( const HubProfileStore& self ) { return test::ReflectedFieldRead::readReference<unordered_map<uint64, HubProfileStore::AccountState>>( self, kMapAccountField ).size(); }
    };

    /** @brief 서버가 받은 원격 호출 통계를 `PROPERTY( NoSave )` 개발 구성 칸으로 읽습니다. */
    const RemoteCallStats& readRemoteCallStats( const HubServerLink& server )
    {
        return test::ReflectedFieldRead::readReference<RemoteCallStats>( test::ReflectedFieldRead::readReference<RemoteCallServer>( server, "_remoteCalls" ), "_stats" );
    }

    constexpr uint64 kTestServerID   = 3;
    constexpr uint32 kNearCreatureID = HubSimulation::kPlacementIDBase + 0;
    constexpr uint32 kSideCreatureID = HubSimulation::kPlacementIDBase + 1;
    constexpr uint32 kNearHerbID     = HubSimulation::kPlacementIDBase + 2;

    /**
     * @brief 서버 엔드포인트를 그대로 넘기되 연결의 주체(계정)만 테스트가 정합니다. 루프백 연결은 티켓이 없어 주체가 0 이다 — 게임 접속 티켓 서버의 계정을 흉내 낸다.
     */
    class HubAccountPeers final : public INetPeers
    {
    public:
        explicit HubAccountPeers( NetEndpoint& inner )
            : _inner{ inner }
            , _mapAccount{}
        {
        }

        void setAccount( int32 connectionID, uint64 accountID ) { _mapAccount[connectionID] = accountID; }

        void               disconnect( int32 connectionID, NetLinger linger ) override { _inner.disconnect( connectionID, linger ); }
        void               pollInbound( NetInbound& outInbound ) override { _inner.pollInbound( outInbound ); }
        bool               isServer() const override { return _inner.isServer(); }
        NetConnectionState getConnectionState( int32 connectionID ) const override { return _inner.getConnectionState( connectionID ); }
        bool               tryGetConnectionStats( int32 connectionID, NetConnectionStats& outStats ) const override { return _inner.tryGetConnectionStats( connectionID, outStats ); }
        NetAddress         getConnectionAddress( int32 connectionID ) const override { return _inner.getConnectionAddress( connectionID ); }
        uint64             getConnectionPrincipal( int32 connectionID ) const override
        {
            const auto iter = _mapAccount.find( connectionID );
            return iter != _mapAccount.end() ? iter->second : 0;
        }
        optional<int32> getClientIndex() const override { return _inner.getClientIndex(); }
        int32           getConnectedCount() const override { return _inner.getConnectedCount(); }
        void            collectConnected( vector<int32>& outListConnection ) const override { _inner.collectConnected( outListConnection ); }
        bool            isConnectionSaturated( int32 connectionID ) const override { return _inner.isConnectionSaturated( connectionID ); }
        void            addSentTypeStats( NetMessageTypeStatsTable& outTable ) const override { _inner.addSentTypeStats( outTable ); }

    protected:
        int32 sendTo( NetSendTarget target, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode ) override { return _inner.send( target, channel, pData, size, mode ); }

    private:
        NetEndpoint&                 _inner;
        unordered_map<int32, uint64> _mapAccount;
    };

    HubRules makeHubLinkTestRules()
    {
        HubRules rules;
        rules._listLevelExperience = { 100, 250, 450, 700 };
        rules._moveSpeed           = 6.0f;
        rules._rideSpeed           = 12.0f;
        rules._listAvatarStart.push_back( RespawnSpawnPoint{} );
        rules._remoteCallBurstCount = 20; // 씬과 같다
        rules._remoteCallRefill     = Duration::fromMilliseconds( 50 );
        rules._listRemoteCallRate.push_back( RemoteCallFunctionRate{ "CharacterEquipmentComponent", "sortItems", 2 } );
        HubPlacement spawn;
        spawn._type     = HubPlacementType::Creature;
        spawn._position = float3{ 2.0f, 0.0f, 0.0f };
        rules._listPlacement.push_back( spawn );
        spawn._position = float3{ -2.0f, 0.0f, 1.0f };
        rules._listPlacement.push_back( spawn );
        spawn._type     = HubPlacementType::Herb;
        spawn._position = float3{ 0.0f, 0.0f, 1.5f };
        rules._listPlacement.push_back( spawn );
        return rules;
    }

    /** @brief 진행 저장소를 찾는 곳입니다 — 테스트는 늘 같은 메모리 저장소를 돌려준다(전용 서버는 온라인 조립 저장소를 맡길 때마다 찾는다). */
    HubServiceStoreSource makeStoreSource( ServiceStore& store )
    {
        return SW_DELEGATE_LAMBDA( HubServiceStoreSource, [&store]() -> HubServiceStorage
        { return HubServiceStorage{ &store, kTestServerID }; } );
    }

    StreamingCellGridDef makeHubLinkTestGrid()
    {
        StreamingCellGridDef grid;
        grid._cellSize      = 32.0f;
        grid._loadingRadius = 96.0f;
        return grid;
    }

    /** @brief 서버 하나와 클라이언트 @p clientCount 개 — 클라이언트 i 의 계정은 1000 + i 입니다. 진행 저장소는 메모리이고 서버를 다시 세워도 데이터는 남습니다. */
    struct HubLinkTestFixture
    {
        test::LoopbackCluster       _cluster{ 23u };
        MemoryServiceDatabase       _database;
        MemoryServiceStore          _store{ &_database }; ///< 서버를 다시 세워도 데이터는 남는다(전용 서버의 온라인 조립 저장소 자리)
        HubAccountPeers*            _pServerPeers{ nullptr };
        unique_ptr<HubAccountPeers> _pServerPeersOwner;
        NetMessageRouter            _serverRouter;
        NetMessageRouter            _arrClientRouter[2];
        GameObjectManager           _emptyScene; ///< 바닥에 아무것도 없는 씬. 가방을 다루는 테스트는 `HubBagTestWorld` 의 씬을 넘긴다
        HubServerLink               _server;
        HubClientLink               _arrClient[2];
        int32                       _clientCount{ 0 };

        explicit HubLinkTestFixture( int32 clientCount )
            : _clientCount{ clientCount }
        {
            const NetEndpointDesc settings;
            (void)_cluster.addEndpoint( 4500, settings );
            for ( int32 index = 0; index < clientCount; ++index )
            {
                (void)_cluster.addEndpoint( static_cast<uint16>( 4600 + index ), settings );
            }
            SW_EXPECT_TRUE( _cluster.connectClients( 60 ) );
            _pServerPeersOwner = make_unique<HubAccountPeers>( _cluster.getServer() );
            _pServerPeers      = _pServerPeersOwner.get();
            for ( int32 index = 0; index < clientCount; ++index )
            {
                _pServerPeers->setAccount( _cluster.getClient( index ).getClientIndex().value(), 1000 + static_cast<uint64>( index ) );
                SW_EXPECT_TRUE( _arrClient[index].initialize( _cluster.getClient( index ), _arrClientRouter[index] ) );
                _arrClientRouter[index].setLocalScene( _cluster.getClient( index ), 0 );
            }
            _serverRouter.openWorld( *_pServerPeers, 0 ); // 클라이언트는 알림을 받고 같은 씬(0)으로 들어온다
        }

        [[nodiscard]] bool startServer( HubServerLink& server ) { return startServer( server, _emptyScene ); }
        [[nodiscard]] bool startServer( HubServerLink& server, GameObjectManager& scene, const HubRules& rules = makeHubLinkTestRules() )
        {
            return server.initialize( *_pServerPeers, _serverRouter, rules, makeHubLinkTestGrid(), makeStoreSource( _store ), scene );
        }

        int32 getConnectionID( int32 clientIndex ) { return _cluster.getClient( clientIndex ).getClientIndex().value(); }

        /** @brief 망 · 라우터 · 링크를 @p seconds 만큼 돌립니다(1/60 초 걸음). */
        void run( HubServerLink& server, float32 seconds )
        {
            const int32 stepCount = static_cast<int32>( seconds * 60.0f ) + 1;
            for ( int32 step = 0; step < stepCount; ++step )
            {
                _cluster.step();
                (void)_serverRouter.poll( *_pServerPeers );
                (void)_store.pollCompletions(); // 전용 서버에서는 온라인 조립이 거둔다
                server.update( 1.0f / 60.0f );
                server.updateGroundItems(); // 게임에서는 폰 복제가 틱 뒤에 부른다
                for ( int32 index = 0; index < _clientCount; ++index )
                {
                    (void)_arrClientRouter[index].poll( _cluster.getClient( index ) );
                    _arrClient[index].update();
                }
            }
        }

        /** @brief 짐승을 쓰러질 때까지 세 번 칩니다(재사용 대기 0.5 초를 넘겨 기다린다). */
        void defeat( HubServerLink& server, int32 clientIndex, uint32 creatureID )
        {
            for ( int32 strike = 0; strike < 3; ++strike )
            {
                SW_EXPECT_NOT_EQUAL( 0u, _arrClient[clientIndex].callServerFunction( "attackCreature", { ReflectedValue::make( creatureID ) } ) );
                run( server, 0.6f );
            }
        }
    };

    /** @brief 물약(겹침 10) 카탈로그와 씬 하나입니다. 서버 폰의 장비와 클라이언트가 가방을 비추는 장비를 여기 세웁니다. */
    struct HubBagTestWorld
    {
        ItemCatalog                      _items;
        AppearanceDatabase               _database;
        SubsystemCollection              _scope;
        optional<game::ScopedGameScope> _scopedGame;
        GameObjectManager*               _pManager{ nullptr };

        HubBagTestWorld()
        {
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( R"(<ItemCatalog><Item id="potion" maxStack="10"/></ItemCatalog>)", "HubBagTestWorld" ) );
            SW_REQUIRE_TRUE( _database.loadSectionFromDetachedText( R"(<SlotCatalog><Slot name="Head"/></SlotCatalog>)", "HubBagTestWorld" ) );
            SW_REQUIRE_TRUE( AppearanceDatabaseTestAccess::finishLoad( _database, _items ) && _scope.registerBorrowed( &_database ) );
            SceneSubsystem& scenes = _scope.emplaceSubsystem<SceneSubsystem>();
            SW_REQUIRE_TRUE( scenes.initializeSubsystem() == SubsystemInitResult::Succeeded );
            _scopedGame.emplace( _scope );
            Scene* const pScene = scenes.createEmptyActiveScene( "scenes/hubbag.scene" );
            SW_REQUIRE_NOT_NULL( pScene );
            _pManager = pScene->getObjectManager();
            _pManager->beginPlay();
        }

        /** @brief 시작한 장비 하나를 세웁니다. */
        CharacterEquipmentComponent& makeEquipment( const utf8* pName, uint32 enhanceSeed = 1, int32 bagSlotCount = 16 )
        {
            CharacterEquipmentComponent* const pEquipment = _pManager->createGameObject( hashed_string( pName ) )->addComponent<CharacterEquipmentComponent>();
            test::ReflectedFieldRead::write<uint32>( *pEquipment, "_enhanceSeed", enhanceSeed );
            test::ReflectedFieldRead::write<int32>( *pEquipment, "_bagSlotCount", bagSlotCount );
            _pManager->update( GameSeconds{ 1.0f / 60.0f } );
            SW_EXPECT_TRUE( pEquipment->isStarted() );
            return *pEquipment;
        }
    };

    const hashed_string kPotion{ "potion" };

    constexpr const utf8* kPickupPrefab = "<Prefab formatVersion=\"0\" name=\"Pickup\"><GameObject _schemaVersion=\"0\" _name=\"Pickup\" _bActive=\"true\"><_listComponent>"
                                          "<SceneComponent _localID=\"21\" _componentName=\"SceneComponent\" _bActive=\"true\" />"
                                          "<PickupComponent _localID=\"22\" _componentName=\"PickupComponent\" _bActive=\"true\" />"
                                          "</_listComponent></GameObject></Prefab>";

    constexpr const utf8* kLootTables = R"(<LootCatalog><Table id="beast"><Entry item="potion" min="2"/></Table><Table id="herb"><Entry item="potion"/></Table></LootCatalog>)";

    /** @brief 계정 1000 의 폰이 물약 세 개를 들고 선 서버입니다. 물약은 저장소에도 있습니다. */
    struct HubGroundTestServer
    {
        test::ScopedScratchDomain    _domain;
        HubLinkTestFixture           _fixture{ 1 };
        HubBagTestWorld              _world;
        CharacterEquipmentComponent* _pPawn{ nullptr };

        explicit HubGroundTestServer( bool bLoot = false )
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "pickup.prefab.xml" ), string( kPickupPrefab ) ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "test.loot.xml" ), string( kLootTables ) ).has_value() );
            SW_REQUIRE_TRUE( _fixture.startServer( _fixture._server, *_world._pManager, bLoot ? makeLootRules() : makeHubLinkTestRules() ) );
            _fixture.run( _fixture._server, 0.5f );
            _pPawn = &makePawn( "Pawn", _fixture._server );
            SW_REQUIRE_TRUE( _pPawn->receiveItem( kPotion, 3 ) == ItemGrantResult::Granted );
            _fixture._server.flushProfiles();
        }
        ~HubGroundTestServer() { _fixture._server.shutdown(); } // 서버가 씬보다 먼저 내려간다

        CharacterEquipmentComponent& makePawn( const utf8* pName, HubServerLink& server )
        {
            CharacterEquipmentComponent& pawn = _world.makeEquipment( pName );
            pawn.getOwner().addComponent<SceneComponent>();
            test::ReflectedFieldRead::edit<AssetRef<PrefabAsset>>( pawn, "_pickupPrefab" ) = AssetRef<PrefabAsset>( test::ScopedScratchDomain::makeID( "pickup.prefab.xml" ).str() );
            pawn.holdRemoteTarget( server.registerEquipment( _fixture._arrClient[0].getPlayerController()._avatarID, _fixture.getConnectionID( 0 ), pawn ) );
            return pawn;
        }

        /** @brief 짐승은 물약 둘, 버섯은 물약 하나를 주는 규칙입니다. */
        static HubRules makeLootRules()
        {
            HubRules rules    = makeHubLinkTestRules();
            rules._loot       = test::ScopedScratchDomain::makeID( "test.loot.xml" ).str();
            rules._lootPrefab = test::ScopedScratchDomain::makeID( "pickup.prefab.xml" ).str();
            for ( HubPlacement& placement : rules._listPlacement )
            {
                placement._lootTable = hashed_string( placement._type == HubPlacementType::Creature ? "beast" : "herb" );
            }
            return rules;
        }

        /** @brief 씬 바닥에 놓인 물약 수입니다. */
        int32 countGroundPotions()
        {
            int32 potionCount = 0;
            for ( const PickupComponent* const pPickup : _world._pManager->getComponentRegistry().getAll<PickupComponent>() )
            {
                if ( pPickup->getOwner().isDestroyed() == false )
                    potionCount += pPickup->getItem()._count;
            }
            return potionCount;
        }

        /** @brief 저장소에 있는 이 서버의 바닥입니다. */
        HubGroundRecord readStoredGround( uint64* pOutVersion = nullptr )
        {
            HubGroundRecord record;
            (void)HubProfileStore::getGroundTable().read( _fixture._database, kGroundKey, record, pOutVersion );
            return record;
        }

        static constexpr const utf8* kGroundKey = "0000000000000003"; ///< `kTestServerID`
    };
} // namespace

/** @brief [HubNetSessionTest] 계정으로 든 아바타가 반사 함수 호출로 짐승을 쓰러뜨리고, 서버가 판정한 결과 · 진행 · MMO 복제가 클라이언트에 온다. */
SW_TEST_CASE( HubNetSessionTest, ServerAuthorityLoopReachesTheClient )
{
    HubLinkTestFixture fixture( 1 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    const HubPlayerController& agent = fixture._arrClient[0].getPlayerController();
    SW_REQUIRE_TRUE( agent._avatarID != 0u );
    SW_EXPECT_EQUAL( 1, agent._shownLevel );
    SW_EXPECT_EQUAL( 1, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
    SW_EXPECT_TRUE( fixture._arrClient[0].getView().findNetObject( kNearCreatureID ) != nullptr );

    fixture.defeat( fixture._server, 0, kNearCreatureID );
    SW_EXPECT_EQUAL( 3, agent._resultCount );
    SW_EXPECT_TRUE( agent._lastResult == HubActionResult::Ok );
    SW_EXPECT_EQUAL( 60, agent._shownExperience );
    SW_EXPECT_EQUAL( 5, agent._shownCoins );
    SW_EXPECT_EQUAL( 1, agent._shownDefeatCount );
    SW_EXPECT_EQUAL( uint64{ 3 }, readRemoteCallStats( fixture._server )._invokedCount );
    SW_EXPECT_TRUE( fixture._arrClient[0].getView().findNetObject( kNearCreatureID ) == nullptr ); // 쓰러진 짐승은 복제에서 빠진다

    // 재사용 대기 중의 공격은 서버가 결과로 거절한다(끊지 않는다).
    SW_EXPECT_NOT_EQUAL( 0u, fixture._arrClient[0].callServerFunction( "attackCreature", { ReflectedValue::make( kSideCreatureID ) } ) );
    SW_EXPECT_NOT_EQUAL( 0u, fixture._arrClient[0].callServerFunction( "attackCreature", { ReflectedValue::make( kSideCreatureID ) } ) );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_TRUE( agent._lastResult == HubActionResult::CoolingDown );
    // 결과에는 대기가 끝나는 월드 서버 틱이 실린다 — 이 묶음의 서버 시계는 0 에 서 있어 대기 0.5 초(30 틱)가 곧 그 틱이다.
    SW_EXPECT_TRUE( 30u <= agent._attackReadyTick && agent._attackReadyTick <= 32u );
    SW_EXPECT_EQUAL( 1, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
}

/** @brief [HubNetSessionTest] 가만히 있는 허브는 복제기에 다시 올리지 않고, 쓰러뜨린 짐승만 바뀐 것으로 올린다(감사 K-13). */
SW_TEST_CASE( HubNetSessionTest, OnlyChangedNetObjectsArePublished )
{
    HubLinkTestFixture fixture( 1 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    const uint64 settledCount = HubServerLinkTestAccess::getStats( fixture._server )._publishCount;
    SW_EXPECT_EQUAL( uint64{ 4 }, settledCount ); // 아바타 하나 · 짐승 둘 · 버섯 하나를 한 번씩
    fixture.run( fixture._server, 0.5f );
    SW_EXPECT_EQUAL( settledCount, HubServerLinkTestAccess::getStats( fixture._server )._publishCount ); // 30 틱 동안 바뀐 것이 없다

    // 한 번 친 짐승은 체력이 바뀌어 한 번 더 올라간다.
    SW_EXPECT_NOT_EQUAL( 0u, fixture._arrClient[0].callServerFunction( "attackCreature", { ReflectedValue::make( kNearCreatureID ) } ) );
    fixture.run( fixture._server, 0.3f );
    SW_EXPECT_EQUAL( settledCount + 1u, HubServerLinkTestAccess::getStats( fixture._server )._publishCount );
}

/** @brief [HubNetSessionTest] 진행 저장소는 저장소 바이트(읽었거나 쓴 것)와 같은 진행을 다시 쓰지 않는다 — 자동 저장이 그대로인 진행을 쓰지 않는다(감사 K-13). */
SW_TEST_CASE( HubNetSessionTest, UnchangedProfileIsNotWrittenAgain )
{
    MemoryServiceDatabase  database;
    MemoryServiceStore     store( &database );
    HubProfileStore        profiles;
    vector<HubProfileLoad> listLoad;
    profiles.linkStoreSource( makeStoreSource( store ) );
    profiles.requestLoad( 7 );
    (void)store.pollCompletions();
    profiles.poll( listLoad );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLoad.size() );
    SW_REQUIRE_TRUE( listLoad[0]._bOk == SW_TRUE && listLoad[0]._bFound == SW_FALSE ); // 새 계정
    HubProfile profile;
    profile._coins = 5;
    SW_EXPECT_TRUE( profiles.requestSave( 7, profile ) );
    SW_EXPECT_FALSE( profiles.requestSave( 7, profile ) ); // 쓰는 중인 바이트와 같다
    SW_EXPECT_EQUAL( uint64{ 1 }, HubProfileStoreTestAccess::getSkippedSaveCount( profiles ) );
    profile._coins = 6;
    SW_EXPECT_TRUE( profiles.requestSave( 7, profile ) ); // 앞 쓰기가 끝나면 그 판으로 맡긴다
    for ( int32 round = 0; round < 3; ++round )
    {
        (void)store.pollCompletions();
        profiles.poll( listLoad );
    }
    SW_EXPECT_EQUAL( uint64{ 2 }, HubProfileStoreTestAccess::getSavedCount( profiles ) );
    SW_EXPECT_EQUAL( 0, profiles.getPendingCount() );

    // 다른 저장소 객체(서버 재시작)는 읽은 바이트를 저장소 값으로 안다 — 읽은 그대로는 쓰지 않는다.
    listLoad.clear();
    HubProfileStore restarted;
    restarted.linkStoreSource( makeStoreSource( store ) );
    restarted.requestLoad( 7 );
    (void)store.pollCompletions();
    restarted.poll( listLoad );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLoad.size() );
    SW_REQUIRE_TRUE( listLoad[0]._bFound == SW_TRUE );
    SW_EXPECT_EQUAL( 6, listLoad[0]._profile._coins );
    SW_EXPECT_FALSE( restarted.requestSave( 7, listLoad[0]._profile ) );
    SW_EXPECT_LOG( "Hub.ProfileSaveUnread" );
    SW_EXPECT_FALSE( restarted.requestSave( 8, listLoad[0]._profile ) ); // 읽지 않은 계정은 판을 몰라 쓰지 않는다
}

/**
 * @brief [HubNetSessionTest] 결함: 서버 종료에서 온라인 조립(저장소)이 먼저 내려가 접속자의 마지막 진행이 저장소에 닿지 않았다(`Hub.ProfileStoreMissing`)
 * @details 저장소가 내려가기 직전의 알림에서 쓰는 중에 들어온 바이트까지 모두 닿을 때까지 기다리고, 그 뒤의 종료는 저장소를 찾지 않는다(바뀐 것이 없다).
 */
SW_TEST_CASE( HubNetSessionTest, ProfilesReachTheStoreBeforeItStops )
{
    HubLinkTestFixture fixture( 1 );
    ServiceStore*  pStore = &fixture._store;
    SW_REQUIRE_TRUE( fixture._server.initialize( *fixture._pServerPeers, fixture._serverRouter, makeHubLinkTestRules(), makeHubLinkTestGrid(),
                                             SW_DELEGATE_LAMBDA( HubServiceStoreSource, [&pStore]() -> HubServiceStorage
    { return HubServiceStorage{ pStore, kTestServerID }; } ),
                                             fixture._emptyScene ) );
    fixture.run( fixture._server, 0.5f );
    const uint32 avatarID = fixture._arrClient[0].getPlayerController()._avatarID;
    SW_REQUIRE_TRUE( avatarID != 0u );
    fixture.defeat( fixture._server, 0, kNearCreatureID ); // 진행이 바뀌었다 — 자동 저장 전이다
    fixture._server.flushProfiles();
    SW_EXPECT_EQUAL( 0, HubServerLinkTestAccess::getProfiles( fixture._server ).getPendingCount() );
    const uint64 savedCount = HubProfileStoreTestAccess::getSavedCount( HubServerLinkTestAccess::getProfiles( fixture._server ) );
    SW_EXPECT_TRUE( savedCount >= 1 );
    pStore = nullptr; // 조립이 내려갔다 — 종료의 저장은 저장소를 찾지 않는다(찾으면 오류 로그로 진다)
    fixture._server.shutdown();
    SW_EXPECT_EQUAL( savedCount, HubProfileStoreTestAccess::getSavedCount( HubServerLinkTestAccess::getProfiles( fixture._server ) ) );
}

/** @brief [HubNetSessionTest] 서버 둘이 한 계정을 쓰면 뒤 서버의 쓰기는 판 조건에 걸려 앞 서버의 진행을 덮지 않는다(저장소 계약 — 서버 여럿이 DB 하나를 나눈다). */
SW_TEST_CASE( HubNetSessionTest, SecondServerDoesNotOverwriteNewerProgress )
{
    MemoryServiceDatabase  database;
    MemoryServiceStore     storeA( &database );
    MemoryServiceStore     storeB( &database );
    HubProfileStore        serverA;
    HubProfileStore        serverB;
    vector<HubProfileLoad> listLoad;
    serverA.linkStoreSource( makeStoreSource( storeA ) );
    serverB.linkStoreSource( makeStoreSource( storeB ) );
    serverA.requestLoad( 7 );
    serverB.requestLoad( 7 );
    (void)storeA.pollCompletions();
    (void)storeB.pollCompletions();
    serverA.poll( listLoad );
    serverB.poll( listLoad );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLoad.size() );
    HubProfile profile;
    profile._coins = 10;
    SW_REQUIRE_TRUE( serverA.requestSave( 7, profile ) );
    (void)storeA.pollCompletions();
    serverA.poll( listLoad );
    SW_EXPECT_LOG( "Hub.ProfileSaveFailed" );
    profile._coins = 1;
    SW_REQUIRE_TRUE( serverB.requestSave( 7, profile ) ); // B 는 새 계정(없음)으로 읽었다 — "없어야 한다" 조건이 걸린다
    (void)storeB.pollCompletions();
    serverB.poll( listLoad );
    SW_EXPECT_EQUAL( uint64{ 0 }, HubProfileStoreTestAccess::getSavedCount( serverB ) );

    HubProfileStore reader;
    listLoad.clear();
    reader.linkStoreSource( makeStoreSource( storeA ) );
    reader.requestLoad( 7 );
    (void)storeA.pollCompletions();
    reader.poll( listLoad );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLoad.size() );
    SW_EXPECT_EQUAL( 10, listLoad[0]._profile._coins );
}

/** @brief [HubNetSessionTest] 세션이 끝난 계정의 기억은 마지막 쓰기가 끝나면 지운다 — 들고 있는 바이트가 접속 중인 계정 수를 따른다 */
SW_TEST_CASE( HubNetSessionTest, ReleasedAccountIsForgottenAfterItsLastWrite )
{
    MemoryServiceDatabase  database;
    MemoryServiceStore     store( &database );
    HubProfileStore        profiles;
    vector<HubProfileLoad> listLoad;
    profiles.linkStoreSource( makeStoreSource( store ) );
    profiles.requestLoad( 7 );
    profiles.requestLoad( 8 );
    (void)store.pollCompletions();
    profiles.poll( listLoad );
    HubProfile profile;
    profile._coins = 5;
    SW_REQUIRE_TRUE( profiles.requestSave( 7, profile ) );
    profiles.releaseAccount( 7 );
    SW_EXPECT_EQUAL( size_t{ 2 }, HubProfileStoreTestAccess::getKnownAccountCount( profiles ) ); // 7 의 쓰기가 아직 거두어지지 않았다

    (void)store.pollCompletions();
    profiles.poll( listLoad );
    SW_EXPECT_EQUAL( size_t{ 1 }, HubProfileStoreTestAccess::getKnownAccountCount( profiles ) );
    profiles.releaseAccount( 8 ); // 쓰는 중이 아니면 바로 지운다
    SW_EXPECT_EQUAL( size_t{ 0 }, HubProfileStoreTestAccess::getKnownAccountCount( profiles ) );
}

/** @brief [HubNetSessionTest] 결함: 쓰기 뒤에 기다리던 읽기를 청한 접속도 떠나면, 쓰기가 끝날 때 읽기를 맡기고 계정을 지우지 않았다 */
SW_TEST_CASE( HubNetSessionTest, ReleasedAccountDropsItsWaitingLoad )
{
    MemoryServiceDatabase  database;
    MemoryServiceStore     store( &database );
    HubProfileStore        profiles;
    vector<HubProfileLoad> listLoad;
    profiles.linkStoreSource( makeStoreSource( store ) );
    profiles.requestLoad( 7 );
    (void)store.pollCompletions();
    profiles.poll( listLoad );
    HubProfile profile;
    profile._coins = 5;
    SW_REQUIRE_TRUE( profiles.requestSave( 7, profile ) );
    profiles.requestLoad( 7 );                                                                   // 재접속 — 쓰기 뒤에 읽는다
    profiles.releaseAccount( 7 );                                                                // 그 재접속도 떠났다
    SW_EXPECT_EQUAL( size_t{ 1 }, HubProfileStoreTestAccess::getKnownAccountCount( profiles ) ); // 쓰기가 아직 거두어지지 않았다

    (void)store.pollCompletions();
    profiles.poll( listLoad );
    SW_EXPECT_EQUAL( 0, profiles.getPendingCount() ); // 기다리던 읽기를 맡기지 않았다
    SW_EXPECT_EQUAL( size_t{ 0 }, HubProfileStoreTestAccess::getKnownAccountCount( profiles ) );
}

/** @brief [HubNetSessionTest] 결함: 진행을 읽는 중에 연결이 닫히면 그 계정을 놓지 않아 진행 저장소가 계정 기억을 끝없이 쌓았다 */
SW_TEST_CASE( HubNetSessionTest, AccountClosedWhileLoadingIsForgotten )
{
    HubLinkTestFixture fixture( 1 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) ); // 붙어 있던 연결의 읽기를 맡긴다
    SW_REQUIRE_EQUAL( 1, HubServerLinkTestAccess::getProfiles( fixture._server ).getPendingCount() );
    HubServerLinkTestAccess::onConnectionClosed( fixture._server, fixture.getConnectionID( 0 ), NetDisconnectReason::Remote );
    (void)fixture._store.pollCompletions();
    fixture._server.update( 1.0f / 60.0f ); // 늦게 온 읽기는 들일 연결이 없다. 바닥 읽기를 맡긴다
    (void)fixture._store.pollCompletions();
    fixture._server.update( 1.0f / 60.0f );
    SW_EXPECT_EQUAL( 0, HubServerLinkTestAccess::getProfiles( fixture._server ).getPendingCount() );
    SW_EXPECT_EQUAL( 0, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, HubProfileStoreTestAccess::getKnownAccountCount( HubServerLinkTestAccess::getProfiles( fixture._server ) ) );
}

/** @brief [HubNetSessionTest] 결함: 진행을 읽지 못해 거절한 계정을 놓지 않아 진행 저장소가 그 계정을 끝없이 기억했다 */
SW_TEST_CASE( HubNetSessionTest, AccountRefusedOnLoadFailureIsForgotten )
{
    HubLinkTestFixture fixture( 1 );
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectRead );
    SW_EXPECT_LOG( "Hub.ProfileLoadFailed" );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    for ( int32 step = 0; step < 8; ++step )
    {
        fixture._cluster.step();
        (void)fixture._serverRouter.poll( *fixture._pServerPeers ); // 서버만 — 끊긴 클라이언트 쪽 사건은 이 테스트가 보지 않는다
        (void)fixture._store.pollCompletions();
        fixture._server.update( 1.0f / 60.0f );
    }
    SW_EXPECT_EQUAL( uint64{ 1 }, HubServerLinkTestAccess::getStats( fixture._server )._refusedCount );
    SW_EXPECT_EQUAL( 0, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, HubProfileStoreTestAccess::getKnownAccountCount( HubServerLinkTestAccess::getProfiles( fixture._server ) ) );
}

/** @brief [HubNetSessionTest] 파티 초대 · 수락이 서버에서 서고, 쓰러뜨린 짐승의 경험을 두 클라이언트가 나눠 받는다. */
SW_TEST_CASE( HubNetSessionTest, PartyIsServerAuthoritative )
{
    HubLinkTestFixture fixture( 2 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    const HubPlayerController& leader = fixture._arrClient[0].getPlayerController();
    const HubPlayerController& member = fixture._arrClient[1].getPlayerController();
    SW_REQUIRE_TRUE( leader._avatarID != 0u && member._avatarID != 0u );

    SW_EXPECT_NOT_EQUAL( 0u, fixture._arrClient[0].callServerFunction( "inviteToParty", { ReflectedValue::make( member._avatarID ) } ) );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( leader._avatarID, member._pendingInviteFromID );
    SW_EXPECT_NOT_EQUAL( 0u, fixture._arrClient[1].callServerFunction( "acceptPartyInvite", { ReflectedValue::make( leader._avatarID ) } ) );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( 2, leader._shownPartySize );
    SW_EXPECT_EQUAL( 2, member._shownPartySize );

    fixture.defeat( fixture._server, 0, kNearCreatureID );
    SW_EXPECT_EQUAL( 30, leader._shownExperience );
    SW_EXPECT_EQUAL( 30, member._shownExperience );
    SW_EXPECT_EQUAL( 5, leader._shownCoins );
    SW_EXPECT_EQUAL( 0, member._shownCoins );

    SW_EXPECT_NOT_EQUAL( 0u, fixture._arrClient[1].callServerFunction( "leaveParty", {} ) );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( 1, leader._shownPartySize );
    SW_EXPECT_EQUAL( 1, member._shownPartySize );
}

/** @brief [HubNetSessionTest] 검증 짝이 지어낸 번호 · 자기 초대를 거르면 서버가 그 연결을 끊는다 — 몸(허브 규칙)은 돌지 않는다. */
SW_TEST_CASE( HubNetSessionTest, CraftedTargetsAreDisconnected )
{
    HubLinkTestFixture fixture( 1 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    SW_REQUIRE_TRUE( fixture._arrClient[0].getPlayerController()._avatarID != 0u );
    const int32 connectionID = fixture.getConnectionID( 0 ); // 끊긴 뒤에는 클라이언트 번호가 없다 — 끊기 전에 뜬다
    SW_REQUIRE_TRUE( fixture._cluster.getServer().getConnectionState( connectionID ) == NetConnectionState::Connected );
    SW_EXPECT_LOG( "RemoteCall.ValidationFailed" );
    SW_EXPECT_NOT_EQUAL( 0u, fixture._arrClient[0].callServerFunction( "attackCreature", { ReflectedValue::make( uint32{ 7 } ) } ) );
    for ( int32 step = 0; step < 8; ++step )
    {
        fixture._cluster.step();
        (void)fixture._serverRouter.poll( *fixture._pServerPeers ); // 서버만 — 끊긴 클라이언트 쪽 사건은 이 테스트가 보지 않는다
    }
    SW_EXPECT_EQUAL( uint64{ 1 }, readRemoteCallStats( fixture._server )._validationFailedCount );
    SW_EXPECT_EQUAL( uint64{ 0 }, HubServerLinkTestAccess::getStats( fixture._server )._actionCount );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( connectionID ) != NetConnectionState::Connected );
}

/** @brief [HubNetSessionTest] 서버 폰의 장비는 그 아바타의 연결만 부르는 원격 대상이다 — 데이터의 함수별 상한을 넘은 호출은 거절하고, 등록을 내리면 닿지 않는다. */
SW_TEST_CASE( HubNetSessionTest, EquipmentCommandsAreLimitedAndReleased )
{
    ManualClock        callClock{ MonotonicMilliseconds{ 0 } };
    HubLinkTestFixture fixture( 1 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    test::ReflectedFieldRead::edit<RemoteCallServer>( fixture._server, "_remoteCalls" ).setClock( callClock ); // 버킷이 다시 차지 않는다
    SW_EXPECT_EQUAL( 0u, HubClientLinkTestAccess::callEquipmentFunction( fixture._arrClient[0], "sortItems", {} ) ); // 아바타를 받기 전이다
    fixture.run( fixture._server, 0.5f );
    const uint32 avatarID = fixture._arrClient[0].getPlayerController()._avatarID;
    SW_REQUIRE_TRUE( avatarID != 0u );

    GameObject                  pawnObject;
    CharacterEquipmentComponent equipment{ pawnObject };
    Subscription                registration = fixture._server.registerEquipment( avatarID, fixture.getConnectionID( 0 ), equipment );
    SW_REQUIRE_TRUE( registration.isActive() );
    equipment.holdRemoteTarget( std::move( registration ) );
    SW_EXPECT_LOG( "Hub.CallRejected" );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_NOT_EQUAL( 0u, HubClientLinkTestAccess::callEquipmentFunction( fixture._arrClient[0], "sortItems", {} ) );
    }
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( uint64{ 2 }, readRemoteCallStats( fixture._server )._invokedCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, readRemoteCallStats( fixture._server )._rateLimitedCount );

    equipment.holdRemoteTarget( Subscription{} ); // 폰을 거뒀다
    SW_EXPECT_NOT_EQUAL( 0u, HubClientLinkTestAccess::callEquipmentFunction( fixture._arrClient[0], "moveItem", { ReflectedValue::make( int32{ 0 } ), ReflectedValue::make( int32{ 1 } ) } ) );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( uint64{ 2 }, readRemoteCallStats( fixture._server )._invokedCount );
    SW_EXPECT_EQUAL( uint64{ 2 }, readRemoteCallStats( fixture._server )._rejectedCount );
    SW_EXPECT_EQUAL( 1, HubServerLinkTestAccess::getOnlineCount( fixture._server ) ); // 거절은 끊지 않는다
}

/** @brief [HubNetSessionTest] 주인이 아닌 연결이 장비의 가방 명령을 부르면 몸을 부르지 않고 그 연결을 끊는다. */
SW_TEST_CASE( HubNetSessionTest, EquipmentCommandFromAnotherConnectionIsDisconnected )
{
    HubLinkTestFixture fixture( 2 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    const uint32 otherAvatarID = fixture._arrClient[1].getPlayerController()._avatarID;
    const int32  otherID       = fixture.getConnectionID( 1 ); // 끊긴 뒤에는 클라이언트 번호가 없다
    SW_REQUIRE_TRUE( otherAvatarID != 0u );

    // 둘째 클라이언트가 부르는 번호의 대상을 첫째 연결의 것으로 올린다 — 남의 장비 번호를 적어 보낸 호출과 같다.
    GameObject                  pawnObject;
    CharacterEquipmentComponent equipment{ pawnObject };
    const Subscription          registration = test::ReflectedFieldRead::edit<RemoteCallServer>( fixture._server, "_remoteCalls" )
                                          .registerTarget( otherAvatarID, *CharacterEquipmentComponent::StaticType(), &equipment, fixture.getConnectionID( 0 ) );
    SW_REQUIRE_TRUE( registration.isActive() );
    SW_EXPECT_LOG( "RemoteCall.Violation" );
    SW_EXPECT_NOT_EQUAL( 0u, HubClientLinkTestAccess::callEquipmentFunction( fixture._arrClient[1], "sortItems", {} ) );
    for ( int32 step = 0; step < 8; ++step )
    {
        fixture._cluster.step();
        (void)fixture._serverRouter.poll( *fixture._pServerPeers ); // 서버만 — 끊긴 클라이언트 쪽 사건은 이 테스트가 보지 않는다
    }
    SW_EXPECT_EQUAL( uint64{ 1 }, readRemoteCallStats( fixture._server )._violationCount );
    SW_EXPECT_EQUAL( uint64{ 0 }, readRemoteCallStats( fixture._server )._invokedCount );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( otherID ) != NetConnectionState::Connected );
}

/** @brief [HubNetSessionTest] 접속하지 않은 아바타나 남의 연결로는 가방을 올리지 않는다 */
SW_TEST_CASE( HubNetSessionTest, EquipmentOfAnotherConnectionIsNotRegistered )
{
    HubLinkTestFixture fixture( 2 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    GameObject                  pawnObject;
    CharacterEquipmentComponent equipment{ pawnObject };
    SW_EXPECT_LOG( "Hub.BagWithoutPlayer" );
    SW_EXPECT_FALSE( fixture._server.registerEquipment( fixture._arrClient[1].getPlayerController()._avatarID, fixture.getConnectionID( 0 ), equipment ).isActive() );
}

/** @brief [HubNetSessionTest] 클라이언트의 가방 명령은 서버의 가방만 바꾸고, 바뀐 가방과 결과(거절 포함)는 그 주인에게만 돌아온다 */
SW_TEST_CASE( HubNetSessionTest, BagStateAndResultsReachOnlyTheOwner )
{
    ManualClock        callClock{ MonotonicMilliseconds{ 0 } };
    HubLinkTestFixture fixture( 2 );
    HubBagTestWorld    world;
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    test::ReflectedFieldRead::edit<RemoteCallServer>( fixture._server, "_remoteCalls" ).setClock( callClock ); // 버킷이 다시 차지 않는다
    CharacterEquipmentComponent& ownBag   = world.makeEquipment( "OwnBag" );
    CharacterEquipmentComponent& otherBag = world.makeEquipment( "OtherBag" );
    fixture._arrClient[0].bindBag( ownBag );
    fixture._arrClient[1].bindBag( otherBag );
    fixture.run( fixture._server, 0.5f );
    CharacterEquipmentComponent& serverBag = world.makeEquipment( "ServerPawn" );
    serverBag.holdRemoteTarget( fixture._server.registerEquipment( fixture._arrClient[0].getPlayerController()._avatarID, fixture.getConnectionID( 0 ), serverBag ) );
    SW_REQUIRE_TRUE( serverBag.receiveItem( kPotion, 3 ) == ItemGrantResult::Granted );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( 3, ownBag.countItem( kPotion ) );

    // 보낸 명령은 여기 가방을 바꾸지 않는다. 답이 와야 바뀐다.
    SW_EXPECT_FALSE( ownBag.splitItem( 0, 1 ).has_value() );
    SW_EXPECT_EQUAL( 1, CharacterEquipmentComponentTestAccess::countUsedBagSlots( ownBag ) );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( 2, CharacterEquipmentComponentTestAccess::countUsedBagSlots( serverBag ) );
    SW_EXPECT_EQUAL( 2, CharacterEquipmentComponentTestAccess::countUsedBagSlots( ownBag ) );
    SW_EXPECT_EQUAL( 1u, ownBag.getLastReport()._count );
    SW_EXPECT_TRUE( ownBag.getLastReport()._result == InventoryCommandResult::Ok );

    // 규칙의 거절은 서버가 판정한 값 그대로 온다.
    SW_EXPECT_FALSE( ownBag.splitItem( 5, 1 ).has_value() );
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_EQUAL( 2u, ownBag.getLastReport()._count );
    SW_EXPECT_TRUE( ownBag.getLastReport()._result == serverBag.getLastReport()._result );
    SW_EXPECT_TRUE( ownBag.getLastReport()._result != InventoryCommandResult::Ok );

    // 호출률 상한(2)을 넘은 셋째 정렬은 몸이 불리지 않는다. 그 거절도 화면이 읽는 결과로 온다.
    SW_EXPECT_LOG( "Hub.CallRejected" );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_FALSE( ownBag.sortItems().has_value() );
    }
    fixture.run( fixture._server, 0.2f );
    SW_EXPECT_TRUE( serverBag.getLastReport()._result == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( ownBag.getLastReport()._result == InventoryCommandResult::Refused );

    SW_EXPECT_EQUAL( 0, CharacterEquipmentComponentTestAccess::countUsedBagSlots( otherBag ) );
    SW_EXPECT_EQUAL( 0u, otherBag.getLastReport()._count );

    // 링크가 내려가면 가방은 다시 이 프로세스의 것이다.
    fixture._arrClient[0].shutdown();
    SW_EXPECT_FALSE( ownBag.isRemote() );
}

/** @brief [HubNetSessionTest] 결함: 가방 상태가 32 KB 를 넘으면 저장도 전송도 하지 않아, 칸이 많은 가방의 주인은 옛 가방을 봤다 */
SW_TEST_CASE( HubNetSessionTest, BagPastTheOldByteCapReachesTheOwner )
{
    constexpr int32    kSlotCount = 2000;
    HubLinkTestFixture fixture( 1 );
    HubBagTestWorld    world;
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    CharacterEquipmentComponent& ownBag = world.makeEquipment( "OwnBag", 1, kSlotCount );
    fixture._arrClient[0].bindBag( ownBag );
    fixture.run( fixture._server, 0.5f );
    const uint32                 avatarID  = fixture._arrClient[0].getPlayerController()._avatarID;
    CharacterEquipmentComponent& serverBag = world.makeEquipment( "ServerPawn", 1, kSlotCount );
    serverBag.holdRemoteTarget( fixture._server.registerEquipment( avatarID, fixture.getConnectionID( 0 ), serverBag ) );
    SW_REQUIRE_TRUE( serverBag.receiveItem( kPotion, kSlotCount * 10 ) == ItemGrantResult::Granted ); // 겹침 10 이라 칸이 모두 찬다
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( serverBag.writeOwnerState( bytes ) );
    SW_REQUIRE_TRUE( bytes.size() > size_t{ 32 * 1024 } );
    fixture.run( fixture._server, 3.0f );
    SW_EXPECT_EQUAL( kSlotCount * 10, ownBag.countItem( kPotion ) );
    SW_EXPECT_TRUE( HubServerLinkTestAccess::getWorld( fixture._server ).findAvatar( avatarID )->_profile._bag.size() > size_t{ 32 * 1024 } );
    SW_EXPECT_EQUAL( 1, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
}

/** @brief [HubNetSessionTest] 접속이 끝날 때 가방을 저장하고, 같은 계정이 다시 들면 새 폰의 가방으로 돌아온다. 마지막 틱 뒤에 얻은 것도 남는다 */
SW_TEST_CASE( HubNetSessionTest, BagSurvivesReconnect )
{
    HubLinkTestFixture fixture( 1 );
    HubBagTestWorld    world;
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    const HubPlayerController&   agent        = fixture._arrClient[0].getPlayerController();
    const int32                  connectionID = fixture.getConnectionID( 0 );
    CharacterEquipmentComponent& firstPawn    = world.makeEquipment( "FirstPawn" );
    firstPawn.holdRemoteTarget( fixture._server.registerEquipment( agent._avatarID, connectionID, firstPawn ) );
    SW_REQUIRE_TRUE( firstPawn.receiveItem( kPotion, 3 ) == ItemGrantResult::Granted ); // 서버가 한 번도 돌지 않은 채 끊긴다
    HubServerLinkTestAccess::onConnectionClosed( fixture._server, connectionID, NetDisconnectReason::Remote );
    firstPawn.holdRemoteTarget( Subscription{} );

    HubServerLinkTestAccess::acceptConnection( fixture._server, connectionID, 1000 );
    fixture.run( fixture._server, 0.3f );
    CharacterEquipmentComponent& secondPawn = world.makeEquipment( "SecondPawn" );
    secondPawn.holdRemoteTarget( fixture._server.registerEquipment( agent._avatarID, connectionID, secondPawn ) );
    SW_EXPECT_EQUAL( 3, secondPawn.countItem( kPotion ) );
    fixture.run( fixture._server, 0.1f );
    SW_EXPECT_EQUAL( 1, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
}

/** @brief [HubNetSessionTest] 읽지 못하는 저장된 가방은 빈 가방으로 덮지 않고 그 접속을 끊는다 */
SW_TEST_CASE( HubNetSessionTest, UnreadableBagIsKeptAndTheSessionEnds )
{
    HubLinkTestFixture fixture( 1 );
    HubBagTestWorld    world;
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    const uint32        avatarID     = fixture._arrClient[0].getPlayerController()._avatarID;
    const int32         connectionID = fixture.getConnectionID( 0 );
    const vector<uint8> broken{ uint8{ 0xFF }, uint8{ 0xFF }, uint8{ 0xFF } };
    HubServerLinkTestAccess::getWorld( fixture._server ).setAvatarBag( avatarID, broken );
    CharacterEquipmentComponent& pawn = world.makeEquipment( "Pawn" );
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    SW_EXPECT_LOG( "Hub.BagUnreadable" );
    pawn.holdRemoteTarget( fixture._server.registerEquipment( avatarID, connectionID, pawn ) );
    fixture._server.update( 1.0f / 60.0f );
    SW_EXPECT_EQUAL( 0, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( connectionID ) != NetConnectionState::Connected );

    // 저장소에는 읽지 못한 바이트가 그대로 있다.
    vector<HubProfileLoad> listLoad;
    HubProfileStore        reader;
    (void)fixture._store.pollCompletions();
    reader.linkStoreSource( makeStoreSource( fixture._store ) );
    reader.requestLoad( 1000 );
    (void)fixture._store.pollCompletions();
    reader.poll( listLoad );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLoad.size() );
    SW_EXPECT_TRUE( listLoad[0]._profile._bag == broken );
}

/** @brief [HubNetSessionTest] 버린 아이템은 버린 사람의 진행과 한 트랜잭션으로 저장되고, 서버를 다시 세우면 바닥에 다시 선다. 주우면 레코드에서도 사라진다 */
SW_TEST_CASE( HubNetSessionTest, DroppedItemIsSavedWithTheBagAndSurvivesRestart )
{
    HubGroundTestServer test;
    const uint64        commitCount = MemoryServiceDatabaseTestAccess::getCommitCount( test._fixture._database );
    SW_REQUIRE_TRUE( test._pPawn->dropItem( 0, 3 ) == InventoryCommandResult::Ok );
    SW_REQUIRE_EQUAL( 3, test.countGroundPotions() );
    test._fixture.run( test._fixture._server, 0.1f );
    SW_EXPECT_EQUAL( commitCount + 1, MemoryServiceDatabaseTestAccess::getCommitCount( test._fixture._database ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, test.readStoredGround()._listItem.size() );

    // 같은 씬에서 서버만 다시 선다 — 씬에 남은 것과 레코드가 겹치지 않는다
    test._fixture._server.shutdown();
    test._pPawn->holdRemoteTarget( Subscription{} );
    HubServerLink restarted;
    SW_REQUIRE_TRUE( test._fixture.startServer( restarted, *test._world._pManager ) );
    SW_EXPECT_EQUAL( 0, test.countGroundPotions() );
    test._fixture.run( restarted, 0.5f );
    SW_EXPECT_EQUAL( 3, test.countGroundPotions() );
    CharacterEquipmentComponent& pawn = test.makePawn( "Again", restarted );
    SW_EXPECT_EQUAL( 0, pawn.countItem( kPotion ) );

    PickupComponent* pPickup = nullptr;
    for ( PickupComponent* const pFound : test._world._pManager->getComponentRegistry().getAll<PickupComponent>() )
    {
        if ( pFound->getOwner().isDestroyed() == false )
            pPickup = pFound;
    }
    SW_REQUIRE_NOT_NULL( pPickup );
    test._fixture.run( restarted, 0.1f );
    SW_REQUIRE_TRUE( pawn.pickUpItem( pPickup->getOwner().getName().view() ) == InventoryCommandResult::Ok );
    test._fixture.run( restarted, 0.1f );
    SW_EXPECT_EQUAL( 3, pawn.countItem( kPotion ) );
    SW_EXPECT_TRUE( test.readStoredGround()._listItem.empty() );
    restarted.shutdown();
}

/** @brief [HubNetSessionTest] 짐승의 전리품은 그 자리의 바닥에 떨어지고 버섯은 캔 사람의 가방에 든다. 가방이 차면 버섯도 바닥에 놓인다. 모두 저장된다 */
SW_TEST_CASE( HubNetSessionTest, FelledAndGatheredGiveItems )
{
    HubGroundTestServer test( true );
    test._fixture.defeat( test._fixture._server, 0, kNearCreatureID );
    SW_EXPECT_EQUAL( 2, test.countGroundPotions() );
    SW_EXPECT_EQUAL( 3, test._pPawn->countItem( kPotion ) );
    const HubGroundRecord ground = test.readStoredGround();
    SW_REQUIRE_EQUAL( size_t{ 1 }, ground._listItem.size() );
    SW_EXPECT_NEAR( 2.0, ground._listItem[0]._position._x, 1e-3 );

    SW_EXPECT_NOT_EQUAL( 0u, test._fixture._arrClient[0].callServerFunction( "gatherHerb", { ReflectedValue::make( kNearHerbID ) } ) );
    test._fixture.run( test._fixture._server, 0.2f );
    SW_EXPECT_EQUAL( 4, test._pPawn->countItem( kPotion ) );
    SW_EXPECT_EQUAL( 2, test.countGroundPotions() );

    while ( test._pPawn->receiveItem( kPotion, 1 ) == ItemGrantResult::Granted )
    {
    }
    const int32 fullCount = test._pPawn->countItem( kPotion );
    test._fixture.run( test._fixture._server, 5.2f ); // 버섯이 다시 난다
    SW_EXPECT_NOT_EQUAL( 0u, test._fixture._arrClient[0].callServerFunction( "gatherHerb", { ReflectedValue::make( kNearHerbID ) } ) );
    test._fixture.run( test._fixture._server, 0.2f );
    SW_EXPECT_EQUAL( fullCount, test._pPawn->countItem( kPotion ) );
    SW_EXPECT_EQUAL( 3, test.countGroundPotions() );
    SW_EXPECT_EQUAL( size_t{ 2 }, test.readStoredGround()._listItem.size() );
}

/** @brief [HubNetSessionTest] 규칙이 적은 전리품 표를 찾지 못하면 서버를 세우지 않는다 — 아이템 없이 조용히 돌지 않는다 */
SW_TEST_CASE( HubNetSessionTest, ServerWithoutItsLootTableDoesNotStart )
{
    HubLinkTestFixture fixture( 1 );
    HubRules           rules = makeHubLinkTestRules();
    rules._listPlacement[0]._lootTable = hashed_string( "missing" );
    SW_EXPECT_LOG( "Hub.LootMissing" );
    SW_EXPECT_FALSE( fixture.startServer( fixture._server, fixture._emptyScene, rules ) );
}

/** @brief [HubNetSessionTest] 버리기의 저장이 지면 바닥의 것을 거두고 그 사람을 끊는다 — 저장된 가방의 물약이 바닥과 함께 둘이 되지 않는다 */
SW_TEST_CASE( HubNetSessionTest, FailedDropReturnsToTheStoredBag )
{
    HubGroundTestServer test;
    const int32         connectionID = test._fixture.getConnectionID( 0 );
    MemoryServiceDatabaseTestAccess::armFault( test._fixture._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_LOG( "Hub.GroundSaveFailed" );
    SW_EXPECT_LOG( "Hub.ProfileSaveUnread" );
    SW_REQUIRE_TRUE( test._pPawn->dropItem( 0, 3 ) == InventoryCommandResult::Ok );
    for ( int32 step = 0; step < 8; ++step )
    {
        test._fixture._cluster.step();
        (void)test._fixture._serverRouter.poll( *test._fixture._pServerPeers ); // 서버만 — 끊긴 클라이언트 쪽 사건은 이 테스트가 보지 않는다
        (void)test._fixture._store.pollCompletions();
        test._fixture._server.update( 1.0f / 60.0f );
        test._fixture._server.updateGroundItems();
    }
    SW_EXPECT_EQUAL( 0, test.countGroundPotions() );
    SW_EXPECT_TRUE( test.readStoredGround()._listItem.empty() );
    SW_EXPECT_EQUAL( 0, HubServerLinkTestAccess::getOnlineCount( test._fixture._server ) );
    SW_EXPECT_TRUE( test._fixture._cluster.getServer().getConnectionState( connectionID ) != NetConnectionState::Connected );

    vector<HubProfileLoad> listLoad;
    HubProfileStore        reader;
    reader.linkStoreSource( makeStoreSource( test._fixture._store ) );
    reader.requestLoad( 1000 );
    (void)test._fixture._store.pollCompletions();
    reader.poll( listLoad );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLoad.size() );
    CharacterEquipmentComponent& stored = test._world.makeEquipment( "Stored" );
    stored.getDeferredStateRestore().receive( stored, std::move( listLoad[0]._profile._bag ) );
    SW_EXPECT_EQUAL( 3, stored.countItem( kPotion ) );
}

/** @brief [HubNetSessionTest] 수명이 지난 바닥의 아이템은 서버가 다시 서도 남지 않고 레코드에서도 빠진다 */
SW_TEST_CASE( HubNetSessionTest, ExpiredGroundItemIsRemoved )
{
    HubGroundTestServer test;
    SW_REQUIRE_TRUE( test._pPawn->dropItem( 0, 3 ) == InventoryCommandResult::Ok );
    test._fixture._server.shutdown();
    uint64          version = 0;
    HubGroundRecord ground  = test.readStoredGround( &version );
    SW_REQUIRE_EQUAL( size_t{ 1 }, ground._listItem.size() ); // 내리며 저장했다
    ground._listItem[0]._dropped = UnixMilliseconds{ 1 };
    ServiceTransaction transaction;
    transaction.put( HubProfileStore::getGroundTable(), HubGroundTestServer::kGroundKey, ground, version );
    SW_REQUIRE_TRUE( ServiceCommitRunner::commitOnce( test._fixture._database, transaction ) == ServiceStoreResult::Ok );

    HubServerLink restarted;
    SW_REQUIRE_TRUE( test._fixture.startServer( restarted, *test._world._pManager ) );
    test._fixture.run( restarted, 0.5f );
    SW_EXPECT_EQUAL( 0, test.countGroundPotions() );
    SW_EXPECT_TRUE( test.readStoredGround()._listItem.empty() );
    restarted.shutdown();
}

/** @brief [HubNetSessionTest] 주인에게 보내는 상태에는 강화 난수가 없다. 시드가 다른 두 가방의 저장 바이트는 다르고 보내는 바이트는 같다 */
SW_TEST_CASE( HubNetSessionTest, OwnerStateHidesTheEnhanceRandom )
{
    HubBagTestWorld              world;
    CharacterEquipmentComponent& first  = world.makeEquipment( "First", 1 );
    CharacterEquipmentComponent& second = world.makeEquipment( "Second", 2 );
    vector<uint8>                firstBytes;
    vector<uint8>                secondBytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( first, firstBytes ) && StateIO::writeBytes( second, secondBytes ) );
    SW_EXPECT_TRUE( firstBytes != secondBytes );
    vector<uint8> firstSent;
    vector<uint8> secondSent;
    SW_REQUIRE_TRUE( first.writeOwnerState( firstSent ) && second.writeOwnerState( secondSent ) );
    SW_EXPECT_TRUE( firstSent == secondSent );
    vector<uint8> afterBytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( first, afterBytes ) );
    SW_EXPECT_TRUE( firstBytes == afterBytes ); // 보낸 뒤에도 서버의 난수는 그대로다
}

/** @brief [HubNetSessionTest] 접속이 끝나면 진행을 저장하고, 같은 계정이 다시 들면(서버를 다시 세워도) 그 진행을 읽는다. */
SW_TEST_CASE( HubNetSessionTest, ProgressSurvivesReconnectAndServerRestart )
{
    HubLinkTestFixture fixture( 1 );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) );
    fixture.run( fixture._server, 0.5f );
    fixture.defeat( fixture._server, 0, kNearCreatureID );
    const HubPlayerController& agent = fixture._arrClient[0].getPlayerController();
    SW_REQUIRE_EQUAL( 60, agent._shownExperience );
    const uint32 firstAvatarID = agent._avatarID;

    // 재접속: 연결이 닫혀 저장되고, 같은 연결 번호로 다시 든다.
    const int32 connectionID = fixture.getConnectionID( 0 );
    HubServerLinkTestAccess::onConnectionClosed( fixture._server, connectionID, NetDisconnectReason::Remote );
    SW_EXPECT_EQUAL( 0, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
    HubServerLinkTestAccess::acceptConnection( fixture._server, connectionID, 1000 );
    fixture.run( fixture._server, 0.3f );
    SW_EXPECT_NOT_EQUAL( firstAvatarID, agent._avatarID );
    SW_EXPECT_EQUAL( 60, agent._shownExperience );
    SW_EXPECT_EQUAL( 5, agent._shownCoins );
    SW_EXPECT_TRUE( HubProfileStoreTestAccess::getSavedCount( HubServerLinkTestAccess::getProfiles( fixture._server ) ) >= uint64{ 1 } );

    // 서버 재시작: 내리며 저장하고, 새 서버가 같은 저장소에서 읽는다.
    fixture._server.shutdown();
    HubServerLink restarted;
    SW_REQUIRE_TRUE( fixture.startServer( restarted ) );
    fixture.run( restarted, 0.3f );
    SW_EXPECT_EQUAL( uint64{ 1 }, HubServerLinkTestAccess::getStats( restarted )._admittedCount );
    SW_EXPECT_EQUAL( 60, agent._shownExperience );
    SW_EXPECT_EQUAL( 1, agent._shownDefeatCount );
    restarted.shutdown();
}

/** @brief [HubNetSessionTest] 주체(티켓의 계정)가 없는 연결은 경고하고 끊는다 — 계정이 있는 연결은 그대로 든다. */
SW_TEST_CASE( HubNetSessionTest, ConnectionWithoutAccountIsDisconnected )
{
    HubLinkTestFixture fixture( 2 );
    const int32    accountConnectionID = fixture.getConnectionID( 0 );
    const int32    guestConnectionID   = fixture.getConnectionID( 1 );
    fixture._pServerPeers->setAccount( guestConnectionID, 0 );
    SW_EXPECT_LOG( "Hub.NoAccount" );
    SW_REQUIRE_TRUE( fixture.startServer( fixture._server ) ); // 붙어 있던 연결을 들인다
    for ( int32 step = 0; step < 8; ++step )
    {
        fixture._cluster.step();
        (void)fixture._serverRouter.poll( *fixture._pServerPeers ); // 서버만 — 끊긴 클라이언트 쪽 사건은 이 테스트가 보지 않는다
        (void)fixture._store.pollCompletions();
        fixture._server.update( 1.0f / 60.0f );
    }
    SW_EXPECT_EQUAL( uint64{ 1 }, HubServerLinkTestAccess::getStats( fixture._server )._refusedCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, HubServerLinkTestAccess::getStats( fixture._server )._admittedCount );
    SW_EXPECT_EQUAL( 1, HubServerLinkTestAccess::getOnlineCount( fixture._server ) );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( guestConnectionID ) != NetConnectionState::Connected );
    SW_EXPECT_TRUE( fixture._cluster.getServer().getConnectionState( accountConnectionID ) == NetConnectionState::Connected );
}

SW_TEST_FILE_END()
