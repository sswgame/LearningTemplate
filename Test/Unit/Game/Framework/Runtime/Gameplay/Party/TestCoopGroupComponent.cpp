// CoopGroupComponentTest — 협동 파티 자리 · 요청 권한 · 전리품 · 진행 나눔 · 대신 조종 · 세이브 · 편성 메시지(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/File/FileUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/IInteractionAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CompanionAIControllerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyNetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Character/ScopedCharacterCatalog.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestCoopGroupComponent )

using namespace sw;

namespace
{
    /** @struct RaisingComponentTestAccess @brief `RaisingComponent` 의 비공개 값을 테스트에 엽니다. */
    struct RaisingComponentTestAccess
    {
        static constexpr const utf8* kGenerationField = "_generation";

        static int32 getGeneration( const RaisingComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kGenerationField ); }
    };

    /** @struct PartyComponentTestAccess @brief `PartyComponent` 의 비공개 값을 테스트에 엽니다. */
    struct PartyComponentTestAccess
    {
        static optional<PartyOrder> findOrder( const PartyComponent& self, const hashed_string& id )
        {
            const PartyMember* pMember = self.findMember( id );
            if ( pMember == nullptr )
                return nullopt;
            return pMember->_order;
        }
    };

    /** @struct CoopGroupComponentTestAccess @brief `CoopGroupComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CoopGroupComponentTestAccess
    {
        static constexpr const utf8* kFindPlayerHandle = "findPlayerHandle";

        static GameObjectHandle findPlayerHandle( const CoopGroupComponent& self, uint32 seat ) { return test::ReflectedMethod<GameObjectHandle( uint32 )>::call( self, kFindPlayerHandle, seat ); }
    };

    struct CoopTestUtil
    {
        static constexpr const utf8* kCatalogField = "_catalog"; ///< `PartyComponent` 의 영입 카탈로그

        struct Seats
        {
            CoopGroupComponent* _pGroup{ nullptr };
            GameObject*         _arrPlayer[2]{};
            GameObject*         _arrStandIn[2]{};
            PawnComponent*      _arrPawn[2]{};
        };

        /** @brief 동료 "a" 하나를 영입할 수 있는 카탈로그입니다. */
        static AssetRef<CharacterCatalog> writeCatalog( const test::ScopedCharacterCatalog& files )
        {
            return files.write( "coop.characters.xml", test::ScopedCharacterCatalog::makeText( files.makeCharacter( "a", R"(<Recruit type="Companion"/>)" ) ) );
        }

        /** @brief 플레이어 조종자가 폰을 쥔 자리 둘입니다. 두 편성은 @p catalog 에서 영입합니다(비면 영입할 것이 없다). */
        static Seats spawn( GameObjectManager& manager, const AssetRef<CharacterCatalog>& catalog = AssetRef<CharacterCatalog>{} )
        {
            Seats seats;
            seats._pGroup = manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
            vector<CoopSeatDef> listSeat( 2 );
            for ( uint32 index = 0; index < 2; ++index )
            {
                seats._arrPlayer[index]  = manager.createGameObject( hashed_string( index == 0 ? "Player0" : "Player1" ) );
                seats._arrStandIn[index] = manager.createGameObject( hashed_string( index == 0 ? "StandIn0" : "StandIn1" ) );
                GameObject* const pBody  = manager.createGameObject( hashed_string( index == 0 ? "Body0" : "Body1" ) );
                pBody->addComponent<SceneComponent>(); // 표식 요청이 폰 자리에서 거리를 잰다
                seats._arrPawn[index] = pBody->addComponent<PawnComponent>();
                PartyComponent* const pParty                                                      = seats._arrPlayer[index]->addComponent<PartyComponent>();
                test::ReflectedFieldRead::edit<AssetRef<CharacterCatalog>>( *pParty, kCatalogField ) = catalog;
                seats._arrPlayer[index]->addComponent<PlayerControllerComponent>();
                seats._arrStandIn[index]->addComponent<PlayerControllerComponent>();
                listSeat[index]._player       = seats._arrPlayer[index]->getHandle();
                listSeat[index]._aiController = seats._arrStandIn[index]->getHandle();
            }
            test::ReflectedFieldRead::edit<vector<CoopSeatDef>>( *seats._pGroup, "_listSeatDef" ) = std::move( listSeat );
            manager.beginPlay();
            for ( uint32 index = 0; index < 2; ++index )
            {
                seats._arrPlayer[index]->getComponent<PlayerControllerComponent>()->possess( *seats._arrPawn[index] );
            }
            return seats;
        }
    };
    using Util = CoopTestUtil;

    /** @brief 동료 조종자의 감각을 직접 부르는 창구입니다. */
    struct CompanionSenseTestComponent : CompanionAIControllerComponent
    {
        explicit CompanionSenseTestComponent( GameObject& owner )
            : CompanionAIControllerComponent{ owner }
        {
        }
        using CompanionAIControllerComponent::updateBlackboard;
    };

    /** @brief 서버 월드 하나와 클라이언트 월드 하나를 가짜 상대로 잇습니다. 클라이언트는 서버의 연결 `_clientID` 입니다. */
    struct CoopNetFixture
    {
        static constexpr uint8 kGeneration = 1;

        test::ScopedCharacterCatalog _files{};
        GameObjectManager       _serverManager{};
        GameObjectManager       _clientManager{};
        Util::Seats             _serverSeats;
        Util::Seats             _clientSeats;
        SceneNetLinkTestBinding _clientLink;
        test::FakeNetPeers      _serverPeers{ NetPeerRole::Server };
        test::FakeNetPeers      _clientPeers{ NetPeerRole::Client };
        PartyReplicationServer  _server{};
        PartyReplicationClient  _client{};
        int32                   _clientID{ 0 };

        CoopNetFixture()
            : _serverSeats{ Util::spawn( _serverManager, Util::writeCatalog( _files ) ) }
            , _clientSeats{ Util::spawn( _clientManager, Util::writeCatalog( _files ) ) }
            , _clientLink{ _clientManager, NetPeerRole::Client }
        {
            _serverPeers.setWorldGeneration( kGeneration );
            _clientPeers.setWorldGeneration( kGeneration );
            _clientPeers.connect( 0 );
            _server.initialize( &_serverPeers );
            _client.initialize( &_clientPeers );
        }

        void enter( int32 connectionID, uint64 principal )
        {
            _serverPeers.connectInWorld( connectionID, principal );
            _server.onPeerEnteredWorld( connectionID );
        }

        /** @brief 서버가 한 번 돌고 클라이언트 몫의 상태를 넘깁니다. 서버가 보낸 연결 번호들을 돌려줍니다. */
        vector<int32> updateServer()
        {
            _server.update( *_serverSeats._pGroup );
            vector<int32> listTarget;
            for ( const test::FakeNetPeers::Sent& sent : _serverPeers.takeSent() )
            {
                listTarget.push_back( sent._connectionID );
                if ( sent._connectionID == _clientID )
                    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( _client, 0, sent._bytes, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
            }
            _client.update( *_clientSeats._pGroup );
            return listTarget;
        }

        /** @brief 클라이언트가 보낸 요청을 연결 @p connectionID 의 것으로 서버에 넘깁니다. */
        void deliverCommands( int32 connectionID )
        {
            for ( const test::FakeNetPeers::Sent& sent : _clientPeers.takeSent() )
            {
                (void)test::NetTestUtil::dispatchTo( _server, connectionID, sent._bytes, NetChannelType::ReliableOrdered );
            }
        }

        /** @brief @p player 에 "run"(힘 +5) 하나를 하는 육성 대상을 답니다. 정의는 접속이 세운 플레이어처럼 다른 대상에서 옮긴다. */
        static RaisingComponent* addRaising( GameObjectManager& manager, GameObject& player )
        {
            RaisingActivityDef run;
            run._id = hashed_string( "run" );
            run._listGain.push_back( RaisingGain{ hashed_string( "stamina" ), 5 } );
            RaisingComponent* const pLeader = manager.createGameObject( hashed_string( "Leader" ) )->addComponent<RaisingComponent>();
            test::ReflectedFieldRead::edit<vector<RaisingActivityDef>>( *pLeader, "_listActivity" ).push_back( run );
            test::ReflectedFieldRead::write( *pLeader, "_inheritPartner", hashed_string( "Leader" ) );
            RaisingComponent* const pRaising = player.addComponent<RaisingComponent>();
            manager.mergePendingAdds();
            pRaising->initializeLike( *pLeader );
            return pRaising;
        }

        void submitRecruit( const utf8* pMemberName )
        {
            PartyCommand command;
            command._type     = PartyCommandType::Recruit;
            command._memberID = hashed_string( pMemberName );
            SW_EXPECT_TRUE( _clientSeats._pGroup->findParty( 0 )->submit( command ) );
            _client.update( *_clientSeats._pGroup );
        }
    };

    /** @brief 씬의 플레이어가 자리 0, 접속이 프리팹으로 세우는 플레이어가 자리 1 · 2 인 협동 파티를 활성 씬에 세웁니다. 자리 0 의 일지 · 가방은 디렉터처럼 테스트가 엽니다. */
    struct CoopSaveFixture
    {
        static constexpr const utf8* kPrefab =
            R"(<Prefab formatVersion="0" name="CoopPlayer"><GameObject _schemaVersion="0" _name="CoopPlayer" _bActive="true"><_listComponent>)"
            R"(<QuestLogComponent _localID="1" _componentName="QuestLogComponent" _bActive="true" />)"
            R"(<InventoryComponent _localID="2" _componentName="InventoryComponent" _bActive="true" />)"
            R"(</_listComponent></GameObject></Prefab>)";

        test::ScopedScratchDomain _domain{};
        QuestCatalog              _quests{};
        ItemCatalog               _items{};
        EventDispatcherSubsystem  _dispatcher{};
        SubsystemCollection       _scope{};
        game::ScopedGameScope     _scopedScope{ _scope };
        GameObjectManager*        _pManager{ nullptr };
        CoopGroupComponent*       _pGroup{ nullptr };

        [[nodiscard]] bool populate()
        {
            const bool bQuests = _quests.loadFromDetachedText(
                R"(<QuestCatalog><Quest id="solo"><Stage id="wait" next="done" time="10"><Objective type="Interact" target="pray"/></Stage><Stage id="done" complete="true"/></Quest></QuestCatalog>)",
                "CoopGroupComponentTest" );
            const bool bItems  = _items.loadFromDetachedText( R"(<ItemCatalog><Item id="gem" name="Gem" category="Loot" maxStack="1" value="1"/></ItemCatalog>)", "CoopGroupComponentTest" );
            const bool bPrefab = FileUtil::writeFile( _domain.makeDiskPath( "coop_player.prefab.xml" ), kPrefab ).has_value();
            const bool bEvents = _scope.registerBorrowed<EventDispatcherSubsystem>( &_dispatcher );
            const bool bReady  = bQuests && bItems && bPrefab && bEvents;
            if ( bReady == false )
                return false;
            SceneSubsystem& scenes = _scope.emplaceSubsystem<SceneSubsystem>();
            if ( scenes.initializeSubsystem() != SubsystemInitResult::Succeeded )
                return false;
            Scene* const pScene = scenes.createEmptyActiveScene( "scenes/coop_save.scene" );
            if ( pScene == nullptr )
                return false;
            pScene->setSourcePath( "scenes/coop_save.scene" );
            _pManager = pScene->getObjectManager();

            GameObject* const pHost = _pManager->createGameObject( hashed_string( "Player0" ) );
            pHost->addComponent<QuestLogComponent>();
            pHost->addComponent<InventoryComponent>();
            _pGroup = _pManager->createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
            vector<CoopSeatDef> listSeat( 3 );
            listSeat[0]._player                                                                      = pHost->getHandle();
            test::ReflectedFieldRead::edit<vector<CoopSeatDef>>( *_pGroup, "_listSeatDef" )          = std::move( listSeat );
            test::ReflectedFieldRead::edit<AssetRef<PrefabAsset>>( *_pGroup, "_playerPrefab" )       = AssetRef<PrefabAsset>( test::ScopedScratchDomain::makeID( "coop_player.prefab.xml" ).str() );
            return openHostState();
        }

        /** @brief 자리 0 의 일지 · 가방을 엽니다. 되살린 세이브면 보관하던 바이트가 적용됩니다. */
        [[nodiscard]] bool openHostState()
        {
            const GameObject* const pHost = _pManager->findGameObjectByName( hashed_string( "Player0" ) );
            if ( pHost == nullptr )
                return false;
            InventoryDesc bagDesc;
            bagDesc._slotCount          = 4;
            const bool bLogRefused      = pHost->getComponent<QuestLogComponent>()->initialize( _quests ) == GameStateInitResult::Refused;
            const bool bBagRefused      = pHost->getComponent<InventoryComponent>()->initialize( _items, bagDesc ) == GameStateInitResult::Refused;
            return bLogRefused == false && bBagRefused == false;
        }

        GameObject* findPlayer( uint32 seat ) const { return _pManager->resolveGameObject( CoopGroupComponentTestAccess::findPlayerHandle( *_pGroup, seat ) ); }

        /** @brief 세이브하고 다른 실행의 것처럼 되살립니다. 오브젝트는 새로 서므로 다시 찾습니다. */
        [[nodiscard]] bool saveAndLoadAsAnotherRun()
        {
            GameStateSnapshot snapshot;
            vector<uint8>     bytes;
            if ( snapshot.beginCapture() == false || snapshot.writeEnvelope( SerializePurpose::SaveGame, nullptr, nullptr, 0.0, vector<uint8>{}, bytes ) == false )
                return false;
            bytes[8] = static_cast<uint8>( bytes[8] ^ 0xFFu ); // 머리의 프로세스 토큰 첫 바이트(형식 머리 4 + 4 바이트 뒤)
            if ( snapshot.readEnvelope( SerializePurpose::SaveGame, nullptr, nullptr, bytes.data(), static_cast<uint32>( bytes.size() ) ).has_value() == false )
                return false;
            _pGroup = CoopGroupComponent::find( *_pManager );
            return _pGroup != nullptr;
        }
    };
} // namespace

