// 캐릭터 컨트롤러 3D · 2D 의 입력이 `PhysicsBodyStorageSubsystem` 의 칸(`PhysicsCommandPage`)에 든 뒤에도 예전 컴포넌트 멤버 + 잠금 때와 같은 값을 같은 단계에서 꺼낸다.
// 쓰는 쪽: 아무 틱 워커(`setMoveVelocity` · `jump` · `addRootMotionDisplacement` …, 칸의 잠금 아래). 읽는 쪽: 게임 스레드의 물리 프레임(`onPhysicsFrameBegin` · `onPrePhysicsStep`).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"
#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCharacterCommandStore )

using namespace sw;

namespace
{
    /** @struct CharacterControllerComponentTestAccess @brief `CharacterControllerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CharacterControllerComponentTestAccess
    {
        static constexpr const utf8* kGetUpDirection = "getUpDirection";

        static float3 getUpDirection( const CharacterControllerComponent& self ) { return test::ReflectedMethod<float3()>::call( self, kGetUpDirection ); }
    };

    constexpr float32 kCommandStoreFrame = 1.0f / 60.0f;

    /** @brief @p position 에 3D 캐릭터 컨트롤러 하나를 든 오브젝트를 만듭니다(바닥 없음 — 떨어지며 수평 입력만 본다). */
    CharacterControllerComponent* addCommandStoreCharacter( GameObjectManager& manager, const utf8* pName, const float3& position )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        SW_EXPECT_NOT_NULL( pObject ); // REQUIRE 는 void 를 돌려주며 끝나 포인터를 돌려주는 이 함수에서 쓸 수 없다
        CharacterControllerComponent* pController = pObject != nullptr ? pObject->addComponent<CharacterControllerComponent>() : nullptr;
        SW_EXPECT_NOT_NULL( pController );
        if ( pController != nullptr )
            pController->setLocalPosition( position );
        return pController;
    }
} // namespace

/**
 * @brief [CharacterCommandStoreTest] 입력은 컨트롤러마다 따로다 — 한 칸에 쓴 요청이 다른 칸에 보이지 않고, 수직 성분은 예전처럼 버린다
 */
SW_TEST_CASE( CharacterCommandStoreTest, MoveRequestStaysInItsOwnSlot )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pFirst  = addCommandStoreCharacter( manager, "First", float3{ 0.0f, 10.0f, 0.0f } );
    CharacterControllerComponent* pSecond = addCommandStoreCharacter( manager, "Second", float3{ 0.0f, 10.0f, 20.0f } );
    pFirst->setMoveVelocity( float3{ 2.0f, 7.0f, -1.0f } );

    const float3 first  = pFirst->getRequestedMoveVelocity();
    const float3 second = pSecond->getRequestedMoveVelocity();
    SW_EXPECT_EQUAL( 2.0f, first._x );
    SW_EXPECT_EQUAL( 0.0f, first._y );
    SW_EXPECT_EQUAL( -1.0f, first._z );
    SW_EXPECT_EQUAL( 0.0f, second._x );
    SW_EXPECT_EQUAL( 0.0f, second._z );

    // 다시 지어도(속성 변경) 칸은 컴포넌트의 수명이라 요청이 남는다.
    pFirst->setRadius( 0.4f );
    SW_EXPECT_EQUAL( 2.0f, pFirst->getRequestedMoveVelocity()._x );
}

/**
 * @brief [CharacterCommandStoreTest] 놓은 칸을 다음 컨트롤러가 받으면 기본값으로 시작한다(앞 주인의 요청이 새지 않는다)
 */
SW_TEST_CASE( CharacterCommandStoreTest, ReusedSlotStartsEmpty )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pOld = addCommandStoreCharacter( manager, "Old", float3{} );
    pOld->setMoveVelocity( float3{ 3.0f, 0.0f, 4.0f } );
    GameObject& owner = pOld->getOwner();
    SW_REQUIRE_TRUE( owner.removeComponent( pOld ) );

    CharacterControllerComponent* pNew = owner.addComponent<CharacterControllerComponent>();
    SW_REQUIRE_NOT_NULL( pNew );
    const float3 requested = pNew->getRequestedMoveVelocity();
    SW_EXPECT_EQUAL( 0.0f, requested._x );
    SW_EXPECT_EQUAL( 0.0f, requested._z );
}

/**
 * @brief [CharacterCommandStoreTest] 대기 입력은 예전 단계에서 한 번만 꺼낸다 — 루트 모션은 한 물리 프레임에 다 가고(두 번 가지 않는다), 점프는 다음 스텝에 든다
 * @details 같은 높이에서 떨어지는 셋을 나란히 두고 하나에는 루트 모션 1 m, 하나에는 점프를 준다. 바닥이 없어 막는 것이 없으므로 차이가 그 입력만큼이다.
 */
