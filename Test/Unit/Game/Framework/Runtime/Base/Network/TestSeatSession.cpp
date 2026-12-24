// SeatSessionTest — 자리 기반 여러 사람 플레이의 전송 규약: 들어온 연결의 자리 배정, 입력 자르기, 행동의 자리 도장, 낡은 상태 버리기, 음성 속도 제한(nogpu, 연결 없음 — 가짜 상대).
#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"

SW_TEST_FILE_BEGIN( TestSeatSession )

using namespace sw;

namespace
{
    struct SeatSessionTestRig
    {
        static constexpr int32   kSeatCount = 3;
        static constexpr int32   kHostSeats = 1;
        static constexpr float32 kTolerance = 1.0e-4f;

        test::FakeNetPeers _serverPeers{ NetPeerRole::Server };
        test::FakeNetPeers _clientPeers{ NetPeerRole::Client };
        SeatSessionServer  _server{};
        SeatSessionClient  _client{};

        SeatSessionTestRig()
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
                    SW_EXPECT_TRUE( _client.handleMessage( 0, sent._bytes ) == NetHandleResult::Handled );
            }
        }

        void deliverToServer( int32 connectionID )
        {
            for ( const test::FakeNetPeers::Sent& sent : _clientPeers.takeSent() )
            {
                SW_EXPECT_TRUE( _server.handleMessage( connectionID, sent._bytes ) == NetHandleResult::Handled );
            }
        }
    };
} // namespace

/** @brief [SeatSessionTest] 들어온 연결은 호스트 몫 뒤의 빈 자리를 받고, 자리가 다 차면 구경만 한다. 떠난 자리는 다시 쓴다 */
SW_TEST_CASE( SeatSessionTest, PeersTakeFreeSeatsAfterTheHost )
{
    SeatSessionTestRig rig;
    rig.join( 0 );
    rig.join( 1 );
    rig.join( 2 );
    SW_EXPECT_EQUAL( uint32{ 0b110 }, rig._server.getRemoteMask() );
    rig._server.flush( 0.0f );
    rig.deliverToClient( 1 );
    SW_EXPECT_EQUAL( 2, rig._client.getSeat() );
    rig._server.onPeerLeftWorld( 0 );
    SW_EXPECT_EQUAL( uint32{ 0b100 }, rig._server.getRemoteMask() );
    rig.join( 3 );
    SW_EXPECT_EQUAL( uint32{ 0b110 }, rig._server.getRemoteMask() );
}

/** @brief [SeatSessionTest] 걸음은 길이 1 로 잘리고, 행동은 보낸 연결의 자리로 찍힌다 */
SW_TEST_CASE( SeatSessionTest, InputIsClampedAndActionsCarryTheSendersSeat )
{
    SeatSessionTestRig rig;
    rig.join( 0 );
    rig._server.flush( 0.0f );
    rig.deliverToClient( 0 );
    SeatInput input;
    input._move = float2{ 50.0f, 0.0f };
    rig._client.sendInput( input );
    rig._client.sendAction( 7, -1 );
    rig.deliverToServer( 0 );
    const SeatInput* pReceived = rig._server.findInput( 1 );
    SW_REQUIRE_TRUE( pReceived != nullptr );
    SW_EXPECT_NEAR( 1.0f, pReceived->_move._x, SeatSessionTestRig::kTolerance );
    const vector<SeatAction> listAction = rig._server.takeActions();
    SW_REQUIRE_EQUAL( size_t( 1 ), listAction.size() );
    SW_EXPECT_EQUAL( 1, listAction[0]._seat );
    SW_EXPECT_EQUAL( uint32{ 7 }, listAction[0]._action );
    SW_EXPECT_EQUAL( -1, listAction[0]._argument );
}

