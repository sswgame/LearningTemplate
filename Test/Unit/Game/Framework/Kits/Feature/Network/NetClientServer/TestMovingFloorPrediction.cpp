// MovingFloorPredictionTest — 틱 함수 바닥(왕복 발판 · 승강기 · 회전판) 위의 이동 예측: 명령마다 바닥을 그 틱에 두면 지연 · 손실에서도 보정이 없고, 탄 채로 실려 가며, 다시 돌려도 같다.
// 실제 3D 물리(Jolt), 디바이스 · 소켓 없음(nogpu — 망은 틱 수의 줄이다).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Foundation/Network/Replication/ClientPrediction.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/InterpToMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetClientServer/PredictionOwnerState.h"

#include <utility>

SW_TEST_FILE_BEGIN( TestMovingFloorPrediction )

using namespace sw;

namespace
{
    enum class FloorTestType : uint8
    {
        PingPong = 0, ///< 2 초에 2 m 갔다 온다
        Lift,         ///< 2 초에 2 m 오르내린다
        Rotation      ///< 초당 0.5 라디안 돈다
    };

    /** @brief 입력 하나와 그 틱입니다. */
    struct FloorTestInput
    {
        ControlIntent _intent{};
        uint32        _tick{ 0 };
    };

    /** @brief 땅 · 움직이는 바닥 하나 · 네트가 움직이는 폰 하나인 월드입니다. 폰은 바닥 위(회전판은 가운데에서 1 m)에 선다. */
    struct FloorTestWorld
    {
        static constexpr float32 kTick            = 1.0f / 30.0f;
        static constexpr uint32  kStride          = 2; ///< 걸음 하나가 서버 틱 둘(kTick 은 kTickStep 의 두 배)
        static constexpr int64   kFloorTickOffset = 1000; ///< 서버가 정한 바닥 틱 − 입력 틱

        GameObjectManager           _manager{};
        InterpToMovementComponent*  _pFloor{ nullptr };
        CharacterMovementComponent* _pMovement{ nullptr };
        CharacterMoveState          _state{};

        void populate( FloorTestType type )
        {
            RigidBodyComponent* pGround = _manager.createGameObject( hashed_string( "Ground" ) )->addComponent<RigidBodyComponent>();
            PhysicsShapeDesc3D  box;
            box._type        = PhysicsShapeType3D::Box;
            box._halfExtents = float3{ 50.0f, 0.5f, 50.0f };
            pGround->setShape( box );
            pGround->setBodyType( PhysicsBodyType::Static );
            pGround->setLocalPosition( float3{ 0.0f, -0.5f, 0.0f } );

            GameObject*         pFloorObject = _manager.createGameObject( hashed_string( "Floor" ) );
            RigidBodyComponent* pFloorBody   = pFloorObject->addComponent<RigidBodyComponent>();
            PhysicsShapeDesc3D  slab;
            slab._type        = PhysicsShapeType3D::Box;
            slab._halfExtents = float3{ 3.0f, 0.1f, 3.0f };
            pFloorBody->setShape( slab );
            pFloorBody->setBodyType( PhysicsBodyType::Kinematic );
            pFloorBody->setLocalPosition( float3{ 0.0f, 0.2f, 0.0f } );
            _pFloor               = pFloorObject->addComponent<InterpToMovementComponent>();
            const float3 waypoint = type == FloorTestType::Lift ? float3{ 0.0f, 2.0f, 0.0f } : float3{ 2.0f, 0.0f, 0.0f };
            if ( type == FloorTestType::Rotation )
                _pFloor->setTurnRate( Radians::fromRadians( 0.5f ) );
            else
                _pFloor->setPath( vector<float3>{ waypoint }, sw::Duration::fromSeconds( 2 ), LoopMode::PingPong );

            GameObject* pWalker = _manager.createGameObject( hashed_string( "Walker" ) );
            pWalker->addComponent<CharacterControllerComponent>()->setLocalPosition( float3{ type == FloorTestType::Rotation ? 1.0f : 0.0f, 0.35f, 0.0f } );
            pWalker->addComponent<PawnComponent>()->setAutoPossess( PawnAutoPossess::None );
            _pMovement = pWalker->addComponent<CharacterMovementComponent>();
            _manager.beginPlay();
            _manager.update( GameSeconds{ 1.0f / 60.0f } ); // 첫 물리 프레임이 캐릭터 · 바디를 짓는다
            _pMovement->setNetDriven( true );
            _state = _pMovement->getState();
            // 바닥의 첫 틱 자세 위에 세운다 — 시작 자리는 시험의 틱(입력 0 + 차이)에서 잰다.
            float3     position;
            quaternion rotation;
            SW_REQUIRE_TRUE( _pFloor->tryComputePose( static_cast<float64>( kFloorTickOffset ) * static_cast<float64>( kTick ), position, rotation ) );
            const float3 local{ type == FloorTestType::Rotation ? 1.0f : 0.0f, 0.1f, 0.0f };
            _state._motion._position = position + float3::transform( local, rotation );
        }

