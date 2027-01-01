#include "pch.h"

#define SW_TEST_INTERNAL // 상태 상한 가드(`ScopedNetStateLimit`)가 넷 세션의 상한을 직접 바꾼다

#include "Core/Container/map.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/LockstepSession.h"
#include "Game/Framework/Kits/Feature/Network/NetLockstep/RollbackSession.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Engine/Network/Session/ScopedNetStateLimit.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/Message/NetMessageWriterTestAccess.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <algorithm>

SW_TEST_FILE_BEGIN( TestNetLockstep )

// 결정적 네트워크 키트 — 락스텝(셋이 같은 입력으로 같은 상태, 체크섬 비동기 감지, 입력 · 체크섬 창, 범위 밖 설정 거절)과
// 롤백(지연 · 손실 망에서 예측 → 되감기 → 양쪽 확정 상태 일치, 너무 앞서면 멈춤, 받는 창, 범위 밖 설정 거절). 루프백 클러스터 위에서 손 시각으로 돈다.

using namespace sw;

namespace
{
    /** @struct RollbackSessionTestAccess @brief `RollbackSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RollbackSessionTestAccess
    {
        static constexpr const utf8* kTrySampleStateHash = "trySampleStateHash";

        static bool trySampleStateHash( const RollbackSession& self, uint64 hostTick, StateHashSample& outSample ) { return test::ReflectedMethod<bool( uint64, StateHashSample& )>::call( self, kTrySampleStateHash, hostTick, outSample ); }
    };

    /** @struct LockstepSessionTestAccess @brief `LockstepSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LockstepSessionTestAccess
    {
        static constexpr const utf8* kIsStarted = "isStarted";

        static bool isStarted( const LockstepSession& self ) { return test::ReflectedMethod<bool()>::call( self, kIsStarted ); }
    };

    struct NetLockstepTestInternal
    {
        static constexpr const utf8* kLocalPlayerField    = "_localPlayer";
        static constexpr const utf8* kTickInputField      = "_listTickInput";
        static constexpr const utf8* kTickChecksumField   = "_listTickChecksum";
        static constexpr const utf8* kRollbackCountField  = "_rollbackCount";
        static constexpr const utf8* kStallCountField      = "_stallCount";

        /** @brief 받아 두고 아직 진행하지 않은 틱 수입니다. */
        static int32 getQueuedTickCount( const LockstepSession& session ) { return test::ReflectedFieldRead::readReference<KeyedRingBuffer<LockstepSession::TickInput>>( session, kTickInputField ).getCount(); }
        /** @brief 모두의 체크섬을 기다리는 틱 수입니다. */
        static int32 getPendingChecksumCount( const LockstepSession& session ) { return test::ReflectedFieldRead::readReference<KeyedRingBuffer<vector<int64>>>( session, kTickChecksumField ).getCount(); }
        static uint64 getRollbackCount( const RollbackSession& session ) { return test::ReflectedFieldRead::readReference<DevCounter>( session, kRollbackCountField ).get(); }
        static int32  getStallCount( const RollbackSession& session ) { return test::ReflectedFieldRead::read<int32>( session, kStallCountField ); }
        static uint64 getCorrectionCount( const RollbackSession& session ) { return test::ReflectedFieldRead::readReference<DevCounter>( session, "_correctionCount" ).get(); }

        /** @brief 서버(포트 4000) + 클라이언트 @p clientCount(4001 부터)를 30 프레임 동안 연결하고, 그 뒤 모든 엔드포인트에 @p conditions 를 겁니다. */
        static void connectLockstepCluster( test::LoopbackCluster& cluster, int32 clientCount, const NetEmulationConditions& conditions )
        {
            NetEndpointDesc settings;
            settings._sendInterval = Duration::fromSeconds( 1 ) / 60;
            for ( int32 index = 0; index <= clientCount; ++index )
            {
                (void)cluster.addEndpoint( static_cast<uint16>( 4000 + index ), settings ); // 빈 클러스터라 포트가 겹치지 않는다
            }
            (void)cluster.connectClients( 30 ); // 연결됐는지는 케이스가 단언한다
            cluster.setConditions( conditions );
        }

        static uint32 mixHash( uint32 hash, const vector<vector<uint8>>& listInput )
        {
            Hasher hasher;
            hasher.add( hash );
            for ( const vector<uint8>& input : listInput )
            {
                hasher.add( input.data(), input.size() ).add( static_cast<uint8>( 0xFFu ) );
            }
            return static_cast<uint32>( hasher.finish() );
        }

        /** @brief 두 사람이 좌우로 움직이는 결정적 게임 — 상태는 두 자리입니다. */
        class DuelGame final : public IRollbackGame
        {
        public:
            int32             _arrPosition[2] = { 1, 2 };
            int32             _frame{ 0 };
            map<int32, int64> _mapHistory{}; ///< 프레임 → 그 프레임 뒤 상태(되감기가 덮어쓴다)
            void              saveState( vector<uint8>& outStateBuffer ) override
            {
                outStateBuffer.resize( sizeof( _arrPosition ) );
                Memory::copy( outStateBuffer.data(), _arrPosition, sizeof( _arrPosition ) );
            }

            void loadState( const vector<uint8>& stateBuffer ) override { Memory::copy( _arrPosition, stateBuffer.data(), sizeof( _arrPosition ) ); }

            void advanceFrame( const vector<uint8>& listInput, bool bResimulating ) override
            {
                (void)bResimulating;
                for ( size_t player = 0; player < 2; ++player )
                {
                    if ( listInput[player] & 1u )
                        _arrPosition[player] += 3;
                    if ( listInput[player] & 2u )
                        _arrPosition[player] -= 2;
                    _arrPosition[player] = _arrPosition[player] * 31 % 100003; // 순서에 민감하게
                }
                _mapHistory[_frame++] = static_cast<int64>( _arrPosition[0] ) * 1000003 + _arrPosition[1];
            }
        };

        /** @brief 롤백이 프레임 번호를 알리도록 감쌉니다(되감기는 기록된 프레임부터 다시 센다). */
        class TrackedDuel final : public IRollbackGame
        {
        public:
            DuelGame _game;
            int32    _faultFrame{ -1 }; ///< 이 프레임을 지나면 자리를 1 어긋나게 한다(한쪽만 다른 판정)
            size_t   _extraBytes{ 0 };  ///< 상태에 끼우는 바이트 수(큰 판). 자리와 프레임 번호 사이에 둔다
            void     saveState( vector<uint8>& outStateBuffer ) override
            {
                _game.saveState( outStateBuffer );
                outStateBuffer.resize( outStateBuffer.size() + _extraBytes, uint8{ 0x5A } );
                outStateBuffer.push_back( static_cast<uint8>( _game._frame & 0xFF ) );
                outStateBuffer.push_back( static_cast<uint8>( ( _game._frame >> 8 ) & 0xFF ) );
            }

            void loadState( const vector<uint8>& stateBuffer ) override
            {
                _game.loadState( stateBuffer );
                _game._frame = stateBuffer[stateBuffer.size() - 2] | ( stateBuffer[stateBuffer.size() - 1] << 8 );
            }

            void advanceFrame( const vector<uint8>& listInput, bool bResimulating ) override
            {
                if ( _game._frame == _faultFrame )
                    ++_game._arrPosition[0];
                _game.advanceFrame( listInput, bResimulating );
            }
        };

        static uint8 scriptInput( int32 player, int32 frame )
        {
            // 사람처럼 — 몇십 프레임마다 바꾼다.
            const int32 phase = ( frame / ( 17 + player * 6 ) + player ) % 4;
            return static_cast<uint8>( phase == 0 ? 1 : ( phase == 1 ? 0 : ( phase == 2 ? 2 : 3 ) ) );
        }