SW_TEST_CASE( CharacterCommandStoreTest, PendingInputIsConsumedOnceByThePhysicsStep )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pIdle          = addCommandStoreCharacter( manager, "Idle", float3{ 0.0f, 50.0f, 0.0f } );
    CharacterControllerComponent* pRoot          = addCommandStoreCharacter( manager, "Root", float3{ 0.0f, 50.0f, 10.0f } );
    CharacterControllerComponent* pJumpCharacter = addCommandStoreCharacter( manager, "Jumper", float3{ 0.0f, 50.0f, 20.0f } );
    manager.beginPlay();
    manager.update( GameSeconds{ kCommandStoreFrame } ); // 첫 물리 프레임이 캐릭터를 짓는다

    pRoot->addRootMotionDisplacement( float3{ 1.0f, 5.0f, 0.0f } ); // 수직은 버린다
    pJumpCharacter->jump( 6.0f );
    for ( uint32 frame = 0; frame < 20; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }

    const float3 idle           = pIdle->getSimulatedPosition();
    const float3 root           = pRoot->getSimulatedPosition();
    const float3 jumpedPosition = pJumpCharacter->getSimulatedPosition();
    SW_EXPECT_NEAR( 1.0f, root._x - idle._x, 1.0e-3f );
    SW_EXPECT_NEAR( idle._y, root._y, 1.0e-4f );
    SW_EXPECT_TRUE( jumpedPosition._y > idle._y + 1.0f );
    SW_EXPECT_NEAR( idle._x, jumpedPosition._x, 1.0e-4f );
}

/**
 * @brief [CharacterCommandStoreTest] 2D 컨트롤러도 칸이 따로이고 요청이 남는다(`CharacterCommand2D`)
 */
SW_TEST_CASE( CharacterCommandStoreTest, MoveRequest2DStaysInItsOwnSlot )
{
    GameObjectManager manager;
    GameObject*       pFirstObject  = manager.createGameObject( hashed_string( "First2D" ) );
    GameObject*       pSecondObject = manager.createGameObject( hashed_string( "Second2D" ) );
    SW_REQUIRE_NOT_NULL( pFirstObject );
    SW_REQUIRE_NOT_NULL( pSecondObject );
    CharacterController2DComponent* pFirst  = pFirstObject->addComponent<CharacterController2DComponent>();
    CharacterController2DComponent* pSecond = pSecondObject->addComponent<CharacterController2DComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );

    pFirst->setMoveVelocity( -1.5f );
    pFirst->jump( 4.0f );
    SW_EXPECT_EQUAL( -1.5f, pFirst->getRequestedMoveVelocity() );
    SW_EXPECT_EQUAL( 0.0f, pSecond->getRequestedMoveVelocity() );
    pFirst->setRadius( 0.5f );
    SW_EXPECT_EQUAL( -1.5f, pFirst->getRequestedMoveVelocity() );
}

/**
 * @brief [CharacterCommandStoreTest] `TeleportType::ResetPhysics` 순간이동은 "그 자리에 멈춰 놓기" 다 — 떨어지던 속도 · 발사의 공중 관성 · 강체 회전을 잇지 않는다(개발 명령 `object.place`)
 * @details 바닥 없이 캐릭터는 옆으로 쏘고 강체는 돌려 20 프레임 떨어뜨린 뒤(수직 약 -3 m/s, 수평 5 m/s) 위로 옮긴다. 다음 프레임 속도는 중력 한 프레임어치뿐이다.
 */
SW_TEST_CASE( CharacterCommandStoreTest, ResetPhysicsTeleportDropsInheritedMotion )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pCharacter = addCommandStoreCharacter( manager, "Placed", float3{ 0.0f, 50.0f, 0.0f } );
    GameObject*                   pCrate     = manager.createGameObject( hashed_string( "PlacedCrate" ) );
    SW_REQUIRE_NOT_NULL( pCrate );
    RigidBodyComponent* pBody = pCrate->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    pBody->setShape( box );
    pBody->setBodyType( PhysicsBodyType::Dynamic );
    pBody->setLocalPosition( float3{ 0.0f, 50.0f, 20.0f } );
    manager.beginPlay();
    manager.update( GameSeconds{ kCommandStoreFrame } ); // 첫 물리 프레임이 캐릭터 · 바디를 짓는다

    pCharacter->launch( float3{ 5.0f, 0.0f, 0.0f } );
    pBody->setAngularVelocity( float3{ 0.0f, 3.0f, 0.0f } );
    for ( uint32 frame = 0; frame < 20; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    SW_REQUIRE_TRUE( pCharacter->getVelocity()._y < -2.0f );
    SW_REQUIRE_TRUE( pCharacter->getVelocity()._x > 4.0f );
    SW_REQUIRE_TRUE( pBody->getLinearVelocity()._y < -2.0f );

    pCharacter->teleportTo( float3{ 0.0f, 60.0f, 0.0f }, TeleportType::ResetPhysics );
    pBody->teleportTo( float3{ 0.0f, 60.0f, 20.0f }, TeleportType::ResetPhysics );
    manager.update( GameSeconds{ kCommandStoreFrame } );

    const float32 oneFrameOfGravity = 9.81f * kCommandStoreFrame * 2.0f; // 한 프레임 스텝 수 여유
    const float3  character         = pCharacter->getVelocity();
    SW_EXPECT_NEAR( 0.0f, character._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, character._z, 1.0e-4f );
    SW_EXPECT_TRUE( character._y > -oneFrameOfGravity );
    SW_EXPECT_TRUE( pCharacter->getSimulatedPosition()._y > 59.0f );
    SW_EXPECT_TRUE( pBody->getLinearVelocity()._y > -oneFrameOfGravity );
    SW_EXPECT_NEAR( 0.0f, pBody->getAngularVelocity().getLength(), 1.0e-3f );
}

