// MatchNetSessionTest — 원격 조작은 보낸 연결과 함께 나오고 연결마다 상한까지만 쌓인다. 제 형식의 바이트만 읽고, 형식이 다른 빌드의 바이트와 표를 함께 쓰는 다른 틀의 줄은 거절한다(nogpu, 루프백 포트 0).
//                       판의 형식 자리에는 바탕에 있는 `REFLECT` 구조체를 쓴다(상태 `NetStatePiece`, 조작 `SeatInput`) — 세션은 형식의 뜻을 모른다.
#include "pch.h"

#define SW_TEST_INTERNAL // 세션을 직접 세우느라 엔진 서비스(`AssetComposition`)를 찾는다
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Base/Network/MatchNetSession.h"
#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Message/NetMessageWriter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestMatchNetSession )

using namespace sw;

namespace
{
    using TestState     = NetStatePiece;
    using TestSession   = MatchNetSession<TestState, SeatInput>;
    using ReceivedInput = TestSession::ReceivedInput;

    /** @brief 연결 @p connectionID 가 버튼 @p buttonMask 를 누른 조작을 보낸 것처럼 넣습니다. */
    void receiveButton( TestSession& session, int32 connectionID, uint32 buttonMask )
    {
        NetMessageContext context;
        context._connectionID = connectionID;
        SeatInput input;
        input._buttonMask = buttonMask;
        SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchInputMessage>{}, context, MatchInputBody{ test::NetBodyTestUtil::packPayload( input ) } ) == NetHandleResult::Handled );
    }

    /** @brief 바이트 @p bytes 를 상태 하나로 받게 합니다. 마지막 조각의 결과를 돌려줍니다. */
    NetHandleResult receiveState( TestSession& session, const vector<uint8>& bytes )
    {
        NetHandleResult result = NetHandleResult::Handled;
        uint32          offset = 0;
        do
        {
            const NetStatePiece piece = NetStatePiece::make( bytes, offset );
            result                    = session.receive( NetMessageKey<MatchStateMessage>{}, NetMessageContext{}, piece );
            offset += static_cast<uint32>( piece._bytes.size() );
        } while ( offset < bytes.size() && result == NetHandleResult::Handled );
        return result;
    }
} // namespace

/** @brief [MatchNetSessionTest] 표의 본문은 그대로 돌아오고 잘림 · 남는 바이트를 거절하며, 상한을 넘는 조작 바이트와 범위 밖 값이 든 형식은 쓰지 않는다 */
SW_TEST_CASE( MatchNetSessionTest, BodiesAreStrict )
{
    using Util  = test::NetBodyTestUtil;
    using Table = MatchNetMessage::Table;
    Util::expectStrict<Table::MessageOf<MatchStateMessage>>( NetStatePiece{ 9u, 7u, { uint8{ 1 }, uint8{ 255 } } } );
    Util::expectStrict<Table::MessageOf<MatchInputMessage>>( MatchInputBody{ { uint8{ 9 } } } );
    Util::expectStrict<Table::MessageOf<MatchJoinMessage>>( MatchJoinBody{} );
    Util::expectStrict<Table::MessageOf<MatchStepMessage>>( MatchStepBody{ 72000u } );
    Util::expectStrict<Table::MessageOf<MatchSeatMessage>>( MatchSeatBody{ 3u } );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    Util::expectWriteRefused<Table::MessageOf<MatchCommandMessage>>( MatchInputBody{ vector<uint8>( MatchInputBody::kMaxInputBytes + 1 ) } );

    SW_EXPECT_LOG( "MatchNet.PayloadOutOfRange" );
    NetMessageWriter writer;
    SeatInput        input;
    SW_EXPECT_TRUE( MatchNetMessage::write<MatchInputMessage>( writer, input ) );
    input._yaw = 101.0f;
    SW_EXPECT_FALSE( MatchNetMessage::write<MatchInputMessage>( writer, input ) );
}