        /** @brief 프레임마다 쓴 입력을 남기는 게임입니다(되감기는 덮어쓴다). */
        class InputRecordingGame final : public IRollbackGame
        {
        public:
            int32                     _frame{ 0 };
            map<int32, vector<uint8>> _mapInput{};
            void                      saveState( vector<uint8>& outStateBuffer ) override { outStateBuffer.assign( 1, static_cast<uint8>( _frame ) ); }

            void loadState( const vector<uint8>& stateBuffer ) override { _frame = stateBuffer[0]; }

            void advanceFrame( const vector<uint8>& listInput, bool bResimulating ) override
            {
                (void)bResimulating;
                _mapInput[_frame++] = listInput;
            }
        };

        /**
         * @brief 상태가 큰 판의 서버 세션과, 보낸 확정 상태 조각을 그대로 받는 클라이언트 세션입니다(망 · 시각 없음).
         * @details 클라이언트는 프레임을 내지 않고 조각만 모은다 — 다 모은 상태가 서버의 것과 같은지 본다.
         */
        class HostStateLink
        {
        public:
            test::FakeNetPeers _serverPeers;
            test::FakeNetPeers _clientPeers;
            TrackedDuel        _serverGame;
            TrackedDuel        _clientGame;
            RollbackSession    _server;
            RollbackSession    _client;

            explicit HostStateLink( size_t extraBytes )
                : _serverPeers{ NetPeerRole::Server }
                , _clientPeers{ NetPeerRole::Client }
                , _serverGame{}
                , _clientGame{}
                , _server{}
                , _client{}
            {
                _serverPeers.connectInWorld( 0 );
                _clientPeers.connectInWorld( 0 );
                _serverGame._extraBytes = extraBytes;
                RollbackDesc settings;
                settings._maxFrameAdvantage = 0; // 상대의 프레임은 오지 않는다 — 앞선다고 쉬지 않는다
                SW_EXPECT_TRUE( _server.initialize( &_serverPeers, &_serverGame, 2, 0, settings ) );
                SW_EXPECT_TRUE( _client.initialize( &_clientPeers, &_clientGame, 2, 1, settings ) );
            }

            /** @brief 상대의 입력을 지연만큼 미리 주며 서버를 @p frameCount 프레임 돌리고, 보낸 조각마다 그 바이트 수를 반환합니다. */
            vector<int32> advance( int32 frameCount )
            {
                vector<int32> listPieceBytes;
                for ( int32 index = 0; index < frameCount; ++index )
                {
                    sendRollbackInput( _server, _server.getFrame() + RollbackDesc{}._inputDelay, vector<uint8>{ 1 } );
                    SW_EXPECT_TRUE( _server.advanceFrame( 2 ) );
                    for ( const test::FakeNetPeers::Sent& sent : _serverPeers.takeSent() )
                    {
                        if ( sent._bytes[0] != NetLockstepMessage::Table::getTypeOf<NetLockstepRollbackStateMessage>() )
                            continue;
                        listPieceBytes.push_back( static_cast<int32>( sent._bytes.size() ) );
                        SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( _client, 0, sent._bytes ) );
                    }
                }
                return listPieceBytes;
            }

            /** @brief 마지막으로 다 오간 상태가 두 쪽에서 같고 크기가 @p stateBytes 이면 true 입니다. */
            bool hasSameState( size_t stateBytes ) const
            {
                const vector<uint8>& sent     = getBaseline( _server );
                const vector<uint8>& received = getBaseline( _client );
                return sent.size() == stateBytes && sent == received;
            }
        };

        /** @brief 세션이 들고 있는, 다 오간 마지막 확정 상태입니다. */
        static const vector<uint8>& getBaseline( const RollbackSession& session ) { return test::ReflectedFieldRead::readReference<vector<uint8>>( session, "_listHostBaseline" ); }

        /** @brief 플레이어 1 의 롤백 입력 메시지 — 확인 · 이점은 비우고 [@p first, @p first + 입력 수) 프레임을 싣는다. */
        static void sendRollbackInput( RollbackSession& session, int32 first, const vector<uint8>& listInput, uint32 matchID = 0 )
        {
            RollbackInputBody body;
            body._matchID         = matchID;
            body._player          = 1;
            body._listPeer        = vector<RollbackPeerBody>( 2 );
            body._firstInputFrame = static_cast<uint32>( first );
            body._listInput       = listInput;
            SW_EXPECT_TRUE( NetHandleResult::Handled == deliver<NetLockstepRollbackInputMessage>( session, body ) );
        }

        /** @brief 본문 하나를 메시지로 써서 세션에 건넵니다. */
        template <typename TKey>
        static NetHandleResult deliver( RollbackSession& session, const typename NetLockstepMessage::Table::MessageOf<TKey>::Body& body )
        {
            NetMessageWriter writer;
            SW_EXPECT_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, TKey>( body ) ) );
            return test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) );
        }
    };
} // namespace

SW_TEST_CASE( NetLockstepTest, LockstepPlayersAdvanceIdenticallyAndDetectDesyncs )
{
    NetEmulationConditions conditions;
    conditions._latency  = Duration::fromSeconds( 0.03 );
    conditions._jitter   = Duration::fromSeconds( 0.01 );
    conditions._lossRate = 0.05f;
    test::LoopbackCluster cluster( 31u );
    NetLockstepTestInternal::connectLockstepCluster( cluster, 2, conditions );
    SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );

    vector<LockstepSession>     listSession( 3 );
    vector<uint32>              listHash( 3, Hash::kSeed32 );
    vector<map<uint32, uint32>> listHashByTick( 3 );
    for ( int32 index = 0; index < 3; ++index )
    {
        const int32 player = index == 0 ? 0 : cluster.getEndpoint( index ).getClientIndex().value() + 1;
        SW_REQUIRE_TRUE( listSession[static_cast<size_t>( index )].initialize( &cluster.getEndpoint( index ), 3, player, LockstepDesc{ 4 } ) );
    }
    SecretBuffer buffer;
    for ( int32 frame = 0; frame < 60 * 6; ++frame )
    {
        cluster.step();
        for ( int32 index = 0; index < 3; ++index )
        {
            NetEndpoint&   host         = cluster.getEndpoint( index );
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            test::NetInboundReader reader{ host };
            while ( reader.tryReadMessage( connectionID, channel, buffer ) )
            {
                SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( listSession[static_cast<size_t>( index )], connectionID, buffer ) );
            }
        }
        if ( frame % 2 != 0 || frame > 60 * 5 )
            continue; // 마지막 1 초는 입력 없이 남은 것을 비운다
        for ( int32 index = 0; index < 3; ++index )
        {
            LockstepSession& session = listSession[static_cast<size_t>( index )];
            (void)session.submitLocalInput( vector<uint8>{ static_cast<uint8>( test::ReflectedFieldRead::read<int32>( session, NetLockstepTestInternal::kLocalPlayerField ) * 50 + frame / 2 ) } ); // 예약이 찼으면 이 틱의 입력만 빠진다 — 테스트는 양쪽이 같은 입력을 받는지만 본다
            vector<vector<uint8>> listInput;
            while ( session.tryAdvance( listInput ) )
            {
                const uint32 tick                                  = session.getCurrentTick() - 1;
                listHash[static_cast<size_t>( index )]             = NetLockstepTestInternal::mixHash( listHash[static_cast<size_t>( index )], listInput );
                listHashByTick[static_cast<size_t>( index )][tick] = listHash[static_cast<size_t>( index )];
                if ( tick % 10 == 0 )
                    session.reportChecksum( tick, listHash[static_cast<size_t>( index )] );
            }
        }
    }
    // 셋 모두 많이 나갔고, 함께 지난 틱마다 상태가 같다.
    uint32 commonTick = 0xFFFFFFFFu;
    for ( const LockstepSession& session : listSession )
    {
        commonTick = MathUtil::min( commonTick, session.getCurrentTick() );
    }
    SW_EXPECT_TRUE( commonTick > 120 );
    for ( uint32 tick = 0; tick < commonTick; ++tick )
    {
        SW_EXPECT_TRUE( listHashByTick[0][tick] == listHashByTick[1][tick] );
        SW_EXPECT_TRUE( listHashByTick[0][tick] == listHashByTick[2][tick] );
    }
    for ( const LockstepSession& session : listSession )
    {
        SW_EXPECT_FALSE( session.isDesynced() );
    }

    // 비동기 — 한 사람이 다른 체크섬을 내면 모두 안다.
    const uint32 badTick = commonTick + 100;
    listSession[0].reportChecksum( badTick, 1 );
    listSession[1].reportChecksum( badTick, 1 );
    listSession[2].reportChecksum( badTick, 2 );
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        cluster.step();
        for ( int32 index = 0; index < 3; ++index )
        {
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            test::NetInboundReader reader{ cluster.getEndpoint( index ) };
            while ( reader.tryReadMessage( connectionID, channel, buffer ) )
            {
                (void)test::NetTestUtil::dispatchTo( listSession[static_cast<size_t>( index )], connectionID, buffer );
            }
        }
    }
    for ( const LockstepSession& session : listSession )
    {
        SW_EXPECT_TRUE( session.isDesynced() );
        SW_EXPECT_EQUAL( static_cast<int32>( badTick ), static_cast<int32>( session.getDesyncTick() ) );
    }
}