/** @brief [CoopGroupComponentTest] 클라이언트의 요청은 서버가 그 연결의 자리에 적용하고, 돌아온 상태는 그 자리를 클라이언트의 자리 0 에 입힌다 */
SW_TEST_CASE( CoopGroupComponentTest, ReplicatesOwnSeatToClient )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    CoopNetFixture fixture;
    fixture._clientID = 2;
    fixture.enter( 1, 100 );
    fixture.enter( 2, 200 );
    SW_EXPECT_TRUE( fixture.updateServer().size() == 2 );

    fixture.submitRecruit( "a" );
    SW_EXPECT_TRUE( static_cast<int32>( ( fixture._clientSeats._pGroup->findParty( 0 ) )->getMembers().size() ) == 0 ); // 클라이언트는 스스로 바꾸지 않는다
    fixture.deliverCommands( 2 );
    SW_EXPECT_TRUE( fixture.updateServer().size() == 2 );
    SW_EXPECT_TRUE( static_cast<int32>( ( fixture._serverSeats._pGroup->findParty( 1 ) )->getMembers().size() ) == 1 );
    SW_EXPECT_TRUE( static_cast<int32>( ( fixture._serverSeats._pGroup->findParty( 0 ) )->getMembers().size() ) == 0 );
    SW_EXPECT_TRUE( static_cast<int32>( ( fixture._clientSeats._pGroup->findParty( 0 ) )->getMembers().size() ) == 1 );
    SW_EXPECT_TRUE( static_cast<int32>( ( fixture._clientSeats._pGroup->findParty( 1 ) )->getMembers().size() ) == 0 );
}