/** @brief [MatchNetSessionTest] 조작은 온 차례대로 보낸 연결과 함께 나오고, 떠난 연결은 꺼내지 않은 조작 대신 떠났다는 알림만 남긴다(남은 연결의 조작은 그대로) */
SW_TEST_CASE( MatchNetSessionTest, InputKeepsItsConnectionAndLeavingReplacesIt )
{
    TestSession session;
    receiveButton( session, 0, 1 );
    receiveButton( session, 1, 2 );
    session.onPeerLeftWorld( 0 );
    vector<ReceivedInput> listInput;
    session.takeInputs( listInput );
    SW_REQUIRE_EQUAL( 2u, listInput.size() );
    SW_EXPECT_TRUE( listInput[0]._connection == 1 && listInput[0]._bLeft == SW_FALSE && listInput[0]._input._buttonMask == 2 );
    SW_EXPECT_TRUE( listInput[1]._connection == 0 && listInput[1]._bLeft == SW_TRUE );
    session.takeInputs( listInput );
    SW_EXPECT_TRUE( listInput.empty() );
}

/** @brief [MatchNetSessionTest] 꺼내지 않은 조작은 연결마다 상한까지만 쌓인다 — 한 연결이 줄을 채워도 다른 연결의 조작과 떠났다는 알림은 들어간다 */
SW_TEST_CASE( MatchNetSessionTest, PendingInputIsBoundedPerConnection )
{
    TestSession session;
    for ( int32 count = 0; count < TestSession::kMaxPendingInput + 10; ++count )
    {
        receiveButton( session, 1, 1 );
    }
    receiveButton( session, 2, 5 );
    session.onPeerLeftWorld( 3 );
    vector<ReceivedInput> listInput;
    session.takeInputs( listInput );
    SW_REQUIRE_EQUAL( static_cast<size_t>( TestSession::kMaxPendingInput ) + 2, listInput.size() );
    SW_EXPECT_EQUAL( 2, listInput[listInput.size() - 2]._connection );
    SW_EXPECT_TRUE( listInput.back()._bLeft == SW_TRUE );
}

/**
 * @brief [MatchNetSessionTest] 받은 마지막 상태를 들고 새 월드가 열리면 잊는다. 해시가 다른 형식 · 잘린 바이트 · 명령 기록 판의 줄은 거절하고 앞 값을 그대로 든다
 * @details 표가 게임의 형식을 모르므로 표의 판은 형식이 다른 빌드를 가르지 못한다 — 바이트 앞의 해시가 그 일을 한다.
 */
SW_TEST_CASE( MatchNetSessionTest, OnlyTheMatchOwnFormatIsRead )
{
    TestSession             session;
    const NetMessageContext context;
    SW_EXPECT_NULL( session.findRemote() );
    const vector<uint8> bytes = test::NetBodyTestUtil::packPayload( TestState{ 9u, 0u, { uint8{ 1 } } } );
    SW_EXPECT_TRUE( receiveState( session, bytes ) == NetHandleResult::Handled );
    SW_REQUIRE_NOT_NULL( session.findRemote() );
    SW_EXPECT_EQUAL( 9u, session.findRemote()->_stateBytes );

    SW_EXPECT_LOG( "MatchNet.SchemaMismatch" );
    SW_EXPECT_TRUE( receiveState( session, test::NetBodyTestUtil::packPayload( SeatInput{} ) ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( receiveState( session, vector<uint8>( bytes.begin(), bytes.end() - 1 ) ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( receiveState( session, vector<uint8>{} ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchStepMessage>{}, context, MatchStepBody{ 1u } ) == NetHandleResult::Malformed );
    SW_REQUIRE_NOT_NULL( session.findRemote() );
    SW_EXPECT_EQUAL( 9u, session.findRemote()->_stateBytes );
    session.onWorldOpened( 1 );
    SW_EXPECT_NULL( session.findRemote() );

    MatchNetSession<TestState> stateOnly; // 조작을 받지 않는 판이다
    SW_EXPECT_TRUE( stateOnly.receive( NetMessageKey<MatchInputMessage>{}, context, MatchInputBody{ test::NetBodyTestUtil::packPayload( SeatInput{} ) } ) == NetHandleResult::Malformed );
}

/**
 * @brief [MatchNetSessionTest] 옛 상한(61440)을 넘는 판 상태도 조각으로 와 그대로 읽힌다. 다 모이기 전에는 앞 상태를 들고, 이어지지 않는 조각은 거절한다
 * @details 고치기 전에는 한 메시지에 들지 않는 상태를 쓰지 못해 클라이언트의 판이 멈췄다.
 */
SW_TEST_CASE( MatchNetSessionTest, StatePastTheOldCapArrivesInPieces )
{
    TestSession         session;
    TestState           state{ 9u, 7u, vector<uint8>( NetStateDelta::kMaxWireStateBytes, uint8{ 3 } ) };
    const vector<uint8> bytes = test::NetBodyTestUtil::packPayload( state );
    SW_REQUIRE_TRUE( bytes.size() > 61440u );
    const NetMessageContext context;
    const NetStatePiece     first = NetStatePiece::make( bytes, 0 );
    SW_REQUIRE_FALSE( first.isWhole() );
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchStateMessage>{}, context, first ) == NetHandleResult::Handled );
    SW_EXPECT_NULL( session.findRemote() );
    SW_EXPECT_TRUE( receiveState( session, bytes ) == NetHandleResult::Handled ); // 새 상태가 처음부터 온다
    SW_REQUIRE_NOT_NULL( session.findRemote() );
    SW_EXPECT_TRUE( session.findRemote()->_bytes == state._bytes );
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchStateMessage>{}, context, NetStatePiece::make( bytes, 1 ) ) == NetHandleResult::Malformed );
}

