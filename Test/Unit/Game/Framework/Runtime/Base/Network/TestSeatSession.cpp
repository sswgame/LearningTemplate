// SeatSessionTest — 자리 기반 여러 사람 플레이의 전송 규약: 들어온 연결의 자리 배정, 입력 자르기, 행동의 자리 도장, 낡은 상태 버리기, 음성 속도 제한(nogpu, 연결 없음 — 가짜 상대).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Foundation/Compression/VoiceChatFormat.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/NetTestUtil.h"

SW_TEST_FILE_BEGIN( TestSeatSession )

using namespace sw;

namespace
{
    struct SeatSessionTestFixture
    {
        static constexpr int32   kSeatCount = 3;
        static constexpr int32   kHostSeats = 1;
        static constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

        test::FakeNetPeers _serverPeers{ NetPeerRole::Server };
        test::FakeNetPeers _clientPeers{ NetPeerRole::Client };
        SeatSessionServer  _server{};
        SeatSessionClient  _client{};

        SeatSessionTestFixture()
        {
            _server.initialize( &_serverPeers, kSeatCount, kHostSeats );
            _client.initialize( &_clientPeers );
            _serverPeers.setWorldGeneration( 1 );
            _clientPeers.setWorldGeneration( 1 ); // 클라이언트의 월드 범위 메시지는 세대가 0 이면 나가지 않는다
            _clientPeers.connectInWorld( 0 );
        }

        void join( int32 connectionID )
        {
            _serverPeers.connectInWorld( connectionID );
            _server.onPeerEnteredWorld( connectionID );
        }

        /** @brief 서버가 @p connectionID 에 보낸 것을 클라이언트에 넘깁니다. */
        void deliverToClient( int32 connectionID )
        {
            for ( const test::FakeNetPeers::Sent& sent : _serverPeers.takeSent() )
            {
                if ( sent._connectionID == connectionID )
                    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( _client, 0, sent._bytes ) == NetHandleResult::Handled );
            }
        }

        void deliverToServer( int32 connectionID )
        {
            for ( const test::FakeNetPeers::Sent& sent : _clientPeers.takeSent() )
            {
                SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( _server, connectionID, sent._bytes ) == NetHandleResult::Handled );
            }
        }
    };
} // namespace

/** @brief [SeatSessionTest] 들어온 연결은 호스트 몫 뒤의 빈 자리를 받고, 자리가 다 차면 구경만 한다. 떠난 자리는 다시 쓴다 */
SW_TEST_CASE( SeatSessionTest, PeersTakeFreeSeatsAfterTheHost )
{
    SeatSessionTestFixture fixture;
    fixture.join( 0 );
    fixture.join( 1 );
    fixture.join( 2 );
    SW_EXPECT_EQUAL( uint32{ 0b110 }, fixture._server.getRemoteMask() );
    fixture._server.flush( 0.0f );
    fixture.deliverToClient( 1 );
    SW_EXPECT_EQUAL( 2, fixture._client.getSeat() );
    fixture._server.onPeerLeftWorld( 0 );
    SW_EXPECT_EQUAL( uint32{ 0b100 }, fixture._server.getRemoteMask() );
    fixture.join( 3 );
    SW_EXPECT_EQUAL( uint32{ 0b110 }, fixture._server.getRemoteMask() );
}

/** @brief [SeatSessionTest] 걸음은 길이 1 로 잘리고, 행동은 보낸 연결의 자리로 찍힌다 */
SW_TEST_CASE( SeatSessionTest, InputIsClampedAndActionsCarryTheSendersSeat )
{
    SeatSessionTestFixture fixture;
    fixture.join( 0 );
    fixture._server.flush( 0.0f );
    fixture.deliverToClient( 0 );
    SeatInput input;
    input._move = float2{ 50.0f, 0.0f };
    fixture._client.sendInput( input );
    fixture._client.sendAction( 7, -1 );
    fixture.deliverToServer( 0 );
    const SeatInput* pReceived = fixture._server.findInput( 1 );
    SW_REQUIRE_TRUE( pReceived != nullptr );
    SW_EXPECT_NEAR( 1.0f, pReceived->_move._x, SeatSessionTestFixture::kTolerance );
    const vector<SeatAction> listAction = fixture._server.takeActions();
    SW_REQUIRE_EQUAL( size_t( 1 ), listAction.size() );
    SW_EXPECT_EQUAL( 1, listAction[0]._seat );
    SW_EXPECT_EQUAL( uint32{ 7 }, listAction[0]._action );
    SW_EXPECT_EQUAL( -1, listAction[0]._argument );
}