/** @brief [CoopGroupComponentTest] 클라이언트의 육성 요청은 서버가 그 연결의 자리에서 판정하고, 상태는 그 자리의 연결에만 바뀔 때 간다. 정의에 없는 활동은 아무것도 바꾸지 않는다 */
SW_TEST_CASE( CoopGroupComponentTest, RaisingIsJudgedOnTheSeatOfTheRequest )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    const hashed_string stamina( "stamina" );
    CoopNetFixture      fixture;
    fixture._clientID = 2;
    RaisingComponent* const pFirst  = CoopNetFixture::addRaising( fixture._serverManager, *fixture._serverSeats._arrPlayer[0] );
    RaisingComponent* const pSecond = CoopNetFixture::addRaising( fixture._serverManager, *fixture._serverSeats._arrPlayer[1] );
    RaisingComponent* const pLocal  = CoopNetFixture::addRaising( fixture._clientManager, *fixture._clientSeats._arrPlayer[0] );
    fixture.enter( 1, 100 );
    fixture.enter( 2, 200 );
    (void)fixture.updateServer();
    SW_EXPECT_TRUE( fixture.updateServer().empty() ); // 바뀐 것이 없다

    SW_REQUIRE_TRUE( pLocal->submitActivity( hashed_string( "run" ) ) );
    SW_EXPECT_EQUAL( 0, pLocal->findStat( stamina ) ); // 클라이언트는 스스로 판정하지 않는다
    fixture._client.update( *fixture._clientSeats._pGroup );
    fixture.deliverCommands( 2 );
    const vector<int32> listTarget = fixture.updateServer();
    SW_EXPECT_TRUE( listTarget.size() == 1 && listTarget[0] == 2 );
    SW_EXPECT_EQUAL( 0, pFirst->findStat( stamina ) );
    SW_EXPECT_EQUAL( 5, pSecond->findStat( stamina ) );
    SW_EXPECT_EQUAL( 5, pLocal->findStat( stamina ) );
    SW_EXPECT_EQUAL( 1, pLocal->getSlotsLeft() );

    SW_REQUIRE_TRUE( pLocal->submitActivity( hashed_string( "ghost" ) ) );
    fixture._client.update( *fixture._clientSeats._pGroup );
    fixture.deliverCommands( 2 );
    SW_EXPECT_TRUE( fixture.updateServer().empty() );

    SW_REQUIRE_TRUE( pLocal->submitInherit() ); // 상대는 서버의 정의가 정한다: 기르지 않은 대상이라 5 의 25% 와 흩어짐만 남는다
    fixture._client.update( *fixture._clientSeats._pGroup );
    fixture.deliverCommands( 2 );
    SW_EXPECT_TRUE( fixture.updateServer().size() == 1 );
    SW_EXPECT_EQUAL( 1, RaisingComponentTestAccess::getGeneration( *pLocal ) );
    SW_EXPECT_EQUAL( pSecond->findStat( stamina ), pLocal->findStat( stamina ) );
}

/** @brief [CoopGroupComponentTest] 도중에 들어온 연결은 바뀐 것이 없어도 상태를 받는다. 자리 없는 연결의 요청과 정의에 없는 이름은 버린다 */
SW_TEST_CASE( CoopGroupComponentTest, LateJoinerGetsStateAndStrangersAreRejected )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    CoopNetFixture fixture;
    fixture.enter( 1, 100 );
    SW_EXPECT_TRUE( fixture.updateServer().size() == 1 );
    SW_EXPECT_TRUE( fixture.updateServer().empty() );
    fixture.enter( 2, 200 );
    const vector<int32> listTarget = fixture.updateServer();
    SW_EXPECT_TRUE( listTarget.size() == 1 && listTarget[0] == 2 );

    fixture.enter( 3, 300 ); // 자리가 둘뿐이다
    (void)fixture.updateServer();
    fixture.submitRecruit( "a" );
    fixture.deliverCommands( 3 );
    (void)fixture.updateServer();
    fixture.submitRecruit( "ghost" );
    fixture.deliverCommands( 1 );
    (void)fixture.updateServer();
    SW_EXPECT_TRUE( static_cast<int32>( ( fixture._serverSeats._pGroup->findParty( 0 ) )->getMembers().size() ) == 0 );
    SW_EXPECT_TRUE( static_cast<int32>( ( fixture._serverSeats._pGroup->findParty( 1 ) )->getMembers().size() ) == 0 );
}

