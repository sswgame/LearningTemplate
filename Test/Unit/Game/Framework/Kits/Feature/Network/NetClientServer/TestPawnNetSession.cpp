#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ClientPawnPrediction.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/PawnNetSession.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ServerPawnSlot.h"

#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationTestTypeTable.h"

namespace sw
{
    /** @brief 한 틱에 의도만큼 옮겨 가는 폰의 상태입니다(이동 상태이자 소유자 상태). */
    REFLECT()
    struct PawnNetSessionTestState
    {
        REFLECT_BODY();

        PROPERTY( Replicated )
        float3 _position{};

        PROPERTY( Replicated )
        MovingPlatformTickOffset _floorTickOffset{};
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestPawnNetSession )

using namespace sw;

namespace
{
    PawnNetSessionTestState stepPawn( const PawnNetSessionTestState& state, const ControlIntent& intent )
    {
        PawnNetSessionTestState next = state;
        next._position._x += intent._move._x;
        return next;
    }

    /** @brief 클라이언트의 폰입니다 — `PawnNetSession::runClientFrame` 이 부르는 예측 규칙이다. */
    struct PredictedTestPawn
    {
        using OwnerState = PawnNetSessionTestState;

        PawnNetSessionTestState _state{};
        ControlIntent           _intent{};
        float3                  _correction{}; ///< 재조정이 옮긴 만큼의 합

        bool                    beginFrame() const { return true; }
        PawnNetSessionTestState captureState() const { return _state; }
        PawnNetInput            takeInput( const PawnNetSessionTestState& ) const { return PawnNetInput{ _intent }; }
        PawnNetSessionTestState simulate( const PawnNetSessionTestState& state, const PawnNetInput& input, CharacterMotionPass ) const { return stepPawn( state, input._intent ); }
        static float3           getPosition( const PawnNetSessionTestState& state ) { return state._position; }
        bool                    isClose( const PawnNetSessionTestState& left, const PawnNetSessionTestState& right ) const { return float3::getDistance( left._position, right._position ) < 0.01f; }
        PawnNetSessionTestState applyOwnerState( const PawnNetSessionTestState& ownerState ) const { return ownerState; }
        void                    applyTick( const PawnNetSessionTestState&, const PawnNetInput&, const PawnNetSessionTestState& current, const float3& correction )
        {
            _state      = current;
            _correction = _correction + correction;
        }
        void applyFrame() const {}
    };

    /** @brief 루프백으로 이은 서버 세션과 클라이언트 세션, 그 사이의 폰 하나입니다. */
    struct PawnNetSessionTestFixture
    {
        static constexpr float32 kFrame                = 1.0f / 60.0f;
        static constexpr uint32  kFirstGimmickObjectID = 1000;

        test::LoopbackCluster                                       _cluster{ 23u };
        NetMessageRouter                                            _arrRouter[2]{};
        GameObjectManager                                           _arrManager[2]{};
        SceneNetContext                                             _arrLink[2]{};
        PawnNetSession                                              _server{ test::kReplicationTestTypes, kFirstGimmickObjectID, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>() };
        PawnNetSession                                              _client{ test::kReplicationTestTypes, kFirstGimmickObjectID, test::ReplicationTestTypeTable::get<test::GimmickTestNetType>() };
        PawnNetSettings                                             _settings{};
        ServerPawnSlot                                              _serverPawn{};
        PawnNetSessionTestState                                     _serverState{};
        PredictedTestPawn                                           _clientPawn{};
        ClientPawnPrediction<PawnNetSessionTestState, PawnNetInput> _prediction{};

        PawnNetSessionTestFixture()
        {
            SW_REQUIRE_TRUE( _cluster.connectSingleClient( 4900, 4901 ) );
            for ( int32 sideIndex = 0; sideIndex < 2; ++sideIndex )
            {
                _arrLink[sideIndex]._pPeers  = &_cluster.getEndpoint( sideIndex );
                _arrLink[sideIndex]._pRouter = &_arrRouter[sideIndex];
                _arrLink[sideIndex]._role    = sideIndex == 0 ? NetPeerRole::Server : NetPeerRole::Client;
                SW_REQUIRE_TRUE( _arrManager[sideIndex].getSubsystem<SceneNetContextSubsystem>().link( _arrLink[sideIndex], 0 ) );
            }
            SW_REQUIRE_TRUE( _prediction.initialize( _settings._netTickInterval, _settings.makeSmoothing() ) );
            SW_REQUIRE_TRUE( _server.start( _arrLink[0], _settings ) );
            SW_REQUIRE_TRUE( _client.start( _arrLink[1], _settings ) );
            _serverPawn._connectionID = _cluster.findSingleServerConnection();
        }

        ~PawnNetSessionTestFixture()
        {
            _server.stop();
            _client.stop();
            for ( GameObjectManager& manager : _arrManager )
            {
                manager.getSubsystem<SceneNetContextSubsystem>().unlink();
            }
        }

        PawnNetSessionTestFixture( const PawnNetSessionTestFixture& )            = delete;
        PawnNetSessionTestFixture& operator=( const PawnNetSessionTestFixture& ) = delete;

