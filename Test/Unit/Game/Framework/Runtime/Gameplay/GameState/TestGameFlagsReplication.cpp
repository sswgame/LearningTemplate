// GameFlagsReplicationTest — 게임 플래그의 넷 복제: 범위마다 받는 연결, 바뀐 것만 보내기, 늦은 참가, 연결 번호 재사용, 본문 상한(nogpu, 망 없음).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/String/FormatString.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameFlagsReplication.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyNetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

SW_TEST_FILE_BEGIN( TestGameFlagsReplication )

using namespace sw;

namespace
{
    using GameFlagsStateDesc = PartyNetMessage::Table::MessageOf<GameFlagsStateMessage>;

    /** @brief 열린 판 상태와 플레이어들을 둔 월드 하나입니다. 앞의 @p seatedCount 명은 한 협동 파티에 앉습니다. */
    struct FlagWorld
    {
        static constexpr uint32 kMaxPlayer = 3;

        GameObjectManager   _manager{};
        GameStateComponent* _pState{ nullptr };
        GameObject*         _arrPlayer[kMaxPlayer]{};

        FlagWorld( uint32 playerCount, uint32 seatedCount )
        {
            _pState = _manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
            SW_REQUIRE_NOT_NULL( _pState );
            SW_REQUIRE_TRUE( _pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
            const utf8* const arrName[kMaxPlayer] = { "First", "Second", "Third" };
            for ( uint32 index = 0; index < playerCount; ++index )
            {
                _arrPlayer[index] = _manager.createGameObject( hashed_string( arrName[index] ) );
                SW_REQUIRE_NOT_NULL( _arrPlayer[index]->addComponent<PlayerStateComponent>() );
            }
            CoopGroupComponent* const pGroup = _manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
            SW_REQUIRE_NOT_NULL( pGroup );
            vector<CoopSeatDef> listSeat( seatedCount );
            for ( uint32 index = 0; index < seatedCount; ++index )
            {
                listSeat[index]._player = _arrPlayer[index]->getHandle();
            }
            test::ReflectedFieldRead::edit<vector<CoopSeatDef>>( *pGroup, "_listSeatDef" ) = std::move( listSeat );
        }

        /** @brief 플레이어 @p player 가 보는 표에 @p flag 를 씁니다(범위는 선언이 정한다). */
        void setFlag( uint32 player, const FlagName& flag, int32 value )
        {
            GameFlags* const pFlags = _pState->findOpenFlags( FlagRegistry::findScope( flag ).value(), _arrPlayer[player] );
            SW_REQUIRE_NOT_NULL( pFlags );
            pFlags->setFlag( flag, value );
        }

        /** @brief 플레이어 @p player 의 문맥에서 게임 데이터의 조건식 @p pText 를 평가합니다. */
        bool check( uint32 player, const utf8* pText ) const
        {
            GameplayContext world;
            PlayerConditions::fill( *_arrPlayer[player], &_manager, world );
            ConditionExpr expr;
            return ConditionExpr::compile( pText, "GameFlagsReplicationTest", expr, GameFlags::makeSubjectNameResolver() ) && expr.evaluate( world );
        }
    };

    /** @brief 서버 월드 하나와 클라이언트 월드 셋을 가짜 상대로 잇습니다. 연결 번호가 곧 서버의 플레이어 번호이고, 0 · 1 은 같은 파티, 2 는 파티가 없습니다. */
    struct FlagNetFixture
    {
        static constexpr uint8 kGeneration = 1;

        const FlagName             _world{ test::TestRunner::declareTestFlag( "flagNetTest.world" ) };
        const FlagName             _party{ test::TestRunner::declareTestFlag( "flagNetTest.party", FlagLifetime::Permanent, FlagScope::Party ) };
        const FlagName             _player{ test::TestRunner::declareTestFlag( "flagNetTest.player", FlagLifetime::Permanent, FlagScope::Player ) };
        FlagWorld                  _host{ FlagWorld::kMaxPlayer, 2 };
        FlagWorld                  _arrClient[FlagWorld::kMaxPlayer]{ { 1, 1 }, { 1, 1 }, { 1, 0 } }; ///< 플레이어 0 이 그 기계의 플레이어다
        test::FakeNetPeers         _peers{ NetPeerRole::Server };
        GameFlagsReplicationServer _server{};
        GameFlagsReplicationClient _arrReplica[FlagWorld::kMaxPlayer]{};
        RemoteControllerComponent* _arrRemote[FlagWorld::kMaxPlayer]{};