/** @brief [CoopGroupComponentTest] 상한을 넘는 일원 수 · 표식 수 · 이름 길이는 싣지 못하고, 자리 수를 넘는 자리 번호는 받는 쪽이 거절한다 */
SW_TEST_CASE( CoopGroupComponentTest, BodiesOverLimitAreRejected )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    PartyStateBody crowded;
    crowded._listSeat.resize( 1 );
    crowded._listSeat[0]._listMember.resize( PartyComponent::kMaxMember );
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetStateMessage>>( crowded );
    crowded._listSeat[0]._listMember.emplace_back();
    test::NetBodyTestUtil::expectWriteRefused<PartyNetMessage::Table::MessageOf<PartyNetStateMessage>>( crowded );
    PartyStateBody manySeats;
    manySeats._listSeat.resize( CoopGroupComponent::kMaxSeat + 1 );
    test::NetBodyTestUtil::expectWriteRefused<PartyNetMessage::Table::MessageOf<PartyNetStateMessage>>( manySeats );

    PartyMarkStateBody marks;
    marks._listMark.resize( PartyMarkStateBody::kMaxMark );
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetMarkStateMessage>>( marks );
    marks._listMark.emplace_back();
    test::NetBodyTestUtil::expectWriteRefused<PartyNetMessage::Table::MessageOf<PartyNetMarkStateMessage>>( marks );

    PartyNetCommand command;
    command._memberName.assign( PartyNetCommand::kMaxNameLength, 'a' );
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetCommandMessage>>( command );
    command._memberName.push_back( 'a' );
    test::NetBodyTestUtil::expectWriteRefused<PartyNetMessage::Table::MessageOf<PartyNetCommandMessage>>( command );

    RaisingNetState raising;
    raising._listStat.resize( RaisingNetState::kMaxStat );
    raising._fatigue = RaisingComponent::kMaxFatigue;
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetRaisingStateMessage>>( raising );
    raising._fatigue = RaisingComponent::kMaxFatigue + 1;
    test::NetBodyTestUtil::expectWriteRefused<PartyNetMessage::Table::MessageOf<PartyNetRaisingStateMessage>>( raising );
    raising._fatigue = 0;
    raising._listStat.emplace_back();
    test::NetBodyTestUtil::expectWriteRefused<PartyNetMessage::Table::MessageOf<PartyNetRaisingStateMessage>>( raising );

    RaisingNetRequest request;
    request._activityName.assign( RaisingNetRequest::kMaxNameLength, 'a' );
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetRaisingRequestMessage>>( request );
    request._activityName.push_back( 'a' );
    test::NetBodyTestUtil::expectWriteRefused<PartyNetMessage::Table::MessageOf<PartyNetRaisingRequestMessage>>( request );

    PartyStateBody farSeat;
    farSeat._ownSeat = CoopGroupComponent::kMaxSeat;
    PartyReplicationClient client;
    SW_EXPECT_TRUE( client.receive( NetMessageKey<PartyNetStateMessage>{}, NetMessageContext{}, farSeat ) == NetHandleResult::Malformed );
}

/** @brief [CoopGroupComponentTest] 표식은 서버가 판정해 자리에 세우고 자리에 앉은 연결에만 보낸다(셋째 연결은 받지 못한다). 닿지 않는 자리의 요청은 버리고, Move 는 그 자리의 동료를 보낸다 */
SW_TEST_CASE( CoopGroupComponentTest, TeamMarksReachOnlySeatedConnections )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    CoopNetFixture fixture;
    fixture._clientID = 1;
    fixture.enter( 1, 100 );
    fixture.enter( 2, 200 );
    fixture.enter( 3, 300 ); // 자리가 둘뿐이다
    (void)fixture.updateServer();
    PartyCommand recruit;
    recruit._type     = PartyCommandType::Recruit;
    recruit._memberID = hashed_string( "a" );
    SW_REQUIRE_TRUE( fixture._serverSeats._pGroup->executeFrom( 1, recruit ) );
    (void)fixture.updateServer();

    fixture._clientSeats._pGroup->submitMark( PingType::Move, float3{ 2.0f, 0.0f, 0.0f } );
    fixture._client.update( *fixture._clientSeats._pGroup );
    fixture.deliverCommands( 1 );
    (void)fixture.updateServer();
    SW_EXPECT_TRUE( fixture._serverSeats._pGroup->collectMarks().size() == 1 );
    SW_EXPECT_TRUE( fixture._clientSeats._pGroup->getReplicatedMarks().size() == 1 );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *fixture._serverSeats._pGroup->findParty( 0 ), hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Wait ) );

    SW_EXPECT_FALSE( fixture._serverSeats._pGroup->placePing( 3, PingType::Danger, float3{} ) );
    SW_EXPECT_FALSE( fixture._serverSeats._pGroup->placePing( 2, PingType::Danger, float3{ 1000.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( fixture._serverSeats._pGroup->placePing( 2, PingType::Danger, float3{} ) );
    SW_EXPECT_FALSE( fixture._serverSeats._pGroup->placePing( 2, PingType::Help, float3{} ) ); // 도배 제한

    // 편성은 그대로라 이번에 나가는 것은 표식뿐이고, 자리 없는 셋째 연결은 받지 않는다
    const vector<int32> listTarget = fixture.updateServer();
    SW_EXPECT_TRUE( listTarget.size() == 2 && VectorUtil::contains( listTarget, 3 ) == false );
}

/** @brief [CoopGroupComponentTest] 호스트의 표식은 자리에 앉은 연결에 가고, 대상이 움직인 것만으로는 다시 보내지 않는다 */
SW_TEST_CASE( CoopGroupComponentTest, HostMarksReachSeatedConnections )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    CoopNetFixture fixture;
    fixture._clientID = 1;
    fixture.enter( 1, 100 );
    (void)fixture.updateServer();
    GameObject* const pFoe = fixture._serverManager.createGameObject( hashed_string( "Foe" ) );
    pFoe->addComponent<SceneComponent>();
    fixture._serverManager.mergePendingAdds();

    fixture._serverSeats._pGroup->setHostMarks( { CoopPing{ float3{ 3.0f, 0.0f, 0.0f }, PingType::Enemy, pFoe->getHandle() } } );
    const vector<int32> listTarget = fixture.updateServer();
    SW_EXPECT_TRUE( VectorUtil::contains( listTarget, 1 ) );
    SW_REQUIRE_TRUE( fixture._clientSeats._pGroup->getReplicatedMarks().size() == 1 );
    SW_EXPECT_NEAR( 3.0f, fixture._clientSeats._pGroup->getReplicatedMarks()[0]._position._x, 0.01f );

    fixture._serverSeats._pGroup->setHostMarks( { CoopPing{ float3{ 4.0f, 0.0f, 0.0f }, PingType::Enemy, pFoe->getHandle() } } );
    SW_EXPECT_TRUE( fixture.updateServer().empty() );
}

/** @brief [CoopGroupComponentTest] 요청의 대상은 두 월드를 씬 번호로 잇고 동료에게 공격 · 따라와를 내린다. 서버가 모르는 번호와 태그할 수 없는 대상은 버린다 */
SW_TEST_CASE( CoopGroupComponentTest, TaggedMarkCarriesTargetAndCommandsAllies )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    CoopNetFixture fixture;
    fixture._clientID = 1;
    fixture.enter( 1, 100 );
    fixture.enter( 2, 200 );
    (void)fixture.updateServer();
    PartyCommand recruit;
    recruit._type     = PartyCommandType::Recruit;
    recruit._memberID = hashed_string( "a" );
    SW_REQUIRE_TRUE( fixture._serverSeats._pGroup->executeFrom( 1, recruit ) );
    SW_REQUIRE_TRUE( fixture._serverSeats._pGroup->executeFrom( 2, recruit ) );

    const auto spawnFighter = []( GameObjectManager& manager, const utf8* pName )
    {
        GameObject* const pObject = manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>();
        pObject->addComponent<AbilitySystemComponent>();
        return pObject;
    };
    GameObject* const pServerFoe   = spawnFighter( fixture._serverManager, "Foe" );
    GameObject* const pClientFoe   = spawnFighter( fixture._clientManager, "Foe" );
    GameObject* const pClientGhost = spawnFighter( fixture._clientManager, "Ghost" ); // 서버에 없다
    fixture._serverManager.mergePendingAdds();
    fixture._clientManager.mergePendingAdds();
    fixture._serverManager.getSubsystem<NetObjectTableSubsystem>().captureGameObjects( SceneIterationTestAccess::getKey() );
    fixture._clientManager.getSubsystem<NetObjectTableSubsystem>().captureGameObjects( SceneIterationTestAccess::getKey() );

    fixture._clientSeats._pGroup->submitMark( PingType::Enemy, float3{}, pClientGhost->getHandle() );
    fixture._client.update( *fixture._clientSeats._pGroup );
    fixture.deliverCommands( 1 );
    (void)fixture.updateServer();
    SW_EXPECT_TRUE( fixture._serverSeats._pGroup->collectMarks().empty() );

    fixture._clientSeats._pGroup->submitMark( PingType::Enemy, float3{}, pClientFoe->getHandle() );
    fixture._client.update( *fixture._clientSeats._pGroup );
    fixture.deliverCommands( 1 );
    (void)fixture.updateServer();
    PartyComponent* const pParty = fixture._serverSeats._pGroup->findParty( 0 );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pParty, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Attack ) );
    SW_REQUIRE_NOT_NULL( pParty->findMember( hashed_string( "a" ) ) );
    SW_EXPECT_TRUE( pParty->findMember( hashed_string( "a" ) )->_attackTarget == pServerFoe->getHandle() );
    SW_REQUIRE_TRUE( fixture._clientSeats._pGroup->getReplicatedMarks().size() == 1 );
    SW_EXPECT_TRUE( fixture._clientSeats._pGroup->getReplicatedMarks()[0]._target == pClientFoe->getHandle() );

    GameObject* const pRock = fixture._serverManager.createGameObject( hashed_string( "Rock" ) );
    pRock->addComponent<SceneComponent>();
    fixture._serverManager.mergePendingAdds();
    SW_EXPECT_FALSE( fixture._serverSeats._pGroup->placePing( 2, PingType::Enemy, float3{}, pRock->getHandle() ) );

    PartyComponent* const pOther = fixture._serverSeats._pGroup->findParty( 1 );
    pOther->orderAttack( pServerFoe->getHandle() );
    SW_EXPECT_TRUE( fixture._serverSeats._pGroup->placePing( 2, PingType::Help, float3{} ) );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *pOther, hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Follow ) );
    SW_REQUIRE_NOT_NULL( pOther->findMember( hashed_string( "a" ) ) );
    SW_EXPECT_FALSE( pOther->findMember( hashed_string( "a" ) )->_attackTarget.isValid() );
}

