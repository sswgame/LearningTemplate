// CoopGroupComponentTest — 협동 파티 자리 · 요청 권한 · 전리품 · 진행 나눔 · 대신 조종 · 연계 판정 · 편성 메시지(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/LinkAttackTracker.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyNetSessionComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

SW_TEST_FILE_BEGIN( TestCoopGroupComponent )

using namespace sw;

namespace
{
    struct CoopTestUtil
    {
        struct Seats
        {
            CoopGroupComponent* _pGroup{ nullptr };
            GameObject*         _arrPlayer[2]{};
            GameObject*         _arrStandIn[2]{};
            PawnComponent*      _arrPawn[2]{};
        };

        /** @brief 플레이어 조종자가 폰을 쥔 자리 둘입니다. 편성에는 동료 "a" 의 정의가 있습니다. */
        static Seats spawn( GameObjectManager& manager )
        {
            Seats seats;
            seats._pGroup = manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
            vector<CoopSeatDef> listSeat( 2 );
            for ( uint32 index = 0; index < 2; ++index )
            {
                seats._arrPlayer[index]  = manager.createGameObject( hashed_string( index == 0 ? "Player0" : "Player1" ) );
                seats._arrStandIn[index] = manager.createGameObject( hashed_string( index == 0 ? "StandIn0" : "StandIn1" ) );
                GameObject* const pBody  = manager.createGameObject( hashed_string( index == 0 ? "Body0" : "Body1" ) );
                seats._arrPawn[index]    = pBody->addComponent<PawnComponent>();
                PartyMemberDef def;
                def._id                      = hashed_string( "a" );
                PartyComponent* const pParty = seats._arrPlayer[index]->addComponent<PartyComponent>();
                test::ReflectedFieldRead::edit<vector<PartyMemberDef>>( *pParty, "_listDefinition" ).push_back( def );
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

    /** @brief 서버 월드 하나와 클라이언트 월드 하나를 가짜 상대로 잇습니다. 클라이언트는 서버의 연결 `_clientID` 입니다. */
    struct CoopNetRig
    {
        static constexpr uint8 kGeneration = 1;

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

        CoopNetRig()
            : _serverSeats{ Util::spawn( _serverManager ) }
            , _clientSeats{ Util::spawn( _clientManager ) }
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
                    SW_EXPECT_TRUE( _client.handleMessage( 0, sent._bytes.data(), static_cast<int32>( sent._bytes.size() ), NetChannelKind::ReliableOrdered ) == NetHandleResult::Handled );
            }
            _client.update( *_clientSeats._pGroup );
            return listTarget;
        }

        /** @brief 클라이언트가 보낸 요청을 연결 @p connectionID 의 것으로 서버에 넘깁니다. */
        void deliverCommands( int32 connectionID )
        {
            for ( const test::FakeNetPeers::Sent& sent : _clientPeers.takeSent() )
            {
                (void)_server.handleMessage( connectionID, sent._bytes.data(), static_cast<int32>( sent._bytes.size() ), NetChannelKind::ReliableOrdered );
            }
        }

        void submitRecruit( const utf8* pMemberName )
        {
            PartyCommand command;
            command._kind     = PartyCommandKind::Recruit;
            command._memberID = hashed_string( pMemberName );
            SW_EXPECT_TRUE( _clientSeats._pGroup->findParty( 0 )->submit( command ) );
            _client.update( *_clientSeats._pGroup );
        }
    };
} // namespace

/** @brief [CoopGroupComponentTest] 클라이언트의 요청은 서버가 그 연결의 자리에 적용하고, 돌아온 상태는 그 자리를 클라이언트의 자리 0 에 입힌다 */
SW_TEST_CASE( CoopGroupComponentTest, ReplicatesOwnSeatToClient )
{
    CoopNetRig rig;
    rig._clientID = 2;
    rig.enter( 1, 100 );
    rig.enter( 2, 200 );
    SW_EXPECT_TRUE( rig.updateServer().size() == 2 );

    rig.submitRecruit( "a" );
    SW_EXPECT_TRUE( rig._clientSeats._pGroup->findParty( 0 )->getMemberCount() == 0 ); // 클라이언트는 스스로 바꾸지 않는다
    rig.deliverCommands( 2 );
    SW_EXPECT_TRUE( rig.updateServer().size() == 2 );
    SW_EXPECT_TRUE( rig._serverSeats._pGroup->findParty( 1 )->getMemberCount() == 1 );
    SW_EXPECT_TRUE( rig._serverSeats._pGroup->findParty( 0 )->getMemberCount() == 0 );
    SW_EXPECT_TRUE( rig._clientSeats._pGroup->findParty( 0 )->getMemberCount() == 1 );
    SW_EXPECT_TRUE( rig._clientSeats._pGroup->findParty( 1 )->getMemberCount() == 0 );
}

/** @brief [CoopGroupComponentTest] 도중에 들어온 연결은 바뀐 것이 없어도 상태를 받는다. 자리 없는 연결의 요청과 정의에 없는 이름은 버린다 */
SW_TEST_CASE( CoopGroupComponentTest, LateJoinerGetsStateAndStrangersAreRejected )
{
    CoopNetRig rig;
    rig.enter( 1, 100 );
    SW_EXPECT_TRUE( rig.updateServer().size() == 1 );
    SW_EXPECT_TRUE( rig.updateServer().empty() );
    rig.enter( 2, 200 );
    const vector<int32> listTarget = rig.updateServer();
    SW_EXPECT_TRUE( listTarget.size() == 1 && listTarget[0] == 2 );

    rig.enter( 3, 300 ); // 자리가 둘뿐이다
    (void)rig.updateServer();
    rig.submitRecruit( "a" );
    rig.deliverCommands( 3 );
    (void)rig.updateServer();
    rig.submitRecruit( "ghost" );
    rig.deliverCommands( 1 );
    (void)rig.updateServer();
    SW_EXPECT_TRUE( rig._serverSeats._pGroup->findParty( 0 )->getMemberCount() == 0 );
    SW_EXPECT_TRUE( rig._serverSeats._pGroup->findParty( 1 )->getMemberCount() == 0 );
}

/** @brief [CoopGroupComponentTest] 상한을 넘는 일원 수 · 이름 길이는 상태 · 요청 본문에서 거절한다 */
SW_TEST_CASE( CoopGroupComponentTest, BodiesOverLimitAreRejected )
{
    BitWriter state;
    state.writeVarUint( 0 );
    state.writeVarUint( 1 );
    state.writeVarUint( PartyNetMessage::kMaxMember + 1 );
    const vector<uint8>  stateBytes = state.releaseBytes();
    BitReader            stateReader( stateBytes.data(), static_cast<int32>( stateBytes.size() ) );
    uint32               ownSeat = 0;
    vector<PartyNetSeat> listSeat;
    SW_EXPECT_FALSE( PartyNetSeat::read( stateReader, ownSeat, listSeat ) );

    PartyCommand command;
    command._kind     = PartyCommandKind::Recruit;
    command._memberID = hashed_string( "0123456789012345678901234567890123456789012345678901234567890123456789" ); // 70 바이트
    BitWriter writer;
    PartyNetCommand::write( writer, command );
    const vector<uint8> bytes = writer.releaseBytes();
    BitReader           reader( bytes.data(), static_cast<int32>( bytes.size() ) );
    PartyNetCommand     read;
    SW_EXPECT_FALSE( PartyNetCommand::read( reader, read ) );
}

/** @brief [CoopGroupComponentTest] 요청은 보낸 연결의 자리에만 적용하고, 자리가 없는 연결은 거절한다. 떠난 주체는 같은 자리를 되찾는다 */
SW_TEST_CASE( CoopGroupComponentTest, SeatsAuthorizeAndRejoin )
{
    GameObjectManager manager;
    Util::Seats       seats = Util::spawn( manager );
    SW_EXPECT_TRUE( seats._pGroup->join( 3, 100 ) == optional<uint32>( 0u ) );
    SW_EXPECT_TRUE( seats._pGroup->join( 4, 200 ) == optional<uint32>( 1u ) );
    SW_EXPECT_FALSE( seats._pGroup->join( 5, 300 ).has_value() );
    SW_EXPECT_FALSE( seats._pGroup->join( -1, 100 ).has_value() );

    PartyCommand command;
    command._kind     = PartyCommandKind::Recruit;
    command._memberID = hashed_string( "a" );
    SW_EXPECT_FALSE( seats._pGroup->executeFrom( 5, command ) );
    SW_EXPECT_TRUE( seats._pGroup->executeFrom( 4, command ) );
    SW_EXPECT_TRUE( seats._pGroup->findParty( 1 )->getMemberCount() == 1 );
    SW_EXPECT_TRUE( seats._pGroup->findParty( 0 )->getMemberCount() == 0 );

    seats._pGroup->leave( 4 );
    seats._pGroup->leave( 3 );
    SW_EXPECT_TRUE( seats._pGroup->getHumanCount() == 0 );
    SW_EXPECT_TRUE( seats._pGroup->join( 7, 200 ) == optional<uint32>( 1u ) );
}

/** @brief [CoopGroupComponentTest] 자리가 비면 AI 조종자가 폰을 맡고, 돌아오면 플레이어가 되찾는다 */
SW_TEST_CASE( CoopGroupComponentTest, StandInTakesThePawnWhileSeatIsVacant )
{
    GameObjectManager manager;
    Util::Seats       seats = Util::spawn( manager );
    SW_REQUIRE_TRUE( seats._pGroup->join( 1, 100 ).has_value() );
    seats._pGroup->leave( 1 );
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( manager, seats._arrPawn[0]->getOwner() ) == seats._arrStandIn[0] );
    SW_REQUIRE_TRUE( seats._pGroup->join( 2, 100 ).has_value() );
    SW_EXPECT_TRUE( PawnComponent::findControllerObject( manager, seats._arrPawn[0]->getOwner() ) == seats._arrPlayer[0] );
}