/**
 * @brief [CharacterCommandStoreTest] 결함: 손으로 돌리는 캐릭터의 루트 모션이 걸음 없는 프레임마다 쌓여 다음 걸음에 한꺼번에 나갔다 — 면 속도처럼 그 프레임의 속도만 든다
 * @details 입력이 끊긴 동안의 서버 폰 자리다. 프레임마다 0.1 m(6 m/s)를 30 프레임 주고 1/30 초 걸음 하나를 돌리면 0.2 m 다(예전에는 3 m). 다시 돌리는 걸음은 루트 모션을 보지 않고, 그 프레임의 다음 실제 걸음은 다시 든다.
 */
SW_TEST_CASE( CharacterCommandStoreTest, ManualRootMotionDoesNotPileUpBetweenSteps )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pCharacter = addCommandStoreCharacter( manager, "NetPawn", float3{ 0.0f, 50.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pCharacter );
    manager.beginPlay();
    manager.update( GameSeconds{ kCommandStoreFrame } );
    pCharacter->setManualSimulation( true );
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        pCharacter->addRootMotionDisplacement( float3{ 0.1f, 0.0f, 0.0f } );
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    constexpr float32          kStep    = 1.0f / 30.0f;
    const CharacterMotionState start    = pCharacter->getMotionState();
    const CharacterMotionState replayed = pCharacter->simulateMotion( start, CharacterMotionInput{}, kStep, CharacterMotionPass::Replay );
    SW_EXPECT_NEAR( 0.0f, replayed._position._x - start._position._x, 1.0e-3f );
    const CharacterMotionState first = pCharacter->simulateMotion( start, CharacterMotionInput{}, kStep, CharacterMotionPass::Live );
    SW_EXPECT_NEAR( 0.2f, first._position._x - start._position._x, 1.0e-3f );
    // 루트 모션이 없는 프레임의 걸음은 더 가지 않는다.
    manager.update( GameSeconds{ kCommandStoreFrame } );
    const CharacterMotionState second = pCharacter->simulateMotion( first, CharacterMotionInput{}, kStep, CharacterMotionPass::Live );
    SW_EXPECT_NEAR( 0.0f, second._position._x - first._position._x, 1.0e-3f );
}

/**
 * @brief [CharacterCommandStoreTest] 결함: 걸음의 주인(물리 스텝 ↔ 손 걸음)이 바뀌어도 앞 주인이 쓰지 않은 발사 · 점프 · 루트 모션이 남아 다음 주인의 첫 걸음에 나갔다 — 이동 요청만 남는다
 * @details 걸음이 돌지 않는 남의 모습(보간 몸)이 발사대 · 루트 모션을 받은 뒤 세션이 끝나 물리 스텝으로 돌아오는 자리다.
 */