/** @brief [CoopGroupComponentTest] 지목 공격을 받은 동료는 그 대상을 대상 칸으로 감각하고, 따라와를 받으면 비운다 */
SW_TEST_CASE( CoopGroupComponentTest, CompanionSensesMarkedTarget )
{
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    GameObject* const                  pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    PartyComponent* const              pParty  = pPlayer->addComponent<PartyComponent>();
    test::ReflectedFieldRead::edit<AssetRef<CharacterCatalog>>( *pParty, Util::kCatalogField ) = Util::writeCatalog( files );
    GameObject* const pBody = manager.createGameObject( hashed_string( "Body" ) );
    pBody->addComponent<SceneComponent>();
    PawnComponent* const pPawn = pBody->addComponent<PawnComponent>();
    GameObject* const    pFoe  = manager.createGameObject( hashed_string( "Foe" ) );
    SceneComponent*      pAt   = pFoe->addComponent<SceneComponent>();
    GameObject* const    pController = manager.createGameObject( hashed_string( "Controller" ) );
    pBody->addComponent<AIStimulusSourceComponent>()->setTeam( 1 );
    AIStimulusSourceComponent* const pFoeSource = pFoe->addComponent<AIStimulusSourceComponent>();
    pFoeSource->setTeam( 2 );
    manager.mergePendingAdds();
    manager.beginPlay();
    pAt->setWorldPosition( float3{ 3.0f, 0.0f, 4.0f } );
    PartyCommand recruit;
    recruit._type     = PartyCommandType::Recruit;
    recruit._memberID = hashed_string( "a" );
    SW_REQUIRE_TRUE( pParty->execute( recruit ) );

    CompanionSenseTestComponent companion{ *pController };
    companion.bind( pPlayer->getHandle(), hashed_string( "a" ) );
    const ControlFrameContext context{};
    pParty->orderAttack( pFoe->getHandle() );
    companion.updateBlackboard( context, *pPawn );
    const optional<float32> distance = companion.getBlackboard().get( CompanionSenseTestComponent::kTargetDistanceKey );
    SW_REQUIRE_TRUE( distance.has_value() );
    SW_EXPECT_NEAR( 5.0f, *distance, 0.01f );

    pParty->orderFollow();
    companion.updateBlackboard( context, *pPawn );
    SW_EXPECT_FALSE( companion.getBlackboard().isSet( CompanionSenseTestComponent::kTargetPositionKey ) );

    // 같은 편은 지목해도 노리지 않는다
    pFoeSource->setTeam( 1 );
    pParty->orderAttack( pFoe->getHandle() );
    companion.updateBlackboard( context, *pPawn );
    SW_EXPECT_FALSE( companion.getBlackboard().isSet( CompanionSenseTestComponent::kTargetPositionKey ) );
}

/** @brief [CoopGroupComponentTest] 요청은 보낸 연결의 자리에만 적용하고, 자리가 없는 연결은 거절한다. 떠난 주체는 같은 자리를 되찾는다 */
SW_TEST_CASE( CoopGroupComponentTest, SeatsAuthorizeAndRejoin )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    Util::Seats                        seats = Util::spawn( manager, Util::writeCatalog( files ) );
    SW_EXPECT_TRUE( seats._pGroup->join( 3, 100 ) == optional<uint32>( 0u ) );
    SW_EXPECT_TRUE( seats._pGroup->join( 4, 200 ) == optional<uint32>( 1u ) );
    SW_EXPECT_FALSE( seats._pGroup->join( 5, 300 ).has_value() );
    SW_EXPECT_FALSE( seats._pGroup->join( -1, 100 ).has_value() );

    PartyCommand command;
    command._type     = PartyCommandType::Recruit;
    command._memberID = hashed_string( "a" );
    SW_EXPECT_FALSE( seats._pGroup->executeFrom( 5, command ) );
    SW_EXPECT_TRUE( seats._pGroup->executeFrom( 4, command ) );
    SW_EXPECT_TRUE( static_cast<int32>( ( seats._pGroup->findParty( 1 ) )->getMembers().size() ) == 1 );
    SW_EXPECT_TRUE( static_cast<int32>( ( seats._pGroup->findParty( 0 ) )->getMembers().size() ) == 0 );

    seats._pGroup->leave( 4 );
    seats._pGroup->leave( 3 );
    SW_EXPECT_TRUE( seats._pGroup->getHumanCount() == 0 );
    SW_EXPECT_TRUE( seats._pGroup->join( 7, 200 ) == optional<uint32>( 1u ) );
}