/** @brief [SeatSessionTest] 늦게 온 낡은 입력은 더 새 입력을 덮지 않는다 */
SW_TEST_CASE( SeatSessionTest, OlderInputNeverReplacesANewerOne )
{
    SeatSessionTestRig rig;
    rig.join( 0 );
    rig._server.flush( 0.0f );
    rig.deliverToClient( 0 );
    SeatInput input;
    input._buttonMask                                    = 1u;
    const uint32                           firstSequence = rig._client.sendInput( input );
    const vector<test::FakeNetPeers::Sent> listFirst     = rig._clientPeers.takeSent();
    input._buttonMask                                    = 2u;
    SW_EXPECT_TRUE( rig._client.sendInput( input ) > firstSequence );
    rig.deliverToServer( 0 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_EXPECT_TRUE( rig._server.handleMessage( 0, listFirst[0]._bytes ) == NetHandleResult::Handled );
    const SeatInput* pReceived = rig._server.findInput( 1 );
    SW_REQUIRE_TRUE( pReceived != nullptr );
    SW_EXPECT_EQUAL( uint32{ 2 }, pReceived->_buttonMask );
}

/** @brief [SeatSessionTest] 늦게 온 낡은 상태는 버리고, 레코드는 바뀐 것만 보내며 늦게 들어온 연결도 받는다 */
SW_TEST_CASE( SeatSessionTest, StaleStateIsDroppedAndRecordsReachLateJoiners )
{
    SeatSessionTestRig  rig;
    const vector<uint8> record{ uint8{ 9 } };
    rig._server.publishRecord( 4, record ); // 연결이 들어오기 전에 낸 값
    rig.join( 0 );
    rig._server.flush( 0.0f );
    rig.deliverToClient( 0 );
    const vector<SeatRecord> listRecord = rig._client.takeRecords();
    SW_REQUIRE_EQUAL( size_t( 1 ), listRecord.size() );
    SW_EXPECT_TRUE( listRecord[0]._bytes == record );
    rig._server.publishRecord( 4, record );
    SW_EXPECT_TRUE( rig._serverPeers.takeSent().empty() );

    SW_EXPECT_TRUE( rig._server.sendState( 1, vector<uint8>{ uint8{ 1 } } ) );
    const vector<test::FakeNetPeers::Sent> listFirst = rig._serverPeers.takeSent();
    SW_EXPECT_TRUE( rig._server.sendState( 1, vector<uint8>{ uint8{ 2 } } ) );
    rig.deliverToClient( 0 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_EXPECT_TRUE( rig._client.handleMessage( 0, listFirst[0]._bytes ) == NetHandleResult::Handled );
    vector<uint8> state;
    SW_REQUIRE_TRUE( rig._client.takeState( state ) );
    SW_EXPECT_TRUE( state == vector<uint8>{ uint8{ 2 } } );
}

/** @brief [SeatSessionTest] 음성은 정한 크기만 받고, 몰아 보낸 블록은 몫만큼만 남는다 */
SW_TEST_CASE( SeatSessionTest, VoiceIsSizeCheckedAndRateLimited )
{
    SeatSessionTestRig rig;
    rig.join( 0 );
    rig._server.flush( 0.0f );
    rig.deliverToClient( 0 );
    rig._client.sendVoice( vector<uint8>( 10, uint8{ 0 } ) );
    SW_EXPECT_TRUE( rig._clientPeers.takeSent().empty() );
    const int32         sendCount = static_cast<int32>( SeatSessionMessage::kVoiceBurstBlocks ) * 2;
    const vector<uint8> block( SeatSessionMessage::kVoiceBlockSamples, uint8{ 0 } );
    for ( int32 index = 0; index < sendCount; ++index )
    {
        rig._client.sendVoice( block );
    }
    rig.deliverToServer( 0 );
    SW_EXPECT_EQUAL( static_cast<size_t>( SeatSessionMessage::kVoiceBurstBlocks ), rig._server.takeVoice().size() );
}

SW_TEST_FILE_END()