/** @brief [MatchNetSessionTest] 넷 세션이 없으면 혼자 하는 판으로 열리고, 있으면 영역을 쥐며, 다른 처리기가 쥔 영역은 열지 않다가 놓으면 열린다. 받을 연결은 월드에 든 것뿐이다 */
SW_TEST_CASE( MatchNetSessionTest, OneHandlerHoldsTheRange )
{
    TestSession alone;
    SW_EXPECT_TRUE( alone.open() );
    SW_EXPECT_FALSE( alone.isClient() );
    SW_EXPECT_FALSE( alone.consumeSendTurn( 1.0f, Duration::zero(), true ) );

    NetSessionSubsystem netSession{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    netSession.setRunWireContent( NetSessionWireContent{} );
    ServerConfig               config = test::LoopbackServerConfig::make();
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, netSession.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( netSession.initialize( *params ) );
    SW_REQUIRE_TRUE( netSession.startListening() );
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<NetSessionSubsystem>( &netSession ) );
    game::ScopedGameScope scopedScope( scope );

    TestSession first;
    TestSession second;
    SW_REQUIRE_TRUE( first.open() );
    SW_EXPECT_LOG( "Net.RouterTypeClaimed" );
    SW_EXPECT_LOG( "NetMatchLink.HandlerTaken" );
    SW_EXPECT_FALSE( second.open() );
    first.close();
    SW_REQUIRE_TRUE( second.open() );
    SW_EXPECT_FALSE( second.isClient() );

    vector<int32> listConnection;
    second.collectInWorld( listConnection );
    SW_EXPECT_TRUE( listConnection.empty() );
    netSession.getPeers().setInWorld( 1, true );
    second.collectInWorld( listConnection );
    SW_REQUIRE_EQUAL( 1u, listConnection.size() );
    SW_EXPECT_EQUAL( 1, listConnection[0] );
    SW_EXPECT_TRUE( second.consumeSendTurn( 0.1f, Duration::fromMilliseconds( 100 ), false ) );
    SW_EXPECT_FALSE( second.consumeSendTurn( 0.05f, Duration::fromMilliseconds( 100 ), false ) );
    SW_EXPECT_TRUE( second.consumeSendTurn( 0.0f, Duration::fromMilliseconds( 100 ), true ) );

    second.close();
    netSession.shutdown();
}

/** @brief [MatchNetSessionTest] 첫 조작은 바로 올리고, 바뀐 조작은 50 ms 를 띄우고, 바뀌지 않은 조작도 1 초마다 다시 올린다. 넣지 못한 조작은 다음 걸음에 다시 올린다 */
SW_TEST_CASE( MatchNetSessionTest, InputIsPacedAndRefreshed )
{
    MatchInputPacer pacer;
    SW_EXPECT_TRUE( pacer.isDue( false ) );
    pacer.markSent();
    SW_EXPECT_FALSE( pacer.isDue( true ) );
    pacer.advance( GameSeconds{ 0.06f } );
    SW_EXPECT_TRUE( pacer.isDue( true ) );
    SW_EXPECT_FALSE( pacer.isDue( false ) );
    pacer.advance( GameSeconds{ 0.95f } );
    SW_EXPECT_TRUE( pacer.isDue( false ) );
    pacer.advance( GameSeconds{ 0.01f } );
    SW_EXPECT_TRUE( pacer.isDue( false ) ); // 신뢰 창이 차 넣지 못했다
    pacer.markSent();
    SW_EXPECT_FALSE( pacer.isDue( false ) );
    pacer.reset();
    SW_EXPECT_TRUE( pacer.isDue( false ) );
}

SW_TEST_FILE_END()