/** @brief [CoopGroupComponentTest] 결함: 리슨 호스트의 첫 원격 연결이 호스트의 씬 플레이어가 든 자리 0 에 앉았다. 호스트가 먼저 앉으면 첫 연결은 자리 1 이고, 자리 0 은 이 기계의 조종자만 쥔다 */
SW_TEST_CASE( CoopGroupComponentTest, HostKeepsItsScenePlayerFromTheFirstConnection )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    const test::ScopedCharacterCatalog files;
    GameObjectManager                  manager;
    const SceneNetLinkTestBinding      serverLink{ manager, NetPeerRole::Server };
    Util::Seats                        seats = Util::spawn( manager, Util::writeCatalog( files ) );
    SW_EXPECT_TRUE( seats._pGroup->joinHost() );
    SW_EXPECT_TRUE( seats._pGroup->joinHost() ); // 이미 앉았다
    SW_EXPECT_EQUAL( 1, seats._pGroup->getHumanCount() );
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( manager, seats._arrPawn[0]->getOwner() ) == seats._arrPlayer[0] );

    SW_EXPECT_TRUE( seats._pGroup->join( 0, 100 ) == optional<uint32>( 1u ) );
    SW_EXPECT_EQUAL( 2, seats._pGroup->getHumanCount() );
    SW_EXPECT_NULL( seats._pGroup->findRemoteController( 0 ) ); // 연결의 입력이 호스트의 폰에 닿지 않는다
    SW_EXPECT_NOT_NULL( seats._pGroup->findRemoteController( 1 ) );
    SW_EXPECT_FALSE( seats._pGroup->join( 1, 200 ).has_value() ); // 자리가 둘뿐이다

    PartyCommand recruit;
    recruit._type     = PartyCommandType::Recruit;
    recruit._memberID = hashed_string( "a" );
    SW_REQUIRE_TRUE( seats._pGroup->findParty( 0 )->execute( recruit ) );
    seats._pGroup->commandHostParty( PingType::Move, float3{ 2.0f, 0.0f, 0.0f }, GameObjectHandle{} );
    SW_EXPECT_TRUE( PartyComponentTestAccess::findOrder( *seats._pGroup->findParty( 0 ), hashed_string( "a" ) ) == optional<PartyOrder>( PartyOrder::Wait ) );
    seats._pGroup->leave( CoopGroupComponent::kHostConnection ); // 연결 번호가 아니다
    SW_EXPECT_EQUAL( 2, seats._pGroup->getHumanCount() );
}

/** @brief [CoopGroupComponentTest] 연결이 먼저 앉은 자리 0 은 호스트가 빼앗지 않는다 */
SW_TEST_CASE( CoopGroupComponentTest, HostDoesNotTakeASeatedConnection )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    GameObjectManager manager;
    Util::Seats       seats = Util::spawn( manager );
    SW_REQUIRE_TRUE( seats._pGroup->join( 1, 100 ) == optional<uint32>( 0u ) );
    SW_EXPECT_FALSE( seats._pGroup->joinHost() );
    SW_EXPECT_TRUE( seats._pGroup->findSeatOf( 1 ) == optional<uint32>( 0u ) );
}

/** @brief [CoopGroupComponentTest] 자리가 비면 AI 조종자가 폰을 맡고, 돌아오면 플레이어가 되찾는다 */
SW_TEST_CASE( CoopGroupComponentTest, StandInTakesThePawnWhileSeatIsVacant )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    GameObjectManager manager;
    Util::Seats       seats = Util::spawn( manager );
    SW_REQUIRE_TRUE( seats._pGroup->join( 1, 100 ).has_value() );
    seats._pGroup->leave( 1 );
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( manager, seats._arrPawn[0]->getOwner() ) == seats._arrStandIn[0] );
    SW_REQUIRE_TRUE( seats._pGroup->join( 2, 100 ).has_value() );
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( manager, seats._arrPawn[0]->getOwner() ) == seats._arrPlayer[0] );
}

/** @brief [CoopGroupComponentTest] 다른 자리의 폰이 한 일은 나누고 자기 폰은 나누지 않는다. 전리품은 차례 규칙이면 가방을 가진 사람 자리를 돌아가며 받는다 */
SW_TEST_CASE( CoopGroupComponentTest, SharesCreditAndRotatesLoot )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    GameObjectManager manager;
    Util::Seats       seats = Util::spawn( manager );
    SW_EXPECT_FALSE( seats._pGroup->isSharedCredit( *seats._arrPlayer[0], seats._arrPawn[1]->getOwner() ) ); // 빈 자리는 AI 조종자가 쥐어야 센다
    SW_REQUIRE_TRUE( seats._pGroup->join( 1, 0 ).has_value() );
    SW_REQUIRE_TRUE( seats._pGroup->join( 2, 0 ).has_value() );
    SW_EXPECT_TRUE( seats._pGroup->isSharedCredit( *seats._arrPlayer[0], seats._arrPawn[1]->getOwner() ) );
    SW_EXPECT_FALSE( seats._pGroup->isSharedCredit( *seats._arrPlayer[0], seats._arrPawn[0]->getOwner() ) );

    const GameObject& collector = seats._arrPawn[0]->getOwner();
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == nullptr ); // 기본 규칙은 주운 사람
    test::ReflectedFieldRead::write( *seats._pGroup, "_lootRule", CoopLootRule::TakeTurns );
    SW_REQUIRE_NOT_NULL( seats._arrPlayer[1]->addComponent<InventoryComponent>() );
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == nullptr ); // 첫 자리는 받을 가방이 없어 차례에 들지 않는다
    SW_REQUIRE_NOT_NULL( seats._arrPlayer[0]->addComponent<InventoryComponent>() );
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( *manager.createGameObject( hashed_string( "Visitor" ) ) ) == nullptr ); // 파티 밖
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] );
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] ); // 넣지 못한 줍기는 차례를 쓰지 않는다
    seats._pGroup->commitLootTurn();
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[1] );
    seats._pGroup->revertLootTurn(); // 주운 것의 파괴를 되감았다 — 차례가 돌아온다
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] );
    seats._pGroup->revertLootTurn(); // 넘긴 차례가 없으면 그대로다
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] );
    seats._pGroup->commitLootTurn();
    seats._pGroup->leave( 2 );
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == nullptr );
}

