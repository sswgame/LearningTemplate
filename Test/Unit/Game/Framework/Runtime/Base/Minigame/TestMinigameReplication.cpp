// MinigameReplicationTest — 서버가 들어간 하위 레벨 미니게임의 목록 복제와 준비 확인: 들어온 연결은 비었어도 목록을 받고, 서버는 월드에 있는 연결이 모두 답할 때까지(떠난 연결 · 한도 제외) 짓지 않으며,
// 클라이언트는 깨진 목록 · 경로가 될 수 있는 이름을 받지 않는다(nogpu, 연결 없음 — 가짜 상대).
#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationClient.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationServer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/Message/INetMessageHandlerTestAccess.h"

SW_TEST_FILE_BEGIN( TestMinigameReplication )

using namespace sw;

namespace
{
    struct MinigameReplicationTestUtil
    {
        static constexpr MonotonicNanoseconds kStart{};
        static constexpr MonotonicNanoseconds kDeadline{ 1000 };

        /** @brief 본문 앞에 종류 · 월드 세대를 붙입니다. */
        template <typename TKey>
        static vector<uint8> makeMessage( const typename MinigameNetMessage::Table::MessageOf<TKey>::Body& body )
        {
            vector<uint8>       bytes{ MinigameNetMessage::Table::getTypeOf<TKey>(), uint8{ 0 } };
            const vector<uint8> bodyBytes = test::NetBodyTestUtil::write<MinigameNetMessage::Table::MessageOf<TKey>>( body );
            bytes.insert( bytes.end(), bodyBytes.begin(), bodyBytes.end() );
            return bytes;
        }

        /** @brief 서버가 보낸 메시지(종류 · 월드 세대 · 본문)를 클라이언트 처리기에 넘깁니다. */
        static NetHandleResult deliver( MinigameReplicationClient& client, const test::FakeNetPeers::Sent& sent )
        {
            return INetMessageHandlerTestAccess::handleMessage( client, 0, sent._bytes );
        }

        static NetHandleResult sendReady( MinigameReplicationServer& server, int32 connectionID, uint32 entryID, bool bLoaded )
        {
            return INetMessageHandlerTestAccess::handleMessage( server, connectionID, makeMessage<MinigameNetReadyMessage>( MinigameReadyBody{ entryID, bLoaded } ) );
        }

        static MinigameNetEntry makeEntry( string_view name, uint32 entryID, float32 x )
        {
            return MinigameNetEntry{ string( name ), SubLevelPlacement{ float3{ x, 0.0f, 0.0f }, float3{} }, entryID, SW_TRUE };
        }

        /** @brief 항목 하나짜리 목록을 받게 합니다. */
        static NetHandleResult receiveState( MinigameReplicationClient& client, string_view name, uint32 entryID )
        {
            return INetMessageHandlerTestAccess::handleMessage( client, 0, makeMessage<MinigameNetStateMessage>( MinigameStateBody{ { makeEntry( name, entryID, 4.0f ) } } ) );
        }
    };
    using Util = MinigameReplicationTestUtil;
} // namespace