SW_TEST_CASE( NetLockstepTest, RollbackPredictsRewindsAndConvergesOnBothSides )
{
    NetEmulationConditions conditions;
    conditions._latency  = Duration::fromSeconds( 0.05 );
    conditions._jitter   = Duration::fromSeconds( 0.015 );
    conditions._lossRate = 0.05f;
    test::LoopbackCluster cluster( 31u );
    NetLockstepTestInternal::connectLockstepCluster( cluster, 1, conditions );
    SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );

    NetLockstepTestInternal::TrackedDuel arrGame[2];
    RollbackSession                      arrSession[2];
    RollbackDesc                         settings;
    settings._inputDelay = 2;
    for ( int32 index = 0; index < 2; ++index )
    {
        SW_REQUIRE_TRUE( arrSession[index].initialize( &cluster.getEndpoint( index ), &arrGame[index], 2, index, settings ) );
    }

    SecretBuffer buffer;
    int32        arrLocalFrame[2] = { 0, 0 };
    for ( int32 frame = 0; frame < 60 * 8; ++frame )
    {
        cluster.step();
        for ( int32 index = 0; index < 2; ++index )
        {
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            test::NetInboundReader reader{ cluster.getEndpoint( index ) };
            while ( reader.tryReadMessage( connectionID, channel, buffer ) )
            {
                SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( arrSession[index], connectionID, buffer ) );
            }
            if ( arrSession[index].advanceFrame( NetLockstepTestInternal::scriptInput( index, arrLocalFrame[index] ) ) )
                ++arrLocalFrame[index];
        }
    }
    // 예측이 틀린 적이 있고, 되감아 고쳤다.
    SW_EXPECT_TRUE( NetLockstepTestInternal::getRollbackCount( arrSession[0] ) > 0 && NetLockstepTestInternal::getRollbackCount( arrSession[1] ) > 0 );
    SW_EXPECT_TRUE( arrSession[0].getFrame() > 400 && arrSession[1].getFrame() > 400 );
    // 둘 다 확정한 프레임까지는 상태가 같다.
    const int32 confirmed = MathUtil::min( arrSession[0].getConfirmedFrame(), arrSession[1].getConfirmedFrame() );
    SW_EXPECT_TRUE( confirmed > 350 );
    int32 mismatchCount = 0;
    for ( int32 checkFrame = 0; checkFrame < confirmed; ++checkFrame )
    {
        mismatchCount += arrGame[0]._game._mapHistory[checkFrame] == arrGame[1]._game._mapHistory[checkFrame] ? 0 : 1;
    }
    SW_EXPECT_EQUAL( 0, mismatchCount );

    // 해시 이력의 `rollback` 줄: 틱은 확정 프레임 번호이고, 시작하지 않은 세션은 남기지 않는다.
    for ( int32 index = 0; index < 2; ++index )
    {
        StateHashSample sample;
        SW_REQUIRE_TRUE( RollbackSessionTestAccess::trySampleStateHash( arrSession[index], 0, sample ) );
        SW_EXPECT_EQUAL( static_cast<uint64>( arrSession[index].getConfirmedFrame() ), sample._tick );
    }
    RollbackSession idleSession;
    StateHashSample idleSample;
    SW_EXPECT_FALSE( RollbackSessionTestAccess::trySampleStateHash( idleSession, 0, idleSample ) );

    // 상대가 멈추면(끊긴 것처럼) 최대 예측만큼 가고 멈춘다.
    const int32 before = arrSession[0].getFrame();
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        (void)arrSession[0].advanceFrame( 0 );
    }
    SW_EXPECT_TRUE( arrSession[0].getFrame() - before <= settings._maxPrediction + 2 );
    SW_EXPECT_TRUE( NetLockstepTestInternal::getStallCount( arrSession[0] ) > 0 );
}

/** @brief [NetLockstepTest] 클라이언트의 판정이 서버와 갈리면 서버의 확정 상태를 받아 그 값으로 돌아온다 */
SW_TEST_CASE( NetLockstepTest, RollbackTakesTheHostStateWhenTheClientDiverges )
{
    SW_EXPECT_LOG( "Rollback.StateCorrected" );
    test::LoopbackCluster cluster( 31u );
    NetLockstepTestInternal::connectLockstepCluster( cluster, 1, NetEmulationConditions{} );
    SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );

    NetLockstepTestInternal::TrackedDuel arrGame[2];
    RollbackSession                      arrSession[2];
    arrGame[1]._faultFrame = 100; // 클라이언트만 이 프레임에서 다른 값을 낸다(다시 돌려도 같다)
    for ( int32 index = 0; index < 2; ++index )
    {
        SW_REQUIRE_TRUE( arrSession[index].initialize( &cluster.getEndpoint( index ), &arrGame[index], 2, index, RollbackDesc{} ) );
    }

    SecretBuffer buffer;
    int32        arrLocalFrame[2] = { 0, 0 };
    for ( int32 frame = 0; frame < 60 * 6; ++frame )
    {
        cluster.step();
        for ( int32 index = 0; index < 2; ++index )
        {
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            test::NetInboundReader reader{ cluster.getEndpoint( index ) };
            while ( reader.tryReadMessage( connectionID, channel, buffer ) )
            {
                SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( arrSession[index], connectionID, buffer ) );
            }
            if ( arrSession[index].advanceFrame( NetLockstepTestInternal::scriptInput( index, arrLocalFrame[index] ) ) )
                ++arrLocalFrame[index];
        }
    }
    SW_EXPECT_EQUAL( 0ull, NetLockstepTestInternal::getCorrectionCount( arrSession[0] ) );
    SW_EXPECT_TRUE( NetLockstepTestInternal::getCorrectionCount( arrSession[1] ) > 0 );
    const int32 confirmed = MathUtil::min( arrSession[0].getConfirmedFrame(), arrSession[1].getConfirmedFrame() );
    SW_REQUIRE_TRUE( confirmed > 250 );
    int32 mismatchCount = 0;
    for ( int32 checkFrame = confirmed - 50; checkFrame < confirmed; ++checkFrame )
    {
        mismatchCount += arrGame[0]._game._mapHistory[checkFrame] == arrGame[1]._game._mapHistory[checkFrame] ? 0 : 1;
    }
    SW_EXPECT_EQUAL( 0, mismatchCount );
}