/** @brief [CoopGroupComponentTest] 둘째 자리 폰의 상호작용은 두 일지가 함께 세고, 줍기(`PickupComponent::giveTo`)는 차례대로 자리의 가방에 들어간다. 가득 찬 가방은 차례를 넘기지 않는다 */
SW_TEST_CASE( CoopGroupComponentTest, QuestAndPickupGoThroughComponents )
{
    SW_EXPECT_LOG( "Pickup.NotGranted" );
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );

    QuestCatalog quests;
    SW_REQUIRE_TRUE( quests.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="forage"><Stage id="gather" next="done"><Objective type="Interact" target="PickUpItem" count="2"/></Stage><Stage id="done" complete="true"/></Quest>
  <Quest id="solo"><Stage id="wait" next="done" time="10"><Objective type="Interact" target="pray"/></Stage><Stage id="done" complete="true"/></Quest>
</QuestCatalog>)",
                                                  "CoopGroupComponentTest" ) );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="gem" name="Gem" category="Loot" maxStack="1" value="1"/></ItemCatalog>)", "CoopGroupComponentTest" ) );

    GameObjectManager manager;
    Util::Seats       seats = Util::spawn( manager );
    test::ReflectedFieldRead::write( *seats._pGroup, "_lootRule", CoopLootRule::TakeTurns );
    test::ReflectedFieldRead::write( *seats._pGroup, "_questShareRange", 0.0f );
    QuestLogComponent*  arrLog[2]{};
    InventoryComponent* arrBag[2]{};
    for ( uint32 index = 0; index < 2; ++index )
    {
        arrLog[index] = seats._arrPlayer[index]->addComponent<QuestLogComponent>();
        arrBag[index] = seats._arrPlayer[index]->addComponent<InventoryComponent>();
    }
    InventoryDesc bagDesc;
    bagDesc._slotCount = 1;
    SW_REQUIRE_TRUE( arrLog[0]->initialize( quests ) == GameStateInitResult::Fresh );
    SW_REQUIRE_TRUE( arrBag[0]->initialize( items, bagDesc ) == GameStateInitResult::Fresh );
    SW_REQUIRE_TRUE( arrLog[0]->requireQuestLog().start( hashed_string( "solo" ), 1 ) == QuestStartResult::Ok );
    SW_REQUIRE_TRUE( arrLog[1]->initializeLike( *arrLog[0] ) == GameStateInitResult::Fresh );
    SW_REQUIRE_TRUE( arrBag[1]->initializeLike( *arrBag[0] ) == GameStateInitResult::Fresh );
    test::ReflectedFieldRead::edit<vector<hashed_string>>( *seats._pGroup, "_listSharedQuest" ).push_back( hashed_string( "forage" ) );
    SW_REQUIRE_TRUE( seats._pGroup->join( 1, 100 ).has_value() );
    SW_EXPECT_TRUE( arrLog[0]->requireQuestLog().getStatus( hashed_string( "forage" ) ) == QuestStatus::NotStarted ); // 혼자서는 받지 않는다
    SW_REQUIRE_TRUE( seats._pGroup->join( 2, 200 ).has_value() );
    SW_EXPECT_TRUE( arrLog[1]->requireQuestLog().getStatus( hashed_string( "forage" ) ) == QuestStatus::Active );
    SW_EXPECT_TRUE( arrLog[1]->requireQuestLog().getStatus( hashed_string( "solo" ) ) == QuestStatus::NotStarted ); // 함께 하지 않는 퀘스트는 옮기지 않는다

    InteractionCompletedEvent completed;
    completed._request._interactor  = seats._arrPawn[1]->getOwner().getHandle();
    completed._request._interaction = hashed_string( "PickUpItem" );
    GameEventUtil::send( completed );
    GameEventUtil::send( completed );
    SW_EXPECT_TRUE( arrLog[0]->requireQuestLog().getStatus( hashed_string( "forage" ) ) == QuestStatus::Completed );
    SW_EXPECT_TRUE( arrLog[1]->requireQuestLog().getStatus( hashed_string( "forage" ) ) == QuestStatus::Completed );

    const hashed_string gem( "gem" );
    const auto          spawnPickup = [&manager, &gem]( const utf8* pName )
    {
        PickupComponent* const pPickup = manager.createGameObject( hashed_string( pName ) )->addComponent<PickupComponent>();
        InventorySlot          item;
        item._itemID = gem;
        item._count  = 1;
        PickupComponentTestAccess::setItem( *pPickup, item );
        return pPickup;
    };
    const GameObject& collector = seats._arrPawn[1]->getOwner();
    SW_EXPECT_TRUE( PickupComponentTestAccess::giveTo( *spawnPickup( "GemA" ), collector ) );
    SW_EXPECT_TRUE( arrBag[0]->countItem( gem ) == 1 && arrBag[1]->countItem( gem ) == 0 );
    SW_EXPECT_TRUE( PickupComponentTestAccess::giveTo( *spawnPickup( "GemB" ), collector ) );
    SW_EXPECT_TRUE( arrBag[1]->countItem( gem ) == 1 );
    SW_EXPECT_FALSE( PickupComponentTestAccess::giveTo( *spawnPickup( "GemC" ), collector ) ); // 첫 자리 차례인데 가방이 가득 찼다
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] );

    // 가방 명령(PickUp)으로 주워도 같은 규칙이다 — 둘째가 주워도 첫 자리 차례면 첫 가방에 들어가고 차례가 넘어간다
    Inventory& secondBag = arrBag[1]->requireInventory();
    SW_REQUIRE_TRUE( secondBag.consumeItem( gem, 1 ) );
    PickupComponent* const pForSecond = spawnPickup( "GemF" );
    SW_EXPECT_TRUE( pForSecond->pickUp( secondBag, *seats._arrPlayer[1] ) == InventoryCommandResult::NoRoom ); // 첫 가방이 가득 찼다
    SW_EXPECT_TRUE( pForSecond->getItem().isEmpty() == false && secondBag.getItemCount( gem ) == 0 );
    SW_REQUIRE_TRUE( arrBag[0]->requireInventory().consumeItem( gem, 1 ) );
    SW_EXPECT_TRUE( pForSecond->pickUp( secondBag, *seats._arrPlayer[1] ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( arrBag[0]->countItem( gem ) == 1 && secondBag.getItemCount( gem ) == 0 );
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[1] );
    SW_EXPECT_TRUE( spawnPickup( "GemG" )->pickUp( secondBag, *seats._arrPlayer[1] ) == InventoryCommandResult::Ok );
    SW_EXPECT_TRUE( secondBag.getItemCount( gem ) == 1 );

    // 파티 밖의 가방이 주우면 그 가방에 들어가고 파티의 차례는 그대로다
    InventoryComponent* const pOtherBag = manager.createGameObject( hashed_string( "Visitor" ) )->addComponent<InventoryComponent>();
    SW_REQUIRE_TRUE( pOtherBag->initialize( items, bagDesc ) == GameStateInitResult::Fresh );
    SW_REQUIRE_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] );
    SW_EXPECT_TRUE( PickupComponentTestAccess::giveTo( *spawnPickup( "GemH" ), pOtherBag->getOwner() ) );
    SW_EXPECT_EQUAL( 1, pOtherBag->countItem( gem ) );
    SW_EXPECT_TRUE( seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] );

    const SceneNetLinkTestBinding clientLink{ manager, NetPeerRole::Client };
    SW_EXPECT_FALSE( PickupComponentTestAccess::giveTo( *spawnPickup( "GemD" ), collector ) ); // 서버가 아닌 월드는 받는 사람을 정하지 않는다

    // 주운 사람이 갖는 규칙이어도, 가방에 자리가 있어도 클라이언트는 줍지 않는다 — 서버의 것이 남아 두 번 줍는다
    test::ReflectedFieldRead::write( *seats._pGroup, "_lootRule", CoopLootRule::Collector );
    Inventory& bag = arrBag[1]->requireInventory();
    SW_REQUIRE_TRUE( bag.consumeItem( gem, 1 ) );
    PickupComponent* const pReplica = spawnPickup( "GemE" );
    SW_EXPECT_FALSE( PickupComponentTestAccess::giveTo( *pReplica, collector ) );
    SW_EXPECT_TRUE( pReplica->pickUp( bag, *seats._arrPlayer[1] ) == InventoryCommandResult::NotUsable );
    SW_EXPECT_TRUE( bag.getItemCount( gem ) == 0 && pReplica->getItem().isEmpty() == false );
}