/** @brief [CoopGroupComponentTest] 다른 자리의 폰이 한 일은 나누고 자기 폰은 나누지 않는다. 전리품은 차례 규칙이면 사람 자리를 돌아가며 받는다 */
SW_TEST_CASE( CoopGroupComponentTest, SharesCreditAndRotatesLoot )
{
    GameObjectManager manager;
    Util::Seats       seats = Util::spawn( manager );
    SW_EXPECT_FALSE( seats._pGroup->isSharedCredit( *seats._arrPlayer[0], seats._arrPawn[1]->getOwner() ) ); // 빈 자리는 AI 조종자가 쥐어야 센다
    SW_REQUIRE_TRUE( seats._pGroup->join( 1, 0 ).has_value() );
    SW_REQUIRE_TRUE( seats._pGroup->join( 2, 0 ).has_value() );
    SW_EXPECT_TRUE( seats._pGroup->isSharedCredit( *seats._arrPlayer[0], seats._arrPawn[1]->getOwner() ) );
    SW_EXPECT_FALSE( seats._pGroup->isSharedCredit( *seats._arrPlayer[0], seats._arrPawn[0]->getOwner() ) );

    const GameObject& collector = seats._arrPawn[0]->getOwner();
    SW_EXPECT_TRUE( &seats._pGroup->chooseLootRecipient( collector ) == &collector ); // 기본 규칙은 주운 사람
    test::ReflectedFieldRead::write( *seats._pGroup, "_lootRule", CoopLootRule::TakeTurns );
    SW_EXPECT_TRUE( &seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[0] );
    SW_EXPECT_TRUE( &seats._pGroup->chooseLootRecipient( collector ) == seats._arrPlayer[1] );
    seats._pGroup->leave( 2 );
    SW_EXPECT_TRUE( &seats._pGroup->chooseLootRecipient( collector ) == &collector );
}