SW_TEST_CASE( CharacterCommandStoreTest, ManualSimulationSwitchDropsUnconsumedOneShots )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pIdle   = addCommandStoreCharacter( manager, "Idle", float3{ 0.0f, 50.0f, 0.0f } );
    CharacterControllerComponent* pRemote = addCommandStoreCharacter( manager, "Remote", float3{ 0.0f, 50.0f, 10.0f } );
    SW_REQUIRE_NOT_NULL( pIdle );
    SW_REQUIRE_NOT_NULL( pRemote );
    manager.beginPlay();
    manager.update( GameSeconds{ kCommandStoreFrame } );
    pIdle->setManualSimulation( true );
    pRemote->setManualSimulation( true );
    for ( uint32 frame = 0; frame < 10; ++frame )
    {
        pRemote->addRootMotionDisplacement( float3{ 0.1f, 0.0f, 0.0f } );
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    pRemote->launch( float3{ 6.0f, 8.0f, 0.0f } );
    pRemote->jump( 9.0f );
    pRemote->addRootMotionDisplacement( float3{ 1.0f, 0.0f, 0.0f } );
    pRemote->setMoveVelocity( float3{ 0.0f, 0.0f, 1.0f } );
    pIdle->setManualSimulation( false );
    pRemote->setManualSimulation( false );
    SW_EXPECT_EQUAL( 1.0f, pRemote->getRequestedMoveVelocity()._z );
    for ( uint32 frame = 0; frame < 10; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    SW_EXPECT_NEAR( pIdle->getSimulatedPosition()._x, pRemote->getSimulatedPosition()._x, 1.0e-3f );
    SW_EXPECT_NEAR( pIdle->getSimulatedPosition()._y, pRemote->getSimulatedPosition()._y, 1.0e-3f );
}

/**
 * @brief [CharacterCommandStoreTest] 결함: 속도를 잇는 순간이동(`TeleportPhysics`) · 월드 원점 이동이 떨어지던 속도를 지웠다 — 떨어지던 몸은 계속 떨어진다
 */
SW_TEST_CASE( CharacterCommandStoreTest, TeleportPhysicsKeepsTheFall )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pCharacter = manager.createGameObject( hashed_string( "Walker" ) )->addComponent<CharacterControllerComponent>();
    pCharacter->setLocalPosition( float3{ 0.0f, 50.0f, 0.0f } );
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    const float32 falling = pCharacter->getVelocity()._y;
    SW_REQUIRE_TRUE( falling < -2.0f );
    pCharacter->teleportTo( float3{ 100.0f, 80.0f, 0.0f } );
    manager.update( GameSeconds{ kCommandStoreFrame } );
    SW_EXPECT_TRUE( pCharacter->getVelocity()._y < falling );
    pCharacter->teleportTo( float3{ 0.0f, 80.0f, 0.0f }, TeleportType::WorldOriginShift );
    manager.update( GameSeconds{ kCommandStoreFrame } );
    SW_EXPECT_TRUE( pCharacter->getVelocity()._y < falling );
}

/**
 * @brief [CharacterCommandStoreTest] 결함: 2D 캐릭터는 운동을 지우는 순간이동 뒤에도 발사의 수평 관성이 남았다 — 3D 와 같이 수직 · 수평을 모두 지우고, 속도를 잇는 순간이동은 잇는다
 */
SW_TEST_CASE( CharacterCommandStoreTest, ResetPhysicsTeleportStopsThe2DCharacter )
{
    GameObjectManager               manager;
    CharacterController2DComponent* pCharacter = manager.createGameObject( hashed_string( "Walker2D" ) )->addComponent<CharacterController2DComponent>();
    pCharacter->setLocalPosition( float3{ 0.0f, 50.0f, 0.0f } );
    manager.beginPlay();
    manager.update( GameSeconds{ kCommandStoreFrame } );
    pCharacter->launch( float2{ 5.0f, 0.5f } );
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    SW_REQUIRE_TRUE( pCharacter->getVelocity()._x > 4.0f );
    const float32 falling = pCharacter->getVelocity()._y;
    SW_REQUIRE_TRUE( falling < -2.0f );
    pCharacter->teleportTo( float3{ 0.0f, 80.0f, 0.0f } );
    manager.update( GameSeconds{ kCommandStoreFrame } );
    SW_EXPECT_TRUE( pCharacter->getVelocity()._y < falling );
    pCharacter->teleportTo( float3{ 0.0f, 90.0f, 0.0f }, TeleportType::ResetPhysics );
    manager.update( GameSeconds{ kCommandStoreFrame } );
    SW_EXPECT_NEAR( 0.0f, pCharacter->getVelocity()._x, 1.0e-3f );
    SW_EXPECT_TRUE( pCharacter->getVelocity()._y > -2.0f );
}

/**
 * @brief [CharacterCommandStoreTest] 오르기 요청은 그 프레임만 중력 없이 준 속도로 움직이고(방식 Climbing), 부르지 않으면 그 자리에서 떨어지기 시작한다(오르던 속도를 잇지 않는다)
 */
SW_TEST_CASE( CharacterCommandStoreTest, ClimbVelocityReplacesGravityForOneFrame )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pCharacter = addCommandStoreCharacter( manager, "Climber", float3{ 0.0f, 50.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pCharacter );
    manager.beginPlay();
    manager.update( GameSeconds{ kCommandStoreFrame } ); // 첫 물리 프레임이 캐릭터를 짓는다
    const float3 start = pCharacter->getSimulatedPosition();
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        pCharacter->applyClimbVelocity( float3{ 0.5f, 2.0f, 0.0f } );
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    const float3 risen = pCharacter->getSimulatedPosition();
    SW_EXPECT_TRUE( pCharacter->getMovementMode() == CharacterMovementMode::Climbing );
    SW_EXPECT_NEAR( start._y + 1.0f, risen._y, 0.1f );
    SW_EXPECT_NEAR( start._x + 0.25f, risen._x, 0.05f );

    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    SW_EXPECT_TRUE( pCharacter->getMovementMode() == CharacterMovementMode::Falling );
    SW_EXPECT_TRUE( pCharacter->getSimulatedPosition()._y < risen._y );
    SW_EXPECT_NEAR( risen._x, pCharacter->getSimulatedPosition()._x, 1.0e-3f );
}