/** @brief [SeatSessionTest] 늦게 온 낡은 입력은 더 새 입력을 덮지 않는다 */
SW_TEST_CASE( SeatSessionTest, OlderInputNeverReplacesANewerOne )
{
    SeatSessionTestFixture fixture;
    fixture.join( 0 );
    fixture._server.flush( 0.0f );
    fixture.deliverToClient( 0 );
    SeatInput input;
    input._buttonMask                                    = 1u;
    const uint32                           firstSequence = fixture._client.sendInput( input );
    const vector<test::FakeNetPeers::Sent> listFirst     = fixture._clientPeers.takeSent();
    input._buttonMask                                    = 2u;
    SW_EXPECT_TRUE( fixture._client.sendInput( input ) > firstSequence );
    fixture.deliverToServer( 0 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( fixture._server, 0, listFirst[0]._bytes ) == NetHandleResult::Handled );
    const SeatInput* pReceived = fixture._server.findInput( 1 );
    SW_REQUIRE_TRUE( pReceived != nullptr );
    SW_EXPECT_EQUAL( uint32{ 2 }, pReceived->_buttonMask );
}

/** @brief [SeatSessionTest] 늦게 온 낡은 상태는 버리고, 레코드는 바뀐 것만 보내며 늦게 들어온 연결도 받는다 */
SW_TEST_CASE( SeatSessionTest, StaleStateIsDroppedAndRecordsReachLateJoiners )
{
    SeatSessionTestFixture  fixture;
    const vector<uint8> record{ uint8{ 9 } };
    fixture._server.publishRecord( 4, record ); // 연결이 들어오기 전에 낸 값
    fixture.join( 0 );
    fixture._server.flush( 0.0f );
    fixture.deliverToClient( 0 );
    const vector<SeatRecord> listRecord = fixture._client.takeRecords();
    SW_REQUIRE_EQUAL( size_t( 1 ), listRecord.size() );
    SW_EXPECT_TRUE( listRecord[0]._bytes == record );
    fixture._server.publishRecord( 4, record );
    SW_EXPECT_TRUE( fixture._serverPeers.takeSent().empty() );

    fixture._server.sendState( 1, vector<uint8>{ uint8{ 1 } } );
    const vector<test::FakeNetPeers::Sent> listFirst = fixture._serverPeers.takeSent();
    fixture._server.sendState( 1, vector<uint8>{ uint8{ 2 } } );
    fixture.deliverToClient( 0 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( fixture._client, 0, listFirst[0]._bytes ) == NetHandleResult::Handled );
    vector<uint8> state;
    SW_REQUIRE_TRUE( fixture._client.takeState( state ) );
    SW_EXPECT_TRUE( state == vector<uint8>{ uint8{ 2 } } );
}

/** @brief [SeatSessionTest] 결함: 레코드(4096 B · 80 종류)와 상태(4096 B)가 코드 상수를 넘으면 오류만 남기고 가지 않았다. 옛 상한을 넘는 레코드 · 상태도 나뉘어 끝까지 도착한다 */
SW_TEST_CASE( SeatSessionTest, RecordsAndStatePastTheOldCapsArriveWhole )
{
    SeatSessionTestFixture fixture;
    fixture.join( 0 );
    vector<uint8> record( 300000 );
    for ( size_t index = 0; index < record.size(); ++index )
    {
        record[index] = static_cast<uint8>( index * 7 );
    }
    constexpr uint32 kRecordCount = 300;
    for ( uint32 key = 1; key < kRecordCount; ++key )
    {
        fixture._server.publishRecord( key, vector<uint8>{ static_cast<uint8>( key ) } );
    }
    fixture._server.publishRecord( kRecordCount, record );
    vector<uint8> state = record;
    state.push_back( uint8{ 42 } );
    fixture._server.sendState( 1, state );

    constexpr int32 kFrameCount = 64; // 신뢰 창이 차면 다음 `flush` 가 잇는다
    for ( int32 frame = 0; frame < kFrameCount; ++frame )
    {
        fixture._server.flush( 0.0f );
        fixture.deliverToClient( 0 );
    }
    const vector<SeatRecord> listRecord = fixture._client.takeRecords();
    SW_REQUIRE_EQUAL( static_cast<size_t>( kRecordCount ), listRecord.size() );
    SW_EXPECT_EQUAL( uint32{ 1 }, listRecord.front()._key );
    SW_EXPECT_TRUE( listRecord.back()._bytes == record );
    vector<uint8> received;
    SW_REQUIRE_TRUE( fixture._client.takeState( received ) );
    SW_EXPECT_TRUE( received == state );
}