        /** @brief 클라이언트의 이동 축을 정합니다. 선을 거친 값으로 자른다 — 조종 시스템도 로컬 의도를 그렇게 폰에 넣는다. */
        void setMove( float32 moveX )
        {
            _clientPawn._intent._move._x = moveX;
            _clientPawn._intent.quantize();
        }

        void run( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _cluster.step( static_cast<float64>( kFrame ) );
                for ( int32 sideIndex = 0; sideIndex < 2; ++sideIndex )
                {
                    (void)_arrRouter[sideIndex].poll( _cluster.getEndpoint( sideIndex ) );
                    _arrManager[sideIndex].update( GameSeconds{ kFrame } );
                }
                _server.addFrameSeconds( kFrame );
                _client.addFrameSeconds( kFrame );
                _server.runServerFrame( _arrManager[0], _arrLink[0], _server.takeFrameSeconds(), [this]()
                { stepServer(); } );
                _client.runClientFrame( _arrManager[1], _client.takeFrameSeconds(), _prediction, _clientPawn );
            }
        }

        void stepServer()
        {
            const optional<uint32> lastTick = _serverPawn.pollIntents( _server, [this]( const PawnNetInput& input, const optional<int64> )
            { _serverState = stepPawn( _serverState, input._intent ); } );
            _serverState._floorTickOffset   = _serverPawn._floorTickOffset;
            if ( lastTick.has_value() )
                _server.publishOwnerState( _serverPawn._connectionID, *lastTick, _serverState );
        }
    };
} // namespace

/**
 * @brief [PawnNetSessionTest] 같은 걸음은 보정 없이 맞고, 서버만 아는 밀림은 한 번의 보정으로 따라가며, 두 쪽이 같은 바닥 틱을 쓴다
 * @details 음성 대조: 보정량을 `applyTick` 에 넘기지 않으면 합이 0 이고, 소유자 상태의 바닥 틱 차이를 옮기지 않으면 클라이언트의 바닥 틱이 없다.
 */
SW_TEST_CASE( PawnNetSessionTest, ClientPredictsAndFollowsTheServer )
{
    PawnNetSessionTestFixture fixture;
    fixture.setMove( 0.1f );
    fixture.run( 90 );
    SW_EXPECT_TRUE( fixture._serverState._position._x > 0.5f );
    SW_EXPECT_EQUAL( 0u, fixture._prediction.getCorrectionCount() );

    fixture._serverState._position._x += 0.5f; // 서버만 아는 밀림
    fixture.run( 60 );
    fixture.setMove( 0.0f );
    fixture.run( 60 );
    SW_EXPECT_EQUAL( 1u, fixture._prediction.getCorrectionCount() );
    SW_EXPECT_NEAR( 0.5f, fixture._clientPawn._correction._x, 0.001f );
    SW_EXPECT_NEAR( fixture._serverState._position._x, fixture._clientPawn._state._position._x, 0.001f );

    SW_REQUIRE_TRUE( fixture._client.findFloorTick().has_value() );
    SW_EXPECT_EQUAL( *fixture._serverPawn._floorTickOffset.findTick( fixture._client.getTick() ), *fixture._client.findFloorTick() );
}

/** @brief [PawnNetSessionTest] 세션을 다시 시작해도 입력 틱은 이어 세고(줄이면 서버가 낡은 입력으로 버린다), 앞 서버의 바닥 틱 차이는 잊는다 */
SW_TEST_CASE( PawnNetSessionTest, RestartKeepsTheInputTick )
{
    PawnNetSessionTestFixture fixture;
    fixture.run( 60 );
    const uint32 inputTick = fixture._client.getTick();
    SW_REQUIRE_TRUE( inputTick > 0 && fixture._client.findFloorTick().has_value() );
    fixture._client.stop();
    SW_EXPECT_FALSE( fixture._client.isClient() );
    SW_REQUIRE_TRUE( fixture._client.start( fixture._arrLink[1], fixture._settings ) );
    SW_EXPECT_EQUAL( inputTick, fixture._client.getTick() );
    SW_EXPECT_FALSE( fixture._client.findFloorTick().has_value() );
}

/** @brief [PawnNetSessionTest] 틱 간격이 서버 틱의 정수 배수가 아니면 알리고 시작하지 않는다 */
SW_TEST_CASE( PawnNetSessionTest, RefusesAnIntervalOffTheServerTick )
{
    PawnNetSessionTestFixture fixture;
    fixture._client.stop();
    fixture._settings._netTickInterval = Duration::fromSeconds( 1.0 / 45.0 );
    SW_EXPECT_LOG( "PawnNetSession.TickIntervalNotMultiple" );
    SW_EXPECT_FALSE( fixture._client.start( fixture._arrLink[1], fixture._settings ) );
    SW_EXPECT_TRUE( fixture._client.getRole() == NetSessionRole::None );
}

SW_TEST_FILE_END()

#include "TestPawnNetSession.cpp.gen.inl"