/**
 * @brief [CharacterCommandStoreTest] 수직 이동 속도는 헤엄칠 때만 든다 — 물(밀도 1)에서는 위 · 아래로 가고, 물 밖에서는 떨어지는 것과 같다
 */
SW_TEST_CASE( CharacterCommandStoreTest, VerticalMoveSpeedOnlySwims )
{
    GameObjectManager             manager;
    CharacterControllerComponent* pUp   = addCommandStoreCharacter( manager, "Up", float3{ 0.0f, 50.0f, 0.0f } );
    CharacterControllerComponent* pDown = addCommandStoreCharacter( manager, "Down", float3{ 0.0f, 50.0f, 10.0f } );
    CharacterControllerComponent* pIdle = addCommandStoreCharacter( manager, "Idle", float3{ 0.0f, 50.0f, 20.0f } );
    CharacterControllerComponent* pAir  = addCommandStoreCharacter( manager, "Air", float3{ 0.0f, 50.0f, 30.0f } );
    CharacterControllerComponent* pFall = addCommandStoreCharacter( manager, "Fall", float3{ 0.0f, 50.0f, 40.0f } );
    manager.beginPlay();
    manager.update( GameSeconds{ kCommandStoreFrame } );
    pUp->setVerticalMoveSpeed( 2.0f );
    pDown->setVerticalMoveSpeed( -2.0f );
    pAir->setVerticalMoveSpeed( 2.0f );
    PhysicsFieldSample water;
    water._fluidDensity = 1.0f;
    water._immersion    = 1.0f;
    water._drag         = 1.0f;
    for ( uint32 frame = 0; frame < 60; ++frame )
    {
        for ( CharacterControllerComponent* pCharacter : { pUp, pDown, pIdle } )
        {
            pCharacter->applyPhysicsField( water );
        }
        manager.update( GameSeconds{ kCommandStoreFrame } );
    }
    SW_EXPECT_TRUE( pUp->getMovementMode() == CharacterMovementMode::Swimming );
    SW_EXPECT_NEAR( 2.0f, pUp->getSimulatedPosition()._y - pIdle->getSimulatedPosition()._y, 0.2f );
    SW_EXPECT_NEAR( -2.0f, pDown->getSimulatedPosition()._y - pIdle->getSimulatedPosition()._y, 0.2f );
    SW_EXPECT_NEAR( pFall->getSimulatedPosition()._y, pAir->getSimulatedPosition()._y, 1.0e-4f );
}

/**
 * @brief [CharacterCommandStoreTest] 지역이 위 방향을 정하면(행성) 옆면 · 아랫면에서도 표면에 서고, 뛰면 같은 면으로 돌아온다
 * @details 원점의 반지름 4 m 정적 구. 지역 볼륨 대신 걸음마다 중심에서 바깥을 향한 `_gravityUp` 을 싣는다(`ZoneBehaviors` 의 FromCenter 와 같은 값).
 */