        FlagNetFixture()
        {
            _peers.setWorldGeneration( kGeneration );
            _server.initialize( &_peers );
            for ( uint32 index = 0; index < FlagWorld::kMaxPlayer; ++index )
            {
                _arrRemote[index] = RemoteControllerComponent::attachForConnection( *_host._arrPlayer[index], static_cast<int32>( index ) );
                SW_REQUIRE_NOT_NULL( _arrRemote[index] );
                SW_REQUIRE_NOT_NULL( _arrClient[index]._arrPlayer[0]->addComponent<PlayerControllerComponent>() );
            }
        }

        void enter( int32 connectionID )
        {
            _peers.connectInWorld( connectionID );
            _server.onPeerEnteredWorld( connectionID );
        }

        void leave( int32 connectionID )
        {
            _peers.drop( connectionID );
            _server.onPeerLeftWorld( connectionID );
        }

        /** @brief 서버가 한 번 돌고, 보낸 것을 그 연결의 클라이언트에 넘겨 맞춥니다. 보낸 연결 번호들을 돌려줍니다. */
        vector<int32> sync()
        {
            _server.update( *_host._pState, _host._manager );
            vector<int32> listTarget;
            for ( const test::FakeNetPeers::Sent& sent : _peers.takeSent() )
            {
                listTarget.push_back( sent._connectionID );
                SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( _arrReplica[sent._connectionID], 0, sent._bytes, sent._channel ) == NetHandleResult::Handled );
            }
            for ( uint32 index = 0; index < FlagWorld::kMaxPlayer; ++index )
            {
                _arrReplica[index].update( *_arrClient[index]._pState, _arrClient[index]._manager );
            }
            return listTarget;
        }
    };
} // namespace

/** @brief [GameFlagsReplicationTest] 결함: 클라이언트의 플래그가 늘 0 이라 조건식이 서버와 다른 답을 냈다. 월드는 모두, 파티는 그 파티원, 개인은 그 플레이어만 받고 조건식이 서버와 같은 값을 읽는다 */
SW_TEST_CASE( GameFlagsReplicationTest, EachScopeReachesOnlyThoseWhoShareIt )
{
    FlagNetFixture fixture;
    fixture._host.setFlag( 0, fixture._world, 3 );
    fixture._host.setFlag( 0, fixture._party, 4 );
    fixture._host.setFlag( 0, fixture._player, 5 );
    fixture._host.setFlag( 2, fixture._party, 6 );
    fixture._host.setFlag( 2, fixture._player, 7 );
    for ( int32 connectionID = 0; connectionID < 3; ++connectionID )
    {
        fixture.enter( connectionID );
    }
    SW_EXPECT_TRUE( fixture.sync().empty() ); // 막 들어온 연결의 플레이어는 이 프레임의 뒤에 정해진다
    SW_EXPECT_TRUE( ( fixture.sync() == vector<int32>{ 0, 1, 2 } ) );

    const utf8* const arrExpected[] = { "flag(flagNetTest.world) == 3 && flag(flagNetTest.party) == 4 && flag(flagNetTest.player) == 5",
                                        "flag(flagNetTest.world) == 3 && flag(flagNetTest.party) == 4 && !flag(flagNetTest.player)",
                                        "flag(flagNetTest.world) == 3 && flag(flagNetTest.party) == 6 && flag(flagNetTest.player) == 7" };
    for ( uint32 index = 0; index < FlagWorld::kMaxPlayer; ++index )
    {
        SW_EXPECT_TRUE( fixture._host.check( index, arrExpected[index] ) );
        SW_EXPECT_TRUE( fixture._arrClient[index].check( 0, arrExpected[index] ) );
    }

    // 바뀐 범위를 보는 연결에만 다시 보낸다
    fixture._host.setFlag( 1, fixture._player, 8 );
    SW_EXPECT_TRUE( ( fixture.sync() == vector<int32>{ 1 } ) );
    fixture._host.setFlag( 1, fixture._party, 0 );
    SW_EXPECT_TRUE( ( fixture.sync() == vector<int32>{ 0, 1 } ) );
    SW_EXPECT_TRUE( fixture._arrClient[0].check( 0, "!flag(flagNetTest.party) && flag(flagNetTest.player) == 5" ) );
    SW_EXPECT_TRUE( fixture._arrClient[1].check( 0, "!flag(flagNetTest.party) && flag(flagNetTest.player) == 8" ) );
    SW_EXPECT_TRUE( fixture._arrClient[2].check( 0, "flag(flagNetTest.party) == 6 && flag(flagNetTest.player) == 7" ) );
    SW_EXPECT_TRUE( fixture.sync().empty() );
}