/** @brief [CoopGroupComponentTest] 접속이 세운 둘째 플레이어는 세이브에 실린다. 다른 실행에서 되살려 아무도 앉지 않은 채 다시 저장해도 일지 · 가방이 남고, 돌아온 사람들은 자리 차례로 앉아 새로 세우지 않는다 */
SW_TEST_CASE( CoopGroupComponentTest, SpawnedPlayerSurvivesSaveAndRejoin )
{
    CoopSaveFixture fixture;
    SW_REQUIRE_TRUE( fixture.populate() );
    SW_REQUIRE_TRUE( fixture._pGroup->join( 1, 0 ) == optional<uint32>( 0u ) );
    SW_REQUIRE_TRUE( fixture._pGroup->join( 2, 0 ) == optional<uint32>( 1u ) );
    const GameObject* const pSecond = fixture.findPlayer( 1 );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_REQUIRE_TRUE( pSecond->getComponent<QuestLogComponent>()->requireQuestLog().start( hashed_string( "solo" ), 1 ) == QuestStartResult::Ok );
    (void)pSecond->getComponent<InventoryComponent>()->requireInventory().addItem( hashed_string( "gem" ), 1 );
    SW_REQUIRE_TRUE( pSecond->getComponent<InventoryComponent>()->countItem( hashed_string( "gem" ) ) == 1 );
    fixture._pGroup->leave( 2 );
    fixture._pGroup->leave( 1 );

    SW_REQUIRE_TRUE( fixture.saveAndLoadAsAnotherRun() );
    SW_REQUIRE_TRUE( fixture.saveAndLoadAsAnotherRun() ); // 둘째 플레이어의 일지 · 가방을 열지 않은 채 다시 저장한다
    SW_REQUIRE_TRUE( fixture.openHostState() );
    SW_EXPECT_TRUE( fixture._pGroup->join( 5, 0 ) == optional<uint32>( 0u ) );
    SW_EXPECT_TRUE( fixture._pGroup->join( 6, 0 ) == optional<uint32>( 1u ) );
    const GameObject* const pReturned = fixture.findPlayer( 1 );
    SW_REQUIRE_NOT_NULL( pReturned );
    SW_EXPECT_TRUE( pReturned == fixture._pManager->findGameObjectByName( hashed_string( "CoopPlayer1" ) ) );
    SW_EXPECT_TRUE( pReturned->getComponent<QuestLogComponent>()->requireQuestLog().getStatus( hashed_string( "solo" ) ) == QuestStatus::Active );
    SW_EXPECT_TRUE( pReturned->getComponent<InventoryComponent>()->countItem( hashed_string( "gem" ) ) == 1 );
}

/** @brief [CoopGroupComponentTest] 주체가 남은 자리는 되살린 뒤에도 그 주체를 기다린다. 다른 계정은 빈 자리가 남아 있으면 그리로 간다 */
SW_TEST_CASE( CoopGroupComponentTest, RestoredSeatWaitsForItsAccount )
{
    CoopSaveFixture fixture;
    SW_REQUIRE_TRUE( fixture.populate() );
    SW_REQUIRE_TRUE( fixture._pGroup->join( 1, 100 ) == optional<uint32>( 0u ) );
    SW_REQUIRE_TRUE( fixture._pGroup->join( 2, 200 ) == optional<uint32>( 1u ) );
    fixture._pGroup->leave( 2 );
    fixture._pGroup->leave( 1 );

    SW_REQUIRE_TRUE( fixture.saveAndLoadAsAnotherRun() );
    SW_REQUIRE_TRUE( fixture.openHostState() );
    SW_EXPECT_TRUE( fixture._pGroup->join( 3, 300 ) == optional<uint32>( 2u ) );
    SW_EXPECT_TRUE( fixture._pGroup->join( 4, 200 ) == optional<uint32>( 1u ) );
    SW_EXPECT_TRUE( fixture._pGroup->join( 5, 100 ) == optional<uint32>( 0u ) );
}

/** @brief [CoopGroupComponentTest] 네 본문은 왕복하고 잘리거나 남으면 거절된다. 모르는 종류의 요청도 거절한다 */
SW_TEST_CASE( CoopGroupComponentTest, BodiesAreStrict )
{
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetCommandMessage>>( PartyNetCommand{ "a", float3{ 1.0f, 2.0f, 3.0f }, PartyCommandType::SendTo, true } );
    const PartyNetMark mark{ 0x1122334455667788ull, float3{ 4.0f, 5.0f, 6.0f }, PingType::Danger };
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetMarkRequestMessage>>( mark );
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetMarkStateMessage>>( PartyMarkStateBody{ { mark, mark } } );
    PartyStateBody state;
    state._ownSeat = 1;
    state._listSeat.resize( 2 );
    state._listSeat[1]._listMember.push_back( PartyNetMember{ "ally", PartyOrder::Wait, true, true, float3{ 7.0f, 8.0f, 9.0f } } );
    test::NetBodyTestUtil::expectStrict<PartyNetMessage::Table::MessageOf<PartyNetStateMessage>>( state );

    BitWriter badType;
    badType.writeBits( 0, BitMath::computeBitsRequired( 0, static_cast<int32>( PartyNetCommand::kMaxNameLength ) ) ); // 빈 이름
    for ( int32 axis = 0; axis < 3; ++axis )
    {
        badType.writeFloat( 0.0f ); // 자리
    }
    badType.writeBits( static_cast<uint32>( PartyCommandType::Count ), BitMath::computeBitsRequired( 0, static_cast<int32>( PartyCommandType::Count ) - 1 ) );
    for ( int32 word = 0; word < 8; ++word )
    {
        badType.writeUint32( 0 );
    }
    test::NetBodyTestUtil::expectReadRefused<PartyNetMessage::Table::MessageOf<PartyNetCommandMessage>>( badType );
}

SW_TEST_FILE_END()