SW_TEST_CASE( CharacterCommandStoreTest, RadialGravityWalksAroundAPlanet )
{
    constexpr float32 kPlanetRadius = 4.0f;

    GameObjectManager manager;
    GameObject*       pPlanet = manager.createGameObject( hashed_string( "Planet" ) );
    SW_REQUIRE_NOT_NULL( pPlanet );
    RigidBodyComponent* pBody = pPlanet->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    PhysicsShapeDesc3D sphere;
    sphere._type   = PhysicsShapeType3D::Sphere;
    sphere._radius = kPlanetRadius;
    pBody->setShape( sphere );
    pBody->setBodyType( PhysicsBodyType::Static );

    CharacterControllerComponent* pSide  = addCommandStoreCharacter( manager, "Side", float3{ 6.0f, 0.0f, 0.0f } );
    CharacterControllerComponent* pUnder = addCommandStoreCharacter( manager, "Under", float3{ 0.0f, -7.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pSide );
    SW_REQUIRE_NOT_NULL( pUnder );
    manager.beginPlay();

    const auto step = [&]( uint32 frameCount )
    {
        for ( uint32 frame = 0; frame < frameCount; ++frame )
        {
            for ( CharacterControllerComponent* pCharacter : { pSide, pUnder } )
            {
                PhysicsFieldSample planet;
                planet._gravityUp = pCharacter->getSimulatedPosition().normalized();
                pCharacter->applyPhysicsField( planet );
            }
            manager.update( GameSeconds{ kCommandStoreFrame } );
        }
    };
    step( 120 );
    SW_EXPECT_TRUE( pSide->isGrounded() );
    SW_EXPECT_TRUE( pUnder->isGrounded() );
    SW_EXPECT_NEAR( kPlanetRadius, pSide->getSimulatedPosition()._x, 0.2f );
    SW_EXPECT_NEAR( -kPlanetRadius, pUnder->getSimulatedPosition()._y, 0.2f );
    SW_EXPECT_NEAR( 1.0f, CharacterControllerComponentTestAccess::getUpDirection( *pSide )._x, 0.02f );
    SW_EXPECT_NEAR( -1.0f, CharacterControllerComponentTestAccess::getUpDirection( *pUnder )._y, 0.02f );

    pSide->jump( 5.0f );
    step( 15 );
    SW_EXPECT_TRUE( pSide->getSimulatedPosition()._x > kPlanetRadius + 0.5f );
    step( 90 );
    SW_EXPECT_TRUE( pSide->isGrounded() );
    SW_EXPECT_NEAR( kPlanetRadius, pSide->getSimulatedPosition()._x, 0.2f );
}

/**
 * @brief [CharacterCommandStoreTest] 결함: 면 속도 대기를 스텝이 도는 프레임에만 비워, 스텝이 없는 프레임마다 그 프레임의 호출이 더해졌다 — 면이 나르는 거리는 프레임률과 무관하다
 * @details 프레임마다 같은 면 속도를 주며(컨베이어가 틱마다 준다) 1 초를 60 Hz 와 240 Hz 로 돈다. 고치기 전 240 Hz 는 스텝마다 네 프레임 치가 쌓여 네 배를 갔다.
 */
SW_TEST_CASE( CharacterCommandStoreTest, SurfaceVelocityDoesNotScaleWithTheFrameRate )
{
    constexpr uint32  kStepCount          = 60;
    constexpr float32 kSurfaceSpeed       = 2.0f;
    constexpr uint32  kArrFrameCountPerStep[] = { 1, 4 };
    float32           arrCarried[]        = { 0.0f, 0.0f };
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObjectManager             manager;
        CharacterControllerComponent* pRider = addCommandStoreCharacter( manager, "Rider", float3{ 0.0f, 50.0f, 0.0f } );
        SW_REQUIRE_NOT_NULL( pRider );
        manager.beginPlay();
        const uint32  framesPerStep = kArrFrameCountPerStep[index];
        const float32 frame         = kCommandStoreFrame / static_cast<float32>( framesPerStep );
        for ( uint32 frameIndex = 0; frameIndex < kStepCount * framesPerStep; ++frameIndex )
        {
            pRider->addSurfaceVelocity( float3{ kSurfaceSpeed, 0.0f, 0.0f } );
            manager.update( GameSeconds{ frame } );
        }
        arrCarried[index] = pRider->getSimulatedPosition()._x;
    }
    SW_EXPECT_NEAR( kSurfaceSpeed, arrCarried[0], 0.1f );
    SW_EXPECT_NEAR( arrCarried[0], arrCarried[1], 0.1f );
}

/**
 * @brief [CharacterCommandStoreTest] 프레임 시작의 입력 옮기기를 워커로 나눠도 캐릭터마다 걸음이 몇만 세운 세계와 비트까지 같다
 * @details 수백이면 `byCost` 가 워커로 나누고 여덟이면 부른 스레드가 다 돈다. 서로 10 m 떨어져 닿지 않는다. 중간의 순간이동 · 줄인 키 · 다시 짓기 · 멈춤은 게임 스레드에 남는 길이다.
 */