/** @brief [MinigameReplicationTest] 월드에 들어온 연결은 목록이 비었어도 한 번 받고, 늦게 들어오면 이미 들어간 하위 레벨을 자리 · 짓기 여부까지 그대로 받는다 */
SW_TEST_CASE( MinigameReplicationTest, JoiningPeersReceiveTheWholeList )
{
    test::FakeNetPeers        serverPeers{ NetPeerRole::Server };
    test::FakeNetPeers        clientPeers{ NetPeerRole::Client };
    MinigameReplicationServer server;
    MinigameReplicationClient client;
    server.initialize( &serverPeers );
    client.initialize( &clientPeers );
    serverPeers.connectInWorld( 0 );
    server.onPeerEnteredWorld( 0 );
    server.update();
    vector<test::FakeNetPeers::Sent> listSent = serverPeers.takeSent();
    SW_REQUIRE_EQUAL( size_t( 1 ), listSent.size() );
    SW_EXPECT_FALSE( client.isKnown() );
    SW_REQUIRE_TRUE( Util::deliver( client, listSent[0] ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( client.isKnown() );
    SW_EXPECT_TRUE( client.getEntries().empty() );

    SubLevelPlacement placement;
    placement._position = float3{ 1.0f, 2.0f, 3.0f };
    placement._rotation = float3{ 0.0f, 0.5f, 0.0f };
    SW_REQUIRE_TRUE( server.addEntry( "cardtable", placement, true, Util::kDeadline ) );
    server.update();
    (void)serverPeers.takeSent();
    server.update();
    SW_EXPECT_TRUE( serverPeers.takeSent().empty() ); // 바뀐 것이 없으면 보내지 않는다

    serverPeers.connectInWorld( 1 );
    server.onPeerEnteredWorld( 1 );
    server.update();
    listSent = serverPeers.takeSent();
    SW_REQUIRE_EQUAL( size_t( 1 ), listSent.size() ); // 들어온 연결에만
    SW_EXPECT_EQUAL( 1, listSent[0]._connectionID );
    client.onWorldOpened( 2 );
    SW_EXPECT_FALSE( client.isKnown() );
    SW_REQUIRE_TRUE( Util::deliver( client, listSent[0] ) == NetHandleResult::Handled );
    SW_REQUIRE_EQUAL( size_t( 1 ), client.getEntries().size() );
    SW_EXPECT_EQUAL( string( "cardtable" ), client.getEntries()[0]._name );
    SW_EXPECT_TRUE( client.getEntries()[0]._placement._position == placement._position );
    SW_EXPECT_TRUE( client.getEntries()[0]._placement._rotation == placement._rotation );
    SW_EXPECT_TRUE( client.getEntries()[0]._bReleased == SW_TRUE );

    server.removeEntry( "cardtable" );
    server.update();
    SW_EXPECT_EQUAL( size_t( 2 ), serverPeers.takeSent().size() ); // 둘 다
}

/** @brief [MinigameReplicationTest] 서버는 월드에 있는 연결이 모두 답해야 짓는다 — 읽지 못했다는 답 · 떠남도 답이고, 모르는 번호 · 다른 연결의 답은 세지 않는다. 답하지 않는 연결은 한도까지만 기다린다 */
SW_TEST_CASE( MinigameReplicationTest, ServerWaitsForEveryPeerWithinTheLimit )
{
    SW_EXPECT_LOG( "MinigameReplication.ClientNotLoaded" );
    SW_EXPECT_LOG( "MinigameReplication.NotEveryoneReady" );
    test::FakeNetPeers        peers{ NetPeerRole::Server };
    MinigameReplicationServer server;
    server.initialize( &peers );
    for ( const int32 connectionID : { 0, 1, 2 } )
    {
        peers.connectInWorld( connectionID );
        server.onPeerEnteredWorld( connectionID );
    }
    SW_REQUIRE_TRUE( server.addEntry( "cardtable", SubLevelPlacement{}, false, Util::kDeadline ) );
    const uint32 entryID = server.getEntries()[0]._entryID;
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    SW_EXPECT_TRUE( Util::sendReady( server, 0, entryID, true ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( Util::sendReady( server, 0, entryID, true ) == NetHandleResult::Handled ); // 두 번째 답
    SW_EXPECT_TRUE( Util::sendReady( server, 1, entryID + 7u, true ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( Util::sendReady( server, 9, entryID, true ) == NetHandleResult::Handled );
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    SW_EXPECT_TRUE( Util::sendReady( server, 1, entryID, false ) == NetHandleResult::Handled ); // 읽지 못했다 — 기다리지 않는다
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    server.onPeerLeftWorld( 2 );
    SW_EXPECT_TRUE( server.isReady( "cardtable", Util::kStart ) );
    server.releaseEntry( "cardtable" );
    SW_EXPECT_TRUE( server.getEntries()[0]._bReleased == SW_TRUE );

    // 답하지 않는 연결 하나가 서버를 붙잡지 못한다.
    SW_REQUIRE_TRUE( server.addEntry( "themepark", SubLevelPlacement{}, false, Util::kDeadline ) );
    SW_EXPECT_FALSE( server.isReady( "themepark", Util::kDeadline - Duration::fromNanoseconds( 1 ) ) );
    SW_EXPECT_TRUE( server.isReady( "themepark", Util::kDeadline ) );
    server.releaseEntry( "themepark" );
    SW_EXPECT_TRUE( server.getEntries()[1]._bReleased == SW_TRUE );
}

/** @brief [MinigameReplicationTest] 기다리는 동안 들어온 연결도 함께 기다린다 */
SW_TEST_CASE( MinigameReplicationTest, PeerJoiningDuringTheWaitIsAwaited )
{
    test::FakeNetPeers        peers{ NetPeerRole::Server };
    MinigameReplicationServer server;
    server.initialize( &peers );
    SW_REQUIRE_TRUE( server.addEntry( "cardtable", SubLevelPlacement{}, false, Util::kDeadline ) );
    SW_EXPECT_TRUE( server.isReady( "cardtable", Util::kStart ) ); // 아무도 없다
    peers.connectInWorld( 0 );
    server.onPeerEnteredWorld( 0 );
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    SW_EXPECT_TRUE( Util::sendReady( server, 0, server.getEntries()[0]._entryID, true ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( server.isReady( "cardtable", Util::kStart ) );
}

/** @brief [MinigameReplicationTest] 클라이언트는 경로가 될 수 있는 이름 · 번호 없거나 겹치는 항목을 받지 않고, 받아 둔 목록은 그대로다. 서버도 그런 이름을 싣지 않는다 */
SW_TEST_CASE( MinigameReplicationTest, HostileListIsRefused )
{
    SW_EXPECT_LOG( "MinigameReplication.EntryRefused" );
    MinigameReplicationClient client;
    SW_REQUIRE_TRUE( Util::receiveState( client, "cardtable", 1 ) == NetHandleResult::Handled );
    for ( const string_view name : { string_view( "../secret" ), string_view( "a/b" ), string_view( "" ), string_view( "Card" ), string_view( "c:d" ) } )
    {
        SW_EXPECT_TRUE( Util::receiveState( client, name, 2 ) == NetHandleResult::Malformed );
    }
    SW_EXPECT_TRUE( Util::receiveState( client, "cardtable", 0 ) == NetHandleResult::Malformed );
    const MinigameStateBody twice{
        { Util::makeEntry( "cardtable", 2, 0.0f ), Util::makeEntry( "themepark", 2, 0.0f ) }
    };
    SW_EXPECT_TRUE( INetMessageHandlerTestAccess::handleMessage( client, 0, Util::makeMessage<MinigameNetStateMessage>( twice ) ) == NetHandleResult::Malformed );
    SW_REQUIRE_EQUAL( size_t( 1 ), client.getEntries().size() );
    SW_EXPECT_EQUAL( 1u, client.getEntries()[0]._entryID );

    test::FakeNetPeers        peers{ NetPeerRole::Server };
    MinigameReplicationServer server;
    server.initialize( &peers );
    SW_EXPECT_FALSE( server.addEntry( "../secret", SubLevelPlacement{}, true, Util::kDeadline ) );
}

/** @brief [MinigameReplicationTest] 본문은 빈 목록 · 채운 목록 모두 그대로 돌아오고 잘림 · 남는 바이트를 거절하며, 상한을 넘는 목록 · 이름과 유한하지 않은 자리는 쓰지 않는다 */
SW_TEST_CASE( MinigameReplicationTest, BodiesAreStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    using Bodies = test::NetBodyTestUtil;
    Bodies::expectStrict<MinigameNetMessage::Table::MessageOf<MinigameNetReadyMessage>>( MinigameReadyBody{ 300u, true } );
    Bodies::expectStrict<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{} );
    Bodies::expectStrict<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{ { Util::makeEntry( "cardtable", 1, 1.0f ), Util::makeEntry( "themepark", 2, -1.0f ) } } );
    MinigameStateBody tooMany;
    tooMany._listEntry.resize( MinigameNetMessage::kMaxEntry + 1u );
    Bodies::expectWriteRefused<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( tooMany );
    const string longName( static_cast<size_t>( MinigameNetMessage::kMaxNameLength ) + 1u, 'a' );
    Bodies::expectWriteRefused<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{ { Util::makeEntry( longName, 1, 0.0f ) } } );
    Bodies::expectWriteRefused<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{ { Util::makeEntry( "cardtable", 1, std::numeric_limits<float32>::infinity() ) } } );
}

SW_TEST_FILE_END()