        CharacterMoveState simulate( const CharacterMoveState& state, const FloorTestInput& input, CharacterMotionPass pass )
        {
            ScopedMovingPlatformPose floorStep{ _manager, kStride };
            const int64     floorTick = static_cast<int64>( input._tick ) + kFloorTickOffset;
            floorStep.beginTick( floorTick - 1, floorTick );
            const CharacterMoveState next = _pMovement->simulate( state, input._intent, kTick, pass );
            floorStep.endTick( floorTick );
            _pMovement->setState( next ); // 접촉은 새 자세의 바닥에서 찾는다
            return next;
        }

        void step( const FloorTestInput& input ) { _state = simulate( _state, input, CharacterMotionPass::Live ); }

        /** @brief 틱 @p tick 의 바닥 기준 자리입니다. */
        float3 computeFloorLocal( uint32 tick ) const
        {
            float3     position;
            quaternion rotation;
            if ( _pFloor->tryComputePose( static_cast<float64>( static_cast<int64>( tick ) + kFloorTickOffset ) * static_cast<float64>( kTick ), position, rotation ) == false )
                return float3{};
            return float3::transform( _state._motion._position - position, std::as_const( rotation ).inverse() );
        }
    };

    FloorTestInput makeInput( uint32 tick, uint32 walkFromTick )
    {
        FloorTestInput input;
        input._tick = tick;
        if ( tick >= walkFromTick )
            input._intent._move = float2{ 0.0f, 1.0f };
        input._intent.quantize();
        return input;
    }

    /** @brief 지연 네 틱(약 130 ms) · 상태 넷 중 하나 손실 · 입력 셋씩 몰려 오는 서버에서 @p tickCount 틱을 돌립니다. @p walkFromTick 부터 앞으로 걷는다. */
    void runOnFloor( FloorTestType type, uint32 tickCount, uint32 walkFromTick, uint32& outCorrectionCount, float32& outError, float32& outSlip )
    {
        constexpr uint32 kDelayTicks = 4;
        FloorTestWorld   server;
        FloorTestWorld   client;
        server.populate( type );
        client.populate( type );
        ClientPrediction<CharacterMoveState, FloorTestInput> prediction;
        vector<test::PredictionOwnerState>         listInFlight;
        uint32                                               serverTick = 0;
        float3                                               firstLocal{};
        outSlip = 0.0f;
        for ( uint32 tick = 1; tick <= tickCount; ++tick )
        {
            client.step( makeInput( tick, walkFromTick ) );
            SW_REQUIRE_TRUE( prediction.record( tick, makeInput( tick, walkFromTick ), client._state ) );
            if ( tick == 10 )
                firstLocal = client.computeFloorLocal( tick );
            if ( 10 < tick && tick < walkFromTick )
                outSlip = MathUtil::max( outSlip, float3::getDistance( firstLocal, client.computeFloorLocal( tick ) ) );
            // 서버는 지연 뒤에, 세 틱치를 한 프레임에 몰아 받는다 — 바닥은 명령마다 그 명령의 틱이다.
            const bool bBatchTick = tick > kDelayTicks && tick % 3u == 0u; // 고리 안에서 tick 은 바뀌지 않는다
            while ( bBatchTick && serverTick < tick - kDelayTicks )
            {
                ++serverTick;
                server.step( makeInput( serverTick, walkFromTick ) );
                if ( serverTick % 4u != 0u )
                    listInFlight.push_back( test::PredictionOwnerState{ server._state, serverTick, tick + kDelayTicks } );
            }
            test::PredictionOwnerState::reconcileArrived( listInFlight, tick, prediction, client._state, [&client]( const CharacterMoveState& state, const FloorTestInput& input )
            { return client.simulate( state, input, CharacterMotionPass::Replay ); } );
        }
        while ( serverTick < tickCount )
        {
            ++serverTick;
            server.step( makeInput( serverTick, walkFromTick ) );
        }
        outCorrectionCount = prediction.getCorrectionCount();
        outError           = ( server._state._motion._position - client._state._motion._position ).getLength();
    }
} // namespace