SW_TEST_CASE( CharacterCommandStoreTest, ParallelFrameBeginMatchesSerial )
{
    constexpr uint32 kCrowdCount    = 256;
    const uint32     arrPicked[]    = { 0u, 10u, 20u, 30u, 40u, 105u, 200u, 255u };
    const auto       getStart       = []( uint32 index )
    { return float3{ 10.0f * static_cast<float32>( index % 16 ), 50.0f, 10.0f * static_cast<float32>( index / 16 ) }; };
    GameObjectManager                     crowd;
    GameObjectManager                     few;
    vector<CharacterControllerComponent*> listCrowd;
    vector<CharacterControllerComponent*> listFew;
    for ( uint32 index = 0; index < kCrowdCount; ++index )
    {
        listCrowd.push_back( addCommandStoreCharacter( crowd, "Walker", getStart( index ) ) );
        SW_REQUIRE_NOT_NULL( listCrowd.back() );
    }
    for ( const uint32 index : arrPicked )
    {
        listFew.push_back( addCommandStoreCharacter( few, "Walker", getStart( index ) ) );
        SW_REQUIRE_NOT_NULL( listFew.back() );
    }
    crowd.beginPlay();
    few.beginPlay();

    Subscription crowdSuspension;
    Subscription fewSuspension;
    // 입력은 캐릭터 번호만의 함수라 두 세계의 같은 번호가 같은 것을 받는다.
    const auto drive = [&getStart]( CharacterControllerComponent& character, uint32 index, uint32 frame, Subscription& outSuspension )
    {
        character.setMoveVelocity( float3{ 0.2f * static_cast<float32>( index % 7 ), 0.0f, -0.2f * static_cast<float32>( index % 5 ) } );
        if ( index % 2 == 0 )
            character.addSurfaceVelocity( float3{ 0.3f, 0.0f, 0.0f } );
        if ( index % 20 == 0 )
            character.applyClimbVelocity( float3{ 0.0f, 1.0f, 0.0f } );
        if ( frame == 5 && index == 10 )
            character.setWorldPosition( getStart( index ) + float3{ 0.0f, 5.0f, 0.0f } );
        if ( frame == 6 && index == 20 )
            character.setHeightOffset( CharacterHeightSource::Sink, -0.4f );
        if ( frame == 7 && index == 30 )
            character.setRadius( 0.4f );
        if ( frame == 5 && index == 40 )
            outSuspension = character.suspend();
        if ( frame == 10 && index == 40 )
            outSuspension.reset();
    };
    for ( uint32 frame = 0; frame < 20; ++frame )
    {
        for ( uint32 index = 0; index < kCrowdCount; ++index )
        {
            drive( *listCrowd[index], index, frame, crowdSuspension );
        }
        for ( size_t picked = 0; picked < listFew.size(); ++picked )
        {
            drive( *listFew[picked], arrPicked[picked], frame, fewSuspension );
        }
        crowd.update( GameSeconds{ kCommandStoreFrame } );
        few.update( GameSeconds{ kCommandStoreFrame } );
        for ( size_t picked = 0; picked < listFew.size(); ++picked )
        {
            const float3 expected = listFew[picked]->getSimulatedPosition();
            const float3 actual   = listCrowd[arrPicked[picked]]->getSimulatedPosition();
            SW_EXPECT_EQUAL( expected._x, actual._x );
            SW_EXPECT_EQUAL( expected._y, actual._y );
            SW_EXPECT_EQUAL( expected._z, actual._z );
        }
    }
    SW_EXPECT_TRUE( listFew[1]->getSimulatedPosition()._y > 53.0f ); // 순간이동이 들었다(번호 10)
}

/**
 * @brief [CharacterCommandStoreTest] 중요도 주기가 4 인 캐릭터는 네 스텝에 한 번 네 스텝치를 가고, 걷기 · 루트 모션으로 간 거리는 매 스텝 걷는 것과 같으며 그림은 프레임마다 고르게 간다. 켜지 않은 캐릭터는 단계가 낮아도 매 스텝 간다
 * @details 변이: 이동 시간을 한 스텝으로 두면 거리가 넷에 하나로 줄고, 쉬는 스텝에 그림의 두 자리를 밀면 한 번에 뛰었다가 선다. 루트 모션을 프레임 첫 스텝에만 꺼내거나 두 번 쓰면 x 가 어긋난다.
 */