/** @brief [SeatSessionTest] 음성은 빈 것 · 상한 초과를 보내지 않고, 몰아 보낸 패킷은 몫만큼만 남으며 순번이 이어진다 */
SW_TEST_CASE( SeatSessionTest, VoiceIsSizeCheckedAndRateLimited )
{
    SeatSessionTestFixture fixture;
    fixture.join( 0 );
    fixture._server.flush( 0.0f );
    fixture.deliverToClient( 0 );
    fixture._client.sendVoice( vector<uint8>{} );
    fixture._client.sendVoice( vector<uint8>( VoiceChatFormat::kMaxPacketBytes + 1, uint8{ 0 } ) );
    SW_EXPECT_TRUE( fixture._clientPeers.takeSent().empty() );
    const int32         sendCount = static_cast<int32>( SeatSessionMessage::kVoiceBurstBlocks ) * 2;
    const vector<uint8> packet( 40, uint8{ 7 } );
    for ( int32 index = 0; index < sendCount; ++index )
    {
        fixture._client.sendVoice( packet );
    }
    fixture.deliverToServer( 0 );
    const vector<SeatHeardBody> listVoice = fixture._server.takeVoice();
    SW_REQUIRE_EQUAL( static_cast<size_t>( SeatSessionMessage::kVoiceBurstBlocks ), listVoice.size() );
    SW_EXPECT_EQUAL( 1, listVoice.front()._seat );
    SW_EXPECT_EQUAL( uint32{ 1 }, listVoice.front()._sequence );
    SW_EXPECT_EQUAL( static_cast<uint32>( listVoice.size() ), listVoice.back()._sequence );
}

/** @brief [SeatSessionTest] 다시 온 음성 패킷은 버리고, 넘겨받은 쪽은 흐름 · 순번 · 감쇠를 그대로 받으며 잘린 메시지는 거절한다 */
SW_TEST_CASE( SeatSessionTest, VoiceReplaysAreDroppedAndTruncatedHeardIsRejected )
{
    SeatSessionTestFixture fixture;
    fixture.join( 0 );
    fixture._server.flush( 0.0f );
    fixture.deliverToClient( 0 );
    const vector<uint8> packet( 40, uint8{ 7 } );
    fixture._client.sendVoice( packet );
    const vector<test::FakeNetPeers::Sent> listSent = fixture._clientPeers.takeSent();
    SW_REQUIRE_EQUAL( size_t( 1 ), listSent.size() );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( fixture._server, 0, listSent[0]._bytes ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( fixture._server, 0, listSent[0]._bytes ) == NetHandleResult::Handled );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._server.takeVoice().size() );

    SeatHeardBody block;
    block._bytes    = packet;
    block._gain     = 1.0f;
    block._seat     = 0;
    block._epoch    = 3;
    block._sequence = 9;
    fixture._server.sendHeard( 1, block );
    vector<test::FakeNetPeers::Sent> listHeardSent = fixture._serverPeers.takeSent();
    SW_REQUIRE_EQUAL( size_t( 1 ), listHeardSent.size() );
    vector<uint8> truncated = listHeardSent[0]._bytes;
    truncated.resize( truncated.size() / 2 );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( fixture._client, 0, truncated ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( fixture._client, 0, listHeardSent[0]._bytes ) == NetHandleResult::Handled );
    const vector<SeatHeardBody> listHeard = fixture._client.takeHeard();
    SW_REQUIRE_EQUAL( size_t( 1 ), listHeard.size() );
    SW_EXPECT_EQUAL( uint32{ 3 }, listHeard[0]._epoch );
    SW_EXPECT_EQUAL( uint32{ 9 }, listHeard[0]._sequence );
    SW_EXPECT_TRUE( listHeard[0]._bytes == packet );
}