/** @brief [MovingFloorPredictionTest] 왕복 발판 · 승강기 · 회전판 위에 서 있으면 보정이 없고 바닥과 함께 실려 간다 — 입력이 몰려 와도 같다 */
SW_TEST_CASE( MovingFloorPredictionTest, StandingRiderIsCarriedWithoutCorrections )
{
    constexpr FloorTestType kArrType[] = { FloorTestType::PingPong, FloorTestType::Lift, FloorTestType::Rotation };
    for ( const FloorTestType type : kArrType )
    {
        uint32  correctionCount = 0;
        float32 error           = 0.0f;
        float32 slip            = 0.0f;
        runOnFloor( type, 150, 1000, correctionCount, error, slip );
        SW_EXPECT_EQUAL( 0u, correctionCount );
        SW_EXPECT_TRUE( error <= 0.01f );
        SW_EXPECT_TRUE( slip <= 0.15f ); // 회전판은 걸음마다 접선으로 가 조금 밀린다
    }
}

/** @brief [MovingFloorPredictionTest] 바닥 위를 걷다가 내려와 땅으로 옮겨도 예측이 맞는다 */
SW_TEST_CASE( MovingFloorPredictionTest, WalkingOffTheFloorStaysPredicted )
{
    constexpr FloorTestType kArrType[] = { FloorTestType::PingPong, FloorTestType::Rotation };
    for ( const FloorTestType type : kArrType )
    {
        uint32  correctionCount = 0;
        float32 error           = 0.0f;
        float32 slip            = 0.0f;
        runOnFloor( type, 150, 60, correctionCount, error, slip ); // 3 초 걸으면 바닥 끝(3 m)을 넘어 땅이다
        SW_EXPECT_EQUAL( 0u, correctionCount );
        SW_EXPECT_TRUE( error <= 0.01f );
    }
}

/** @brief [MovingFloorPredictionTest] 장치가 사라지면 바디의 자세 · 속도가 되돌아온다 — 물리 프레임은 이 장치를 모른다 */
SW_TEST_CASE( MovingFloorPredictionTest, BodiesReturnAfterTheNetStep )
{
    FloorTestWorld world;
    world.populate( FloorTestType::PingPong );
    const RigidBodyComponent* pBody  = world._pFloor->getOwner().getComponent<RigidBodyComponent>();
    const float3              before = pBody->getWorldPosition();
    world.step( makeInput( 1, 1000 ) );
    const float3 local = world.computeFloorLocal( 1 );
    SW_EXPECT_NEAR( 0.0f, local._x, 0.05f ); // 틱 1001 의 바닥 위다 — 트랜스폼의 바닥이 아니다
    SW_EXPECT_TRUE( float3::getDistance( before, pBody->getWorldPosition() ) < 1.0e-4f );
    {
        ScopedMovingPlatformPose floorStep{ world._manager, FloorTestWorld::kStride };
        floorStep.beginTick( 4, 5 );
        floorStep.endTick( 5 );
    }
    world._manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( float3::getDistance( before, pBody->getWorldPosition() ) < 0.1f );
}

/** @brief [MovingFloorPredictionTest] 서버가 차이를 다시 맞춰 바닥 틱이 여러 틱 뛰어도 선 몸은 바닥 위의 같은 자리에 남는다 */
SW_TEST_CASE( MovingFloorPredictionTest, RiderStaysPutAcrossAFloorTickJump )
{
    FloorTestWorld world;
    world.populate( FloorTestType::PingPong );
    world.step( makeInput( 1, 1000 ) );
    const float3    before   = world.computeFloorLocal( 1 );
    constexpr int64 kJump    = MovingPlatformTickOffset::kMaxDrift + 1; // 다시 맞추는 가장 작은 어긋남
    const int64     fromTick = 1 + FloorTestWorld::kFloorTickOffset;
    {
        ScopedMovingPlatformPose floorStep{ world._manager, FloorTestWorld::kStride };
        floorStep.beginTick( fromTick, fromTick + kJump );
        world._state = world._pMovement->simulate( world._state, makeInput( 2, 1000 )._intent, FloorTestWorld::kTick, CharacterMotionPass::Live );
        floorStep.endTick( fromTick + kJump );
        world._pMovement->setState( world._state );
    }
    SW_EXPECT_TRUE( float3::getDistance( before, world.computeFloorLocal( static_cast<uint32>( 1 + kJump ) ) ) <= 0.05f ); // 한 틱만 실으면 0.27 m 밀린다
}

SW_TEST_FILE_END()