/** @brief [NetLockstepTest] 진단 명령이 한 번 갈라놓은 클라이언트는 예측 정정으로 저절로 낫지 않고, 서버 상태를 한 번 받아 다시 같아진다 */
SW_TEST_CASE( NetLockstepTest, RollbackCorrectsAnInjectedDivergenceOnce )
{
    SW_EXPECT_LOG( "Rollback.StateCorrected" );
    test::LoopbackCluster cluster( 31u );
    NetLockstepTestInternal::connectLockstepCluster( cluster, 1, NetEmulationConditions{} );
    SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );

    NetLockstepTestInternal::TrackedDuel arrGame[2];
    RollbackSession                      arrSession[2];
    for ( int32 index = 0; index < 2; ++index )
    {
        SW_REQUIRE_TRUE( arrSession[index].initialize( &cluster.getEndpoint( index ), &arrGame[index], 2, index, RollbackDesc{} ) );
    }

    SecretBuffer buffer;
    int32        arrLocalFrame[2] = { 0, 0 };
    SW_EXPECT_FALSE( arrSession[1].corruptConfirmedFrame( 1 ) ); // 아직 확정된 프레임이 없다
    for ( int32 frame = 0; frame < 60 * 6; ++frame )
    {
        cluster.step();
        if ( frame == 100 )
        {
            SW_EXPECT_EQUAL( 0ull, NetLockstepTestInternal::getCorrectionCount( arrSession[1] ) );
            SW_EXPECT_FALSE( arrSession[1].corruptConfirmedFrame( 0 ) ); // 뒤집은 것이 없으면 상태도 그대로다
            SW_EXPECT_TRUE( arrSession[1].corruptConfirmedFrame( 1 ) );
        }
        for ( int32 index = 0; index < 2; ++index )
        {
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            test::NetInboundReader reader{ cluster.getEndpoint( index ) };
            while ( reader.tryReadMessage( connectionID, channel, buffer ) )
            {
                SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( arrSession[index], connectionID, buffer ) );
            }
            if ( arrSession[index].advanceFrame( NetLockstepTestInternal::scriptInput( index, arrLocalFrame[index] ) ) )
                ++arrLocalFrame[index];
        }
    }
    SW_EXPECT_EQUAL( 0ull, NetLockstepTestInternal::getCorrectionCount( arrSession[0] ) );
    SW_EXPECT_EQUAL( 1ull, NetLockstepTestInternal::getCorrectionCount( arrSession[1] ) );
    const int32 confirmed = MathUtil::min( arrSession[0].getConfirmedFrame(), arrSession[1].getConfirmedFrame() );
    SW_REQUIRE_TRUE( confirmed > 250 );
    int32 mismatchCount = 0;
    for ( int32 checkFrame = confirmed - 50; checkFrame < confirmed; ++checkFrame )
    {
        mismatchCount += arrGame[0]._game._mapHistory[checkFrame] == arrGame[1]._game._mapHistory[checkFrame] ? 0 : 1;
    }
    SW_EXPECT_EQUAL( 0, mismatchCount );
}

/**
 * @brief [NetLockstepTest] 메시지 하나(64 KB)보다 큰 프레임 상태도 나뉘어 닿아, 갈린 클라이언트가 서버의 값으로 돌아온다
 * @details 예전에는 16 KB 를 넘는 상태를 오류만 남기고 보내지 않아 정정이 꺼졌다.
 */
SW_TEST_CASE( NetLockstepTest, RollbackCorrectsAStateLargerThanOneMessage )
{
    SW_EXPECT_LOG( "Rollback.StateCorrected" );
    test::LoopbackCluster cluster( 37u );
    NetLockstepTestInternal::connectLockstepCluster( cluster, 1, NetEmulationConditions{} );
    SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );

    NetLockstepTestInternal::TrackedDuel arrGame[2];
    RollbackSession                      arrSession[2];
    arrGame[1]._faultFrame = 150; // 첫 상태가 다 닿은 뒤에 갈린다 — 고치는 것은 바뀐 몫만 실은 상태다
    for ( int32 index = 0; index < 2; ++index )
    {
        arrGame[index]._extraBytes = static_cast<size_t>( NetConnection::kMaxReliableMessageSize ) + 1000;
        SW_REQUIRE_TRUE( arrSession[index].initialize( &cluster.getEndpoint( index ), &arrGame[index], 2, index, RollbackDesc{} ) );
    }
    SecretBuffer buffer;
    int32        arrLocalFrame[2] = { 0, 0 };
    for ( int32 frame = 0; frame < 60 * 7; ++frame )
    {
        cluster.step();
        for ( int32 index = 0; index < 2; ++index )
        {
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            test::NetInboundReader reader{ cluster.getEndpoint( index ) };
            while ( reader.tryReadMessage( connectionID, channel, buffer ) )
            {
                SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( arrSession[index], connectionID, buffer ) );
            }
            if ( arrSession[index].advanceFrame( NetLockstepTestInternal::scriptInput( index, arrLocalFrame[index] ) ) )
                ++arrLocalFrame[index];
        }
    }
    SW_EXPECT_EQUAL( 0ull, NetLockstepTestInternal::getCorrectionCount( arrSession[0] ) );
    SW_EXPECT_TRUE( NetLockstepTestInternal::getCorrectionCount( arrSession[1] ) > 0 );
    const int32 confirmed = MathUtil::min( arrSession[0].getConfirmedFrame(), arrSession[1].getConfirmedFrame() );
    SW_REQUIRE_TRUE( confirmed > 250 );
    int32 mismatchCount = 0;
    for ( int32 checkFrame = confirmed - 20; checkFrame < confirmed; ++checkFrame )
    {
        mismatchCount += arrGame[0]._game._mapHistory[checkFrame] == arrGame[1]._game._mapHistory[checkFrame] ? 0 : 1;
    }
    SW_EXPECT_EQUAL( 0, mismatchCount );
}

/**
 * @brief [NetLockstepTest] 확정 상태는 설정의 상한만큼씩 나뉘어 가고, 다음 상태는 바뀐 몫만 메시지 하나로 가며, 창이 차면 기다렸다 잇는다
 * @details 변이: 조각 크기가 설정이 아니라 상수면 조각 수가 달라져 진다.
 */
SW_TEST_CASE( NetLockstepTest, RollbackStatePiecesFollowTheConfiguredLimit )
{
    constexpr int32                        kPieceBytes = 2048;
    constexpr size_t                       kExtraBytes = 5000;
    constexpr size_t                       kStateBytes = kExtraBytes + 10; // 자리 둘(8)과 프레임 번호(2)
    const test::ScopedNetStateLimit        limit{ kPieceBytes };
    NetLockstepTestInternal::HostStateLink link{ kExtraBytes };

    link._serverPeers._heldFragmentCount = NetConnection::kReliableWindow;
    SW_EXPECT_TRUE( link.advance( RollbackSession::kStateInterval + 5 ).empty() ); // 창이 차 첫 조각부터 기다린다
    link._serverPeers._heldFragmentCount = 0;
    const vector<int32> listFull = link.advance( 10 );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listFull.size() );
    SW_EXPECT_TRUE( listFull[0] > kPieceBytes && listFull[1] > kPieceBytes );
    SW_EXPECT_TRUE( listFull[2] < kPieceBytes );
    SW_EXPECT_TRUE( link.hasSameState( kStateBytes ) );

    const vector<uint8> firstState    = NetLockstepTestInternal::getBaseline( link._client );
    const vector<int32> listChanged   = link.advance( RollbackSession::kStateInterval );
    constexpr int32     kChangedLimit = 96; // 머리 · 스키마 해시(8 B) · 묶음 마스크(20 B) · 바뀐 조각 몇 개
    SW_REQUIRE_EQUAL( size_t{ 1 }, listChanged.size() );
    SW_EXPECT_TRUE( listChanged[0] < kChangedLimit );
    SW_EXPECT_TRUE( link.hasSameState( kStateBytes ) );
    SW_EXPECT_TRUE( firstState != NetLockstepTestInternal::getBaseline( link._client ) );
}