/** @brief [GameFlagsReplicationTest] 클라이언트의 표는 서버의 사본이다. 세운 플래그가 없어도 첫 본문이 가서 클라이언트에 남은 값을 지우고, 클라이언트가 쓴 값은 다음 갱신에 서버의 값으로 돌아온다 */
SW_TEST_CASE( GameFlagsReplicationTest, ClientTablesFollowTheServer )
{
    FlagNetFixture fixture;
    FlagWorld&     client = fixture._arrClient[0];
    client.setFlag( 0, fixture._world, 9 );
    client.setFlag( 0, fixture._player, 9 );
    (void)fixture.sync();
    SW_EXPECT_TRUE( client.check( 0, "flag(flagNetTest.world) == 9" ) ); // 첫 본문을 받기 전에는 건드리지 않는다

    fixture.enter( 0 );
    (void)fixture.sync();
    SW_EXPECT_TRUE( ( fixture.sync() == vector<int32>{ 0 } ) );
    SW_EXPECT_TRUE( client.check( 0, "!flag(flagNetTest.world) && !flag(flagNetTest.player)" ) );

    fixture._host.setFlag( 0, fixture._world, 2 );
    (void)fixture.sync();
    client.setFlag( 0, fixture._world, 99 );
    client.setFlag( 0, fixture._party, 99 );
    SW_EXPECT_TRUE( fixture.sync().empty() );
    SW_EXPECT_TRUE( client.check( 0, "flag(flagNetTest.world) == 2 && !flag(flagNetTest.party)" ) );
}

/** @brief [GameFlagsReplicationTest] 연결 번호를 이어받은 사람은 앞사람의 파티 · 개인 플래그를 받지 않는다. 앞사람의 조종자가 아직 번호를 놓지 않은 갱신에서도 그렇다 */
SW_TEST_CASE( GameFlagsReplicationTest, ReusedConnectionDoesNotInheritThePlayer )
{
    FlagNetFixture fixture;
    fixture._host.setFlag( 0, fixture._world, 3 );
    fixture._host.setFlag( 0, fixture._party, 4 );
    fixture._host.setFlag( 0, fixture._player, 5 );
    fixture.enter( 0 );
    (void)fixture.sync();
    (void)fixture.sync();
    SW_REQUIRE_TRUE( fixture._arrClient[0].check( 0, "flag(flagNetTest.player) == 5" ) );

    fixture.leave( 0 );
    fixture.enter( 0 );
    SW_EXPECT_TRUE( fixture.sync().empty() );
    fixture._arrRemote[0]->releaseConnection();
    SW_EXPECT_TRUE( ( fixture.sync() == vector<int32>{ 0 } ) );
    SW_EXPECT_TRUE( fixture._arrClient[0].check( 0, "flag(flagNetTest.world) == 3 && !flag(flagNetTest.party) && !flag(flagNetTest.player)" ) );
}