SW_TEST_CASE( CharacterCommandStoreTest, SignificanceMoveCoversSkippedSteps )
{
    constexpr float32             kWalkSpeed  = 2.0f;
    constexpr uint32              kFrameCount = 40;
    GameObjectManager             manager;
    SignificanceSubsystem::Policy policy;
    policy._tag = hashed_string( "crowd" );
    policy._table._listTier.push_back( SignificanceTier{} );
    policy._table._listTier.push_back( SignificanceTier{} );
    policy._table._listTier[0]._maxDistance = 10.0f;
    policy._table._listTier[1]._framePeriod = 4;
    const Subscription subscription         = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( policy );
    GameObject* const  pSource              = manager.createGameObject( hashed_string( "Source" ) );
    SW_REQUIRE_NOT_NULL( pSource->addComponent<SceneComponent>() );
    SW_REQUIRE_NOT_NULL( pSource->addComponent<SignificanceSourceComponent>() );
    CharacterControllerComponent* const pEveryStep = addCommandStoreCharacter( manager, "EveryStep", float3{ 50.0f, 50.0f, 0.0f } );
    CharacterControllerComponent* const pSparse    = addCommandStoreCharacter( manager, "Sparse", float3{ 80.0f, 50.0f, 0.0f } );
    test::ReflectedFieldRead::write( *pSparse, "_bSignificanceMove", true );
    for ( CharacterControllerComponent* const pCharacter : { pEveryStep, pSparse } )
    {
        pCharacter->getOwner().addComponent<SignificanceComponent>()->setTag( policy._tag );
        pCharacter->setMoveVelocity( float3{ 0.0f, 0.0f, kWalkSpeed } );
    }
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 12; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } ); // 캐릭터를 짓고 주기 4 의 첫 구간을 지난다
    }
    SW_REQUIRE_EQUAL( 4u, SignificanceComponent::findFramePeriod( pSparse->getOwner() ) );

    uint32       arrMoveCount[2]{};
    const float3 arrStart[2] = { pEveryStep->getSimulatedPosition(), pSparse->getSimulatedPosition() };
    for ( uint32 frame = 0; frame < kFrameCount; ++frame )
    {
        const float3 arrBefore[2] = { pEveryStep->getSimulatedPosition(), pSparse->getSimulatedPosition() };
        const float3 drawnBefore  = pSparse->getWorldPosition();
        pEveryStep->addRootMotionDisplacement( float3{ 0.05f, 0.0f, 0.0f } );
        pSparse->addRootMotionDisplacement( float3{ 0.05f, 0.0f, 0.0f } );
        manager.update( GameSeconds{ kCommandStoreFrame } );
        arrMoveCount[0] += pEveryStep->getSimulatedPosition() == arrBefore[0] ? 0u : 1u;
        arrMoveCount[1] += pSparse->getSimulatedPosition() == arrBefore[1] ? 0u : 1u;
        SW_EXPECT_NEAR( kWalkSpeed * kCommandStoreFrame, pSparse->getWorldPosition()._z - drawnBefore._z, 2.0e-3f );
    }
    SW_EXPECT_TRUE( arrMoveCount[0] >= kFrameCount - 1 );
    SW_EXPECT_TRUE( kFrameCount / 4 - 1 <= arrMoveCount[1] && arrMoveCount[1] <= kFrameCount / 4 + 1 );

    for ( uint32 frame = 0; frame < 8; ++frame )
    {
        manager.update( GameSeconds{ kCommandStoreFrame } ); // 쌓인 루트 모션을 다 쓴다
    }
    const float3 everyStep = pEveryStep->getSimulatedPosition() - arrStart[0];
    const float3 sparse    = pSparse->getSimulatedPosition() - arrStart[1];
    SW_EXPECT_NEAR( 0.05f * static_cast<float32>( kFrameCount ), everyStep._x, 1.0e-2f );
    SW_EXPECT_NEAR( everyStep._x, sparse._x, 1.0e-2f );
    SW_EXPECT_NEAR( everyStep._z, sparse._z, 4.0f * kWalkSpeed * kCommandStoreFrame + 1.0e-2f ); // 구간 하나 안에서만 다르다
    SW_EXPECT_NEAR( kWalkSpeed, pSparse->getVelocity()._z, 1.0e-2f );                            // 속도는 간 거리 ÷ 간 시간이다
}

/**
 * @brief [CharacterCommandStoreTest] 이동 구간이 한 스텝이면 그림의 비는 스텝 비 그대로이고, 여러 스텝이면 구간 끝과 다음 구간 처음이 이어진다. 주기가 바뀐 첫 구간은 위상만큼 갈린다
 */
SW_TEST_CASE( CharacterCommandStoreTest, MoveSpanDrawsContinuously )
{
    CharacterMoveSpan everyStep;
    for ( uint32 step = 0; step < 3; ++step )
    {
        SW_EXPECT_FALSE( everyStep.advance() );
        everyStep.begin( 1, 7 );
        SW_EXPECT_EQUAL( 0.3f, everyStep.computeDrawnAlpha( false, 0.3f ) );
        SW_EXPECT_EQUAL( 0.3f, everyStep.computeDrawnAlpha( true, 0.3f ) );
        SW_EXPECT_TRUE( everyStep.isDrawnInOlderSpan( true ) );
    }

    CharacterMoveSpan sparse;
    SW_EXPECT_FALSE( sparse.advance() );
    sparse.begin( 4, 6 ); // 1 + 6 % 4
    SW_EXPECT_EQUAL( 3u, sparse._stepCount );
    SW_EXPECT_TRUE( sparse.advance() );
    SW_EXPECT_TRUE( sparse.advance() );
    SW_EXPECT_NEAR( 1.0f, sparse.computeDrawnAlpha( false, 1.0f ), 1.0e-6f );
    SW_EXPECT_FALSE( sparse.advance() );
    sparse.begin( 4, 6 );
    SW_EXPECT_EQUAL( 4u, sparse._stepCount );
    SW_EXPECT_EQUAL( 0.0f, sparse.computeDrawnAlpha( false, 0.0f ) );
    // 한 스텝 늦은 그림은 앞 구간(세 스텝)의 마지막 스텝을 지나 새 구간의 처음으로 간다.
    SW_EXPECT_TRUE( sparse.isDrawnInOlderSpan( true ) );
    SW_EXPECT_NEAR( 1.0f, sparse.computeDrawnAlpha( true, 1.0f ), 1.0e-6f );
    SW_EXPECT_TRUE( sparse.advance() );
    SW_EXPECT_FALSE( sparse.isDrawnInOlderSpan( true ) );
    SW_EXPECT_EQUAL( 0.0f, sparse.computeDrawnAlpha( true, 0.0f ) );
}

SW_TEST_FILE_END()