/** @brief [SeatSessionTest] 본문은 고정 · 가변 모두 값이 그대로 돌아오고 잘림 · 남는 바이트를 거절하며, 상한과 자리 · 조준각 범위를 넘으면 쓰지도 읽지도 않는다 */
SW_TEST_CASE( SeatSessionTest, BodiesAreStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    using Util = test::NetBodyTestUtil;
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionWelcomeMessage>>( SeatWelcomeBody{ SeatSessionMessage::kNoSeat } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionWelcomeMessage>>( SeatWelcomeBody{ SeatSessionMessage::kMaxSeatCount - 1 } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionInputMessage>>( SeatInput{ float2{ 0.5f, -1.0f }, -3.0f, 1.5f, 0xFFFFFFFFu, 300u } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionActionMessage>>( SeatActionBody{ 7u, -1 } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionStateMessage>>( SeatStateBody{ 1u, NetStatePiece{} } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionStateMessage>>( SeatStateBody{ 1u, NetStatePiece::make( vector<uint8>{ uint8{ 1 }, uint8{ 255 } }, 0 ) } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionRecordMessage>>( SeatRecordBody{ 4u, NetStatePiece::make( vector<uint8>{ uint8{ 9 } }, 0 ) } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionVoiceMessage>>( SeatVoiceBody{ 2u, { uint8{ 3 }, uint8{ 4 } } } );
    Util::expectStrict<SeatSessionMessage::Table::MessageOf<SeatSessionHeardMessage>>( SeatHeardBody{ SeatSessionMessage::kMaxSeatCount - 1, 3u, 9u, 1.0f, { uint8{ 5 } } } );

    Util::expectWriteRefused<SeatSessionMessage::Table::MessageOf<SeatSessionWelcomeMessage>>( SeatWelcomeBody{ SeatSessionMessage::kMaxSeatCount } );
    Util::expectWriteRefused<SeatSessionMessage::Table::MessageOf<SeatSessionInputMessage>>( SeatInput{ float2{}, 101.0f, 0.0f, 0u, 1u } );
    Util::expectWriteRefused<SeatSessionMessage::Table::MessageOf<SeatSessionVoiceMessage>>( SeatVoiceBody{ 1u, vector<uint8>( VoiceChatFormat::kMaxPacketBytes + 1 ) } );
}

/** @brief [SeatSessionTest] 조작한 상대가 보낸 범위 밖 조준각과 상한을 넘는 음성 길이는 서버가 Malformed 로 거절한다 */
SW_TEST_CASE( SeatSessionTest, HostileBodiesAreRefusedByTheirValue )
{
    BitWriter aim;
    for ( const float32 value : { 0.0f, 0.0f, 101.0f, 0.0f } )
    {
        aim.writeFloat( value );
    }
    aim.writeVarUint( 0u );
    aim.writeVarUint( 1u );
    test::NetBodyTestUtil::expectReadRefused<SeatSessionMessage::Table::MessageOf<SeatSessionInputMessage>>( aim );

    BitWriter voice;
    voice.writeVarUint( 1u );
    voice.writeBits( VoiceChatFormat::kMaxPacketBytes + 1, BitMath::computeBitsRequired( 0, VoiceChatFormat::kMaxPacketBytes ) ); // 길이 칸은 상한의 비트 폭이라 401 도 담긴다
    for ( uint32 index = 0; index <= VoiceChatFormat::kMaxPacketBytes; ++index )
    {
        voice.writeBits( 1u, 8 );
    }
    test::NetBodyTestUtil::expectReadRefused<SeatSessionMessage::Table::MessageOf<SeatSessionVoiceMessage>>( voice );
}

SW_TEST_FILE_END()