/** @brief [NetLockstepTest] 연결이 끊기면 두 쪽이 오가던 상태와 지난 상태를 버리고 다음 상태를 통째로 보낸다 — 한쪽에만 닿은 상태에서 바뀐 것을 실으면 다시 붙은 상대가 맞추지 못한다 */
SW_TEST_CASE( NetLockstepTest, RollbackStateStartsOverAfterAClosedConnection )
{
    constexpr size_t                       kExtraBytes = 5000;
    const test::ScopedNetStateLimit        limit{ 2048 };
    NetLockstepTestInternal::HostStateLink link{ kExtraBytes };
    SW_REQUIRE_EQUAL( size_t{ 3 }, link.advance( RollbackSession::kStateInterval + 5 ).size() );

    link._client.onConnectionClosed( 0, NetDisconnectReason::Timeout );
    link._server.onConnectionClosed( 0, NetDisconnectReason::Timeout );
    SW_EXPECT_TRUE( NetLockstepTestInternal::getBaseline( link._client ).empty() );
    SW_EXPECT_EQUAL( size_t{ 3 }, link.advance( RollbackSession::kStateInterval ).size() );
    SW_EXPECT_TRUE( link.hasSameState( kExtraBytes + 10 ) ); // 자리 둘(8)과 프레임 번호(2)
}

/** @brief [NetLockstepTest] 결함: 판의 상한(기본 128 KB, 코드 상수 1 MB)을 넘는 프레임 상태는 오류만 남기고 정정이 꺼졌다. 그보다 큰 상태도 나뉘어 끝까지 닿는다 */
SW_TEST_CASE( NetLockstepTest, RollbackStatePastTheOldCapArrives )
{
    constexpr size_t                       kExtraBytes = 300 * 1024;
    NetLockstepTestInternal::HostStateLink link{ kExtraBytes };
    (void)link.advance( RollbackSession::kStateInterval * 2 );
    SW_EXPECT_TRUE( link.hasSameState( kExtraBytes + 10 ) ); // 자리 둘(8)과 프레임 번호(2)
}

/** @brief [NetLockstepTest] 프레임 상태가 설정의 방어 상한(`_maxSplitStateBytes`)을 넘어 호스트가 확정 상태를 보내지 못하면 알린다 */
SW_TEST_CASE( NetLockstepTest, RollbackReportsAStateTooLargeForHostCorrection )
{
    SW_EXPECT_LOG( "NetState.SplitStateTooLarge" );
    const test::ScopedNetStateLimit        limit{ NetLimitSettings::kMinSplitStateLimit, &NetLimitSettings::_maxSplitStateBytes };
    NetLockstepTestInternal::HostStateLink link{ static_cast<size_t>( NetLimitSettings::kMinSplitStateLimit ) };
    SW_EXPECT_TRUE( link.advance( RollbackSession::kStateInterval * 2 ).empty() );
    SW_EXPECT_TRUE( link._server.getConfirmedFrame() > RollbackSession::kStateInterval ); // 보낼 때가 지났다
}