/** @brief [GameFlagsReplicationTest] 본문 하나의 상한을 넘는 플래그는 여러 본문으로 나눠 모두 간다 */
SW_TEST_CASE( GameFlagsReplicationTest, FlagsOverOneBodyAreSplit )
{
    FlagNetFixture   fixture;
    constexpr uint32 kFlagCount = GameFlagsStateBody::kMaxFlag + 1;
    for ( uint32 index = 0; index < kFlagCount; ++index )
    {
        utf8 arrName[constant::buffer::kMax64]{};
        formatstring( arrName, constant::buffer::kMax64, "flagNetTest.many%#", index );
        fixture._host.setFlag( 0, test::TestRunner::declareTestFlag( arrName ), 1 );
    }
    fixture.enter( 0 );
    (void)fixture.sync();
    SW_EXPECT_TRUE( ( fixture.sync() == vector<int32>{ 0, 0 } ) );
    SW_EXPECT_EQUAL( size_t{ kFlagCount }, fixture._arrClient[0]._pState->getFlags().getCount() );
}

/** @brief [GameFlagsReplicationTest] 본문은 왕복하고 잘리거나 남으면 거절된다. 상한을 넘는 플래그 수 · 이름 길이는 싣지 못한다. 선언 표에 없는 이름은 버리고 나머지는 받는다 */
SW_TEST_CASE( GameFlagsReplicationTest, BodyIsStrictAndUnknownNamesAreDropped )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    SW_EXPECT_LOG( "GameFlags.ReplicatedFlagUndeclared" );
    FlagNetFixture     fixture;
    GameFlagsStateBody body;
    body._bFirst = true;
    body._listFlag.push_back( GameFlagNetEntry{ "flagNetTest.undeclared", 1 } );
    body._listFlag.push_back( GameFlagNetEntry{ "flagNetTest.world", -7 } );
    test::NetBodyTestUtil::expectStrict<GameFlagsStateDesc>( body );
    SW_EXPECT_TRUE( fixture._arrReplica[0].receive( NetMessageKey<GameFlagsStateMessage>{}, NetMessageContext{}, body ) == NetHandleResult::Handled );
    (void)fixture.sync();
    SW_EXPECT_EQUAL( -7, fixture._arrClient[0]._pState->getFlags().getFlag( fixture._world ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture._arrClient[0]._pState->getFlags().getCount() );

    GameFlagsStateBody longName;
    longName._listFlag.resize( 1 );
    longName._listFlag[0]._name.assign( GameFlagNetEntry::kMaxNameLength, 'a' );
    test::NetBodyTestUtil::expectStrict<GameFlagsStateDesc>( longName );
    longName._listFlag[0]._name.push_back( 'a' );
    test::NetBodyTestUtil::expectWriteRefused<GameFlagsStateDesc>( longName );
    GameFlagsStateBody crowded;
    crowded._listFlag.resize( GameFlagsStateBody::kMaxFlag + 1 );
    test::NetBodyTestUtil::expectWriteRefused<GameFlagsStateDesc>( crowded );
}

/** @brief [GameFlagsReplicationTest] 판 상태는 넷 링크가 오른 월드에서 스스로 처리기를 달고 틱마다 맞춘다. 판이 열리기 전에 온 본문도 잃지 않는다 */
SW_TEST_CASE( GameFlagsReplicationTest, StateComponentReceivesEvenBeforeItOpens )
{
    FlagNetFixture fixture;
    fixture._host.setFlag( 0, fixture._world, 3 );
    fixture.enter( 0 );
    fixture._server.update( *fixture._host._pState, fixture._host._manager );
    fixture._server.update( *fixture._host._pState, fixture._host._manager );
    const vector<test::FakeNetPeers::Sent> listSent = fixture._peers.takeSent();
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSent.size() );

    constexpr GameSeconds     kFrameTime{ 1.0f / 60.0f };
    GameObjectManager         manager;
    SceneNetLinkTestBinding   link{ manager, NetPeerRole::Client };
    GameStateComponent* const pState = manager.createGameObject( hashed_string( "Town" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_NOT_NULL( pState );
    manager.beginPlay();
    manager.update( kFrameTime );
    SW_REQUIRE_TRUE( link.deliver( listSent[0]._bytes ) == NetHandleResult::Handled );
    SW_REQUIRE_TRUE( pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    manager.update( kFrameTime );
    SW_EXPECT_EQUAL( 3, pState->getFlags().getFlag( fixture._world ) );
    manager.endPlay();
    SW_EXPECT_TRUE( link.deliver( listSent[0]._bytes ) == NetHandleResult::NotMine ); // 등록이 풀렸다
}

SW_TEST_FILE_END()