/** @brief [CoopGroupComponentTest] 다른 일원이 시간 안에 치면 연계가 한 번 서고, 같은 일원 · 늦은 타격은 서지 않는다 */
SW_TEST_CASE( CoopGroupComponentTest, LinkNeedsAnotherAttackerInTime )
{
    GameObjectManager      manager;
    const GameObjectHandle first  = manager.createGameObject( hashed_string( "First" ) )->getHandle();
    const GameObjectHandle second = manager.createGameObject( hashed_string( "Second" ) )->getHandle();
    const GameObjectHandle target = manager.createGameObject( hashed_string( "Target" ) )->getHandle();
    LinkAttackTracker      tracker;
    SW_EXPECT_FALSE( tracker.record( target, first ) );
    SW_EXPECT_FALSE( tracker.record( target, first ) );
    SW_EXPECT_TRUE( tracker.record( target, second ) );
    SW_EXPECT_FALSE( tracker.record( target, first ) );
    tracker.advance( 2.0f, 1.5f );
    SW_EXPECT_FALSE( tracker.record( target, second ) );
}

/** @brief [CoopGroupComponentTest] 편성 요청 본문은 왕복하고, 잘린 본문 · 모르는 종류는 거절한다 */
SW_TEST_CASE( CoopGroupComponentTest, CommandBodyRejectsMalformed )
{
    PartyCommand command;
    command._kind     = PartyCommandKind::SendTo;
    command._memberID = hashed_string( "a" );
    command._point    = float3{ 1.0f, 2.0f, 3.0f };
    BitWriter writer;
    PartyNetCommand::write( writer, command );
    const vector<uint8> bytes = writer.releaseBytes();

    PartyNetCommand read;
    BitReader       whole( bytes.data(), static_cast<int32>( bytes.size() ) );
    SW_REQUIRE_TRUE( PartyNetCommand::read( whole, read ) );
    SW_EXPECT_TRUE( read._kind == PartyCommandKind::SendTo && read._memberName == "a" && read._point._z == 3.0f );

    BitReader truncated( bytes.data(), static_cast<int32>( bytes.size() ) - 4 );
    SW_EXPECT_FALSE( PartyNetCommand::read( truncated, read ) );

    BitWriter badKind;
    badKind.writeBits( static_cast<uint32>( PartyCommandKind::Count ), PartyNetMessage::kKindBits );
    badKind.writeBool( false );
    badKind.writeVarUint( 0 );
    badKind.writeFloat3( float3{} );
    const vector<uint8> badBytes = badKind.releaseBytes();
    BitReader           bad( badBytes.data(), static_cast<int32>( badBytes.size() ) );
    SW_EXPECT_FALSE( PartyNetCommand::read( bad, read ) );
}

SW_TEST_FILE_END()