/** @brief [NetLockstepTest] 이어지지 않는 조각 · 확정 상태가 아닌 바이트 · 빈 상태 · 이을 상태가 없거나 크기가 다른 바뀐 몫은 깨진 메시지이고, 지난 판의 것은 버린다 */
SW_TEST_CASE( NetLockstepTest, RollbackRefusesBrokenHostStates )
{
    using Internal = NetLockstepTestInternal;
    constexpr uint32        kGroupCount = 2;
    constexpr size_t        kStateBytes = kGroupCount * static_cast<size_t>( NetStateDelta::kGroupBytes );
    Internal::HostStateLink link{ 0 };
    const auto              receivePiece = [&link]( NetStatePiece piece, uint32 matchID )
    { return Internal::deliver<NetLockstepRollbackStateMessage>( link._client, RollbackStateBody{ matchID, std::move( piece ) } ); };
    const auto receiveState = [&receivePiece]( const RollbackHostStateBody& state, uint32 matchID )
    {
        BitWriter writer;
        SW_EXPECT_TRUE( LayoutSerializer::write( state, writer ) );
        return receivePiece( NetStatePiece::make( writer.releaseBytes(), 0 ), matchID );
    };
    const RollbackHostStateBody whole{ 60, DynamicBitset{}, vector<uint8>( kStateBytes, uint8{ 7 } ) };
    RollbackHostStateBody       changed{ 120, DynamicBitset{ kGroupCount }, vector<uint8>{ 1, 9, 9, 9, 9 } }; // 첫 묶음의 첫 조각
    changed._changedGroup.set( 0 );

    const vector<uint8> listBroken( 16, uint8{ 7 } );
    SW_EXPECT_TRUE( receivePiece( NetStatePiece::make( listBroken, 8 ), 0 ) == NetHandleResult::Malformed ); // 첫 조각 없이 뒤 조각이다
    SW_EXPECT_TRUE( receivePiece( NetStatePiece::make( listBroken, 0 ), 0 ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( receiveState( RollbackHostStateBody{}, 0 ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( receiveState( changed, 0 ) == NetHandleResult::Malformed ); // 지난 상태가 없다
    SW_EXPECT_TRUE( receiveState( whole, 9 ) == NetHandleResult::Handled );     // 지난 판의 늦은 메시지는 버린다
    SW_EXPECT_TRUE( Internal::getBaseline( link._client ).empty() );

    SW_EXPECT_TRUE( receiveState( whole, 0 ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( Internal::getBaseline( link._client ) == whole._state );
    SW_EXPECT_TRUE( receiveState( changed, 0 ) == NetHandleResult::Handled ); // 이제 이을 상태가 있다
    vector<uint8> expected = whole._state;
    std::fill_n( expected.begin(), 4, uint8{ 9 } );
    SW_EXPECT_TRUE( Internal::getBaseline( link._client ) == expected );
    changed._changedGroup.push_back( true );
    SW_EXPECT_TRUE( receiveState( changed, 0 ) == NetHandleResult::Malformed ); // 묶음 수가 지난 상태와 맞지 않는다
    SW_EXPECT_TRUE( Internal::getBaseline( link._client ) == expected );
}

/**
 * @brief [NetLockstepTest] 받는 창 [지금 − 64, 지금 + 64) 밖의 롤백 입력은 버린다 — 고리 칸(프레임 % 128)이 같은 먼 프레임이 받아 둔 입력을 덮지 않는다
 */
SW_TEST_CASE( NetLockstepTest, RollbackIgnoresInputsOutsideTheFrameWindow )
{
    NetLockstepTestInternal::InputRecordingGame game;
    RollbackSession                             session;
    SW_REQUIRE_TRUE( session.initialize( nullptr, &game, 2, 0, RollbackDesc{} ) );
    NetLockstepTestInternal::sendRollbackInput( session, 2, vector<uint8>{ 2, 3, 4, 5 } );
    NetLockstepTestInternal::sendRollbackInput( session, 3 + RollbackSession::kHistorySize, vector<uint8>{ 9 } );
    for ( int32 frame = 0; frame < 6; ++frame )
    {
        SW_EXPECT_TRUE( session.advanceFrame( 0 ) );
    }
    SW_EXPECT_EQUAL( 5, session.getConfirmedFrame() );
    for ( int32 frame = 2; frame < 6; ++frame )
    {
        SW_EXPECT_EQUAL( frame, static_cast<int32>( game._mapInput[frame][1] ) );
    }
}

/**
 * @brief [NetLockstepTest] 판 번호가 서버 월드 세대를 따르는 롤백 세션은 첫 프레임 전에만 새 세대를 받아 번호를 바꾼다(먼저 열린 클라이언트가 서버의 세대를 따라간다)
 */
SW_TEST_CASE( NetLockstepTest, RollbackMatchFollowsTheWorldGenerationBeforeTheFirstFrame )
{
    NetLockstepTestInternal::InputRecordingGame game;
    RollbackSession                             follower;
    RollbackDesc                                settings;
    settings._bMatchFollowsWorld = true;
    SW_REQUIRE_TRUE( follower.initialize( nullptr, &game, 2, 1, settings ) );
    follower.onWorldOpened( 5 );
    SW_EXPECT_EQUAL( 5u, follower.getMatchID() );
    SW_REQUIRE_TRUE( follower.advanceFrame( 0 ) );
    follower.onWorldOpened( 6 ); // 판이 돌기 시작했으면 상대와 갈라지지 않게 번호를 지킨다
    SW_EXPECT_EQUAL( 5u, follower.getMatchID() );

    RollbackSession fixedMatch;
    SW_REQUIRE_TRUE( fixedMatch.initialize( nullptr, &game, 2, 1, RollbackDesc{} ) );
    fixedMatch.onWorldOpened( 5 );
    SW_EXPECT_EQUAL( 0u, fixedMatch.getMatchID() );
}

/**
 * @brief [NetLockstepTest] 같은 연결에서 다음 판을 열면 지난 판(다른 판 번호)의 늦은 입력 · 체크섬 · 이탈 · 롤백 입력은 새 판에 닿지 않고, 깨진 메시지로 보지도 않는다
 */
SW_TEST_CASE( NetLockstepTest, LateMessagesOfThePreviousMatchAreIgnored )
{
    LockstepSession session;
    LockstepDesc    settings;
    settings._inputDelay = 0;
    settings._matchID    = 2;
    SW_REQUIRE_TRUE( session.initialize( nullptr, 2, 0, settings ) );
    NetMessageWriter  writer;
    LockstepInputBody input;
    input._matchID = 1;
    input._player  = 1;
    input._input   = vector<uint8>{ 0x77 };
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( input ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    LockstepLeaveBody leave;
    leave._matchID = 1;
    leave._player  = 1;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepLeaveMessage>( leave ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    LockstepChecksumBody checksum;
    checksum._matchID = 1;
    checksum._player  = 1;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepChecksumMessage>( checksum ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    SW_EXPECT_EQUAL( 0, NetLockstepTestInternal::getQueuedTickCount( session ) );
    SW_EXPECT_EQUAL( 0, NetLockstepTestInternal::getPendingChecksumCount( session ) );
    SW_EXPECT_EQUAL( LockstepSession::kNoLeaveTick, session.getLeaveTick( 1 ) );

    input._matchID = 2;
    input._input   = vector<uint8>{ 0x11 };
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( input ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    SW_REQUIRE_TRUE( session.submitLocalInput( vector<uint8>{ 0x22 } ) );
    vector<vector<uint8>> listInput;
    SW_REQUIRE_TRUE( session.tryAdvance( listInput ) );
    SW_EXPECT_TRUE( listInput[1] == vector<uint8>{ 0x11 } );

    NetLockstepTestInternal::InputRecordingGame game;
    RollbackSession                             rollback;
    RollbackDesc                                rollbackSettings;
    rollbackSettings._matchID = 2;
    SW_REQUIRE_TRUE( rollback.initialize( nullptr, &game, 2, 0, rollbackSettings ) );
    NetLockstepTestInternal::sendRollbackInput( rollback, 2, vector<uint8>{ 2, 3 }, 1 );
    for ( int32 frame = 0; frame < 4; ++frame )
    {
        SW_EXPECT_TRUE( rollback.advanceFrame( 0 ) );
    }
    SW_EXPECT_EQUAL( rollbackSettings._inputDelay - 1, rollback.getConfirmedFrame() ); // 지연 프레임까지만 안다
}

/**
 * @brief [NetLockstepTest] 같은 연결의 재대결 — 먼저 연 클라이언트가 옛 세대를 들었다가 서버가 새 월드를 열면 갈아 끼우고, 서로 씬을 읽는 동안 버려진 입력을 첫 입력에 다시 받는다
 */
SW_TEST_CASE( NetLockstepTest, RematchFollowsTheServerWorldAndResendsLostInputs )
{
    test::LoopbackCluster cluster( 33u );
    NetLockstepTestInternal::connectLockstepCluster( cluster, 1, NetEmulationConditions{} );
    SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );
    NetMessageRouter serverRouter;
    NetMessageRouter clientRouter;
    LockstepDesc     settings;
    settings._bMatchFollowsWorld = true;
    const auto pollAll           = [&]()
    {
        for ( int32 step = 0; step < 12; ++step )
        {
            cluster.step();
            (void)serverRouter.poll( cluster.getServer() );
            (void)clientRouter.poll( cluster.getClient( 0 ) );
        }
    };
    clientRouter.setLocalScene( cluster.getClient( 0 ), 0 );
    serverRouter.openWorld( cluster.getServer(), 0 );
    pollAll();
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( clientRouter.getWorldGeneration() ) );

    // 클라이언트가 먼저 다음 판을 연다 — 아직 세대 1 이다. 서버는 처리기가 없어 그 입력을 버린다.
    LockstepSession client;
    settings._matchID = clientRouter.getWorldGeneration();
    SW_REQUIRE_TRUE( client.initialize( &cluster.getClient( 0 ), 2, 1, settings ) );
    const Subscription clientSubscription = clientRouter.registerHandler( &client );
    SW_REQUIRE_TRUE( client.submitLocalInput( vector<uint8>{ 0x11 } ) );
    pollAll();

    // 서버가 새 월드를 열고 바로 입력을 낸다.
    serverRouter.openWorld( cluster.getServer(), 0 );
    LockstepSession server;
    settings._matchID = serverRouter.getWorldGeneration();
    SW_REQUIRE_TRUE( server.initialize( &cluster.getServer(), 2, 0, settings ) );
    const Subscription serverSubscription = serverRouter.registerHandler( &server );
    SW_REQUIRE_TRUE( server.submitLocalInput( vector<uint8>{ 0x22 } ) );
    pollAll();

    vector<vector<uint8>> listServerInput;
    vector<vector<uint8>> listClientInput;
    for ( int32 tick = 0; tick <= settings._inputDelay; ++tick )
    {
        SW_REQUIRE_TRUE( server.tryAdvance( listServerInput ) );
        SW_REQUIRE_TRUE( client.tryAdvance( listClientInput ) );
    }
    SW_EXPECT_TRUE( listServerInput[1] == vector<uint8>{ 0x11 } );
    SW_EXPECT_TRUE( listServerInput == listClientInput );

    // 진행한 판은 서버가 또 새 월드를 열어도 지난 판이다 — 새 판의 입력을 받지 않는다.
    const uint32 tickBefore = client.getCurrentTick();
    serverRouter.openWorld( cluster.getServer(), 0 );
    settings._matchID = serverRouter.getWorldGeneration();
    SW_REQUIRE_TRUE( server.initialize( &cluster.getServer(), 2, 0, settings ) );
    for ( uint32 tick = 0; tick <= tickBefore; ++tick )
    {
        SW_REQUIRE_TRUE( server.submitLocalInput( vector<uint8>{ 0x33 } ) );
    }
    SW_REQUIRE_TRUE( client.submitLocalInput( vector<uint8>{ 0x44 } ) );
    pollAll();
    SW_EXPECT_FALSE( client.tryAdvance( listClientInput ) );
    SW_EXPECT_EQUAL( tickBefore, client.getCurrentTick() );
}

/**
 * @brief [NetLockstepTest] 범위 밖 롤백 설정은 조용히 범위 안으로 맞추지 않고 오류로 거절하며, 거절된 세션은 진행하지 않는다
 * @details 예전에는 지연 20 을 8 로, 예측 0 을 1 로 바꿔 돌았다. 내 번호가 범위 밖이어도 받았다.
 */
SW_TEST_CASE( NetLockstepTest, RollbackRefusesOutOfRangeSettings )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" ); // 범위 밖 설정은 오류와 함께 거절한다
    SW_EXPECT_LOG( "Rollback.RefusedToStart" );     // 게임 · 플레이어 번호가 맞지 않아도 거절한다
    NetLockstepTestInternal::InputRecordingGame game;
    RollbackSession                             session;
    RollbackDesc                                tooLongDelay;
    tooLongDelay._inputDelay = RollbackSession::kMaxInputDelay + 1;
    SW_EXPECT_FALSE( session.initialize( nullptr, &game, 2, 0, tooLongDelay ) );
    SW_EXPECT_FALSE( session.advanceFrame( 0 ) );
    RollbackDesc noPrediction;
    noPrediction._maxPrediction = 0;
    SW_EXPECT_FALSE( session.initialize( nullptr, &game, 2, 0, noPrediction ) );
    RollbackDesc negativeAdvantage;
    negativeAdvantage._maxFrameAdvantage = -1;
    SW_EXPECT_FALSE( session.initialize( nullptr, &game, 2, 0, negativeAdvantage ) );
    SW_EXPECT_FALSE( session.initialize( nullptr, &game, 2, 2, RollbackDesc{} ) ); // 내 번호가 플레이어 수 밖
    SW_EXPECT_FALSE( session.initialize( nullptr, &game, 0, 0, RollbackDesc{} ) );
    SW_EXPECT_FALSE( session.initialize( nullptr, &game, RollbackInputBody::kMaxPlayers + 1, 0, RollbackDesc{} ) );
    SW_EXPECT_FALSE( session.initialize( nullptr, nullptr, 2, 0, RollbackDesc{} ) );
    RollbackDesc tooLongPrediction;
    tooLongPrediction._maxPrediction = RollbackSession::kMaxPrediction + 1;
    SW_EXPECT_FALSE( session.initialize( nullptr, &game, 2, 0, tooLongPrediction ) );
    SW_EXPECT_EQUAL( 0, session.getFrame() );
    // 경계 값은 받는다. `PROPERTY( Max )` 리터럴과 세션 상수가 어긋나면 여기서 드러난다.
    RollbackDesc atLimit;
    atLimit._inputDelay    = RollbackSession::kMaxInputDelay;
    atLimit._maxPrediction = RollbackSession::kMaxPrediction;
    SW_EXPECT_TRUE( session.initialize( nullptr, &game, 2, 0, atLimit ) );
    // 맞는 설정이면 시작한다.
    SW_REQUIRE_TRUE( session.initialize( nullptr, &game, 2, 0, RollbackDesc{} ) );
    SW_EXPECT_TRUE( session.advanceFrame( 0 ) );
}

/**
 * @brief [NetLockstepTest] 범위 밖 락스텝 설정과 맞지 않는 플레이어 번호는 오류로 거절하며, 거절된 세션은 입력을 예약하지 않고 틱도 넘기지 않는다
 * @details 예전에는 지연 65 를 64 로, 플레이어 수 0 을 1 로 바꿔 돌았다. 경계 값(`kMaxInputDelay`)은 받는다 — `PROPERTY( Max )` 리터럴과 상수가 어긋나면 여기서 드러난다.
 */
SW_TEST_CASE( NetLockstepTest, LockstepRefusesOutOfRangeSettings )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" ); // 범위 밖 설정은 오류와 함께 거절한다
    SW_EXPECT_LOG( "Lockstep.RefusedToStart" );     // 플레이어 번호가 맞지 않아도 거절한다
    LockstepSession session;
    SW_EXPECT_FALSE( session.initialize( nullptr, 2, 0, LockstepDesc{ LockstepSession::kMaxInputDelay + 1 } ) );
    SW_EXPECT_FALSE( LockstepSessionTestAccess::isStarted( session ) );
    SW_EXPECT_FALSE( session.submitLocalInput( vector<uint8>{} ) );
    vector<vector<uint8>> listInput;
    SW_EXPECT_FALSE( session.tryAdvance( listInput ) );
    SW_EXPECT_FALSE( session.initialize( nullptr, 2, 0, LockstepDesc{ -1 } ) );
    SW_EXPECT_FALSE( session.initialize( nullptr, 0, 0, LockstepDesc{} ) );
    SW_EXPECT_FALSE( session.initialize( nullptr, 2, 2, LockstepDesc{} ) ); // 내 번호가 플레이어 수 밖
    SW_EXPECT_EQUAL( 0u, session.getCurrentTick() );
    SW_EXPECT_TRUE( session.initialize( nullptr, 2, 0, LockstepDesc{ LockstepSession::kMaxInputDelay } ) );
    SW_EXPECT_TRUE( LockstepSessionTestAccess::isStarted( session ) );
}

/**
 * @brief [NetLockstepTest] 플레이어마다 다음 틱이 아닌 입력(먼 틱 · 겹친 틱)과 창 밖 체크섬은 버린다 — 받아 둔 틱이 늘지 않고 정상 흐름은 그대로 간다
 */
SW_TEST_CASE( NetLockstepTest, FarFutureInputIsIgnored )
{
    LockstepSession session;
    SW_REQUIRE_TRUE( session.initialize( nullptr, 2, 0, LockstepDesc{ 2 } ) );
    const int32       queuedBefore = NetLockstepTestInternal::getQueuedTickCount( session );
    NetMessageWriter  writer;
    LockstepInputBody input;
    input._player = 1;
    input._input  = vector<uint8>{ 0xAB };
    for ( uint32 tick = 100; tick < 100000; tick += 997 )
    {
        input._tick = tick;
        SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( input ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    }
    SW_EXPECT_EQUAL( queuedBefore, NetLockstepTestInternal::getQueuedTickCount( session ) );
    LockstepChecksumBody checksum;
    checksum._player   = 1;
    checksum._tick     = 1000000;
    checksum._checksum = 7;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepChecksumMessage>( checksum ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    SW_EXPECT_EQUAL( 0, NetLockstepTestInternal::getPendingChecksumCount( session ) );

    // 다음 틱(2)은 받는다 — 내 입력과 함께 세 틱을 진행한다.
    input._tick  = 2;
    input._input = vector<uint8>{ 0x11 };
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( input ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    SW_EXPECT_TRUE( session.submitLocalInput( vector<uint8>{ 0x22 } ) );
    // 내 입력은 지금(0) + kMaxInputLead 까지만 예약된다.
    int32 acceptedCount = 0;
    for ( int32 index = 0; index < 1000; ++index )
    {
        acceptedCount += session.submitLocalInput( vector<uint8>{ 0x33 } ) ? 1 : 0;
    }
    SW_EXPECT_EQUAL( static_cast<int32>( LockstepSession::kMaxInputLead ) - 2, acceptedCount );
    vector<vector<uint8>> listInput;
    for ( int32 tick = 0; tick < 3; ++tick )
    {
        SW_EXPECT_TRUE( session.tryAdvance( listInput ) );
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, listInput.size() );
    SW_EXPECT_TRUE( listInput[0] == vector<uint8>{ 0x22 } && listInput[1] == vector<uint8>{ 0x11 } );
    SW_EXPECT_FALSE( session.tryAdvance( listInput ) );
}

/**
 * @brief [NetLockstepTest] 상한을 넘는 입력 — 내 쪽은 예약하지 않고(나만 진행하는 비동기를 막는다), 받은 쪽은 길이를 자르지 않고 깨진 메시지로 버린다
 */
SW_TEST_CASE( NetLockstepTest, OversizeInputIsRefusedOnBothEnds )
{
    LockstepSession session;
    SW_REQUIRE_TRUE( session.initialize( nullptr, 2, 0, LockstepDesc{ 2 } ) );
    {
        SW_EXPECT_LOG( "Lockstep.InputTooLarge" ); // 상한을 넘는 입력은 오류와 함께 거절한다
        SW_EXPECT_FALSE( session.submitLocalInput( vector<uint8>( static_cast<size_t>( NetLockstepMessage::kMaxInputBytes ) + 1, 0x5A ) ) );
    }
    SW_EXPECT_TRUE( session.submitLocalInput( vector<uint8>( static_cast<size_t>( NetLockstepMessage::kMaxInputBytes ), 0x5A ) ) );

    // 본문 형식이 상한을 넘는 입력을 쓰지 못하게 막는다. 상한 본문 뒤에 바이트를 덧붙인 꾸민 메시지는 남는 비트라 깨진 메시지다. 잘린 본문도 같다.
    LockstepInputBody input;
    input._player = 1;
    input._input.assign( static_cast<size_t>( NetLockstepMessage::kMaxInputBytes ) + 1, uint8{ 0x5A } );
    NetMessageWriter refusedWriter;
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    SW_EXPECT_FALSE( ( refusedWriter.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( input ) ) );
    input._input.resize( static_cast<size_t>( NetLockstepMessage::kMaxInputBytes ) );
    BitWriter writer;
    writer.writeBits( NetLockstepMessage::Table::getTypeOf<NetLockstepInputMessage>(), 8 );
    SW_REQUIRE_TRUE( NetLockstepMessage::Table::MessageOf<NetLockstepInputMessage>::writeBody( input, writer ) );
    const vector<uint8> listExact = writer.getBytes();
    writer.writeBits( 0x5A, 8 );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( session, 0, writer.getBytes() ) );
    const vector<uint8> listTruncated( listExact.begin(), listExact.begin() + static_cast<std::ptrdiff_t>( listExact.size() / 2 ) );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( session, 0, listTruncated ) );
}

/**
 * @brief [NetLockstepTest] 기다리는 체크섬은 창(`kChecksumWindow`) 아래로 빠지는 틱마다 하나씩 지우고, 창 안의 것은 남긴다
 */
SW_TEST_CASE( NetLockstepTest, PendingChecksumsExpireOneTickAtATime )
{
    LockstepSession session;
    SW_REQUIRE_TRUE( session.initialize( nullptr, 2, 0, LockstepDesc{ 0 } ) );
    for ( uint32 tick = 0; tick < 10; ++tick )
    {
        session.reportChecksum( tick, 7u ); // 상대(플레이어 1)는 알리지 않는다 — 열 틱이 기다린다
    }
    SW_EXPECT_EQUAL( 10, NetLockstepTestInternal::getPendingChecksumCount( session ) );
    NetMessageWriter      writer;
    vector<vector<uint8>> listInput;
    const vector<uint8>   listEmpty;
    LockstepInputBody     input; // 빈 입력
    input._player = 1;
    for ( uint32 tick = 0; tick < LockstepSession::kChecksumWindow + 10u; ++tick )
    {
        SW_REQUIRE_TRUE( session.submitLocalInput( listEmpty ) );
        input._tick = tick;
        SW_REQUIRE_TRUE( ( writer.writeMessage<NetLockstepMessage::Table, NetLockstepInputMessage>( input ) ) );
        SW_REQUIRE_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( session, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
        SW_REQUIRE_TRUE( session.tryAdvance( listInput ) );
        const uint32 currentTick = session.getCurrentTick();
        const int32  expired     = currentTick > LockstepSession::kChecksumWindow ? static_cast<int32>( currentTick - LockstepSession::kChecksumWindow ) : 0;
        SW_EXPECT_EQUAL( 10 - expired, NetLockstepTestInternal::getPendingChecksumCount( session ) );
    }
    SW_EXPECT_EQUAL( 0, NetLockstepTestInternal::getQueuedTickCount( session ) );
}

/**
 * @brief [NetLockstepTest] 롤백 입력 · 확정 상태 본문은 비어도 가득 차도 그대로 오가고, 상한을 넘으면 쓰지 못하며, 잘림 · 남는 바이트는 거절한다
 */
SW_TEST_CASE( NetLockstepTest, RollbackBodiesAreStrict )
{
    test::NetBodyTestUtil::expectStrict<NetLockstepMessage::Table::MessageOf<NetLockstepRollbackInputMessage>>( RollbackInputBody{} );
    RollbackInputBody input;
    input._matchID         = 7;
    input._player          = 1;
    input._frame           = 1000;
    input._firstInputFrame = 990;
    input._listPeer.assign( static_cast<size_t>( RollbackInputBody::kMaxPlayers ), RollbackPeerBody{ 990, -3 } );
    input._listInput.assign( static_cast<size_t>( RollbackInputBody::kFrameWindow ), uint8{ 0xA5 } );
    test::NetBodyTestUtil::expectStrict<NetLockstepMessage::Table::MessageOf<NetLockstepRollbackInputMessage>>( input );
    test::NetBodyTestUtil::expectStrict<NetLockstepMessage::Table::MessageOf<NetLockstepRollbackStateMessage>>( RollbackStateBody{ 7, NetStatePiece{ 70000, 49152, vector<uint8>( 300, uint8{ 0x5A } ) } } );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    input._listInput.push_back( 0 );
    test::NetBodyTestUtil::expectWriteRefused<NetLockstepMessage::Table::MessageOf<NetLockstepRollbackInputMessage>>( input );
    test::NetBodyTestUtil::expectWriteRefused<NetLockstepMessage::Table::MessageOf<NetLockstepRollbackStateMessage>>( RollbackStateBody{ 0, NetStatePiece{ 0, 0, vector<uint8>( static_cast<size_t>( NetStateDelta::kMaxWireStateBytes ) + 1, uint8{ 0 } ) } } );
}

/**
 * @brief [NetLockstepTest] 같은 판인데 플레이어 수가 다르거나 이점이 창 밖이면 깨진 메시지이고, 그 메시지의 입력은 하나도 들어오지 않는다
 */
SW_TEST_CASE( NetLockstepTest, RollbackInputWithAForeignShapeIsMalformed )
{
    NetLockstepTestInternal::InputRecordingGame game;
    RollbackSession                             session;
    SW_REQUIRE_TRUE( session.initialize( nullptr, &game, 2, 0, RollbackDesc{} ) );
    RollbackInputBody body;
    body._player          = 1;
    body._firstInputFrame = 2;
    body._listInput       = vector<uint8>{ 0x11 };
    body._listPeer        = vector<RollbackPeerBody>( 3 );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == NetLockstepTestInternal::deliver<NetLockstepRollbackInputMessage>( session, body ) );
    body._listPeer                    = vector<RollbackPeerBody>( 2 );
    body._listPeer[0]._localAdvantage = RollbackSession::kFrameWindow + 1;
    SW_EXPECT_TRUE( NetHandleResult::Malformed == NetLockstepTestInternal::deliver<NetLockstepRollbackInputMessage>( session, body ) );
    for ( int32 frame = 0; frame < 4; ++frame )
    {
        SW_EXPECT_TRUE( session.advanceFrame( 0 ) );
    }
    SW_EXPECT_EQUAL( RollbackDesc{}._inputDelay - 1, session.getConfirmedFrame() ); // 지연 프레임까지만 안다
}

SW_TEST_FILE_END()
