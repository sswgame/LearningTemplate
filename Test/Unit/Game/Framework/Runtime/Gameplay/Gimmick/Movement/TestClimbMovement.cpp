// ClimbMovementTest — 캐릭터 이동기가 오르기 구역에서 매달리고 · 올라 발판에 서고 · 놓지 않으면 머문다. 실제 3D 물리(Jolt) 위, 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovement2DComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Character/Movement/ClimbZoneComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestClimbMovement )

using namespace sw;

namespace
{
    /** @struct GimmickTriggerComponentTestAccess @brief `GimmickTriggerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GimmickTriggerComponentTestAccess
    {
        static constexpr const utf8* kAddOccupant = "addOccupant";
        static constexpr const utf8* kRemoveOccupant = "removeOccupant";

        static void addOccupant( GimmickTriggerComponent& self, const GameObject& object ) { test::ReflectedMethod<void( const GameObject& )>::call( self, kAddOccupant, object ); }
        static void removeOccupant( GimmickTriggerComponent& self, GameObjectHandle handle ) { test::ReflectedMethod<void( GameObjectHandle )>::call( self, kRemoveOccupant, handle ); }
    };

    /** @brief 윗면 y 0 인 바닥, 높이 3 m 발판(앞면 z 0.25), 그 앞의 사다리 구역(z -0.25 ~ 0.25, y 0 ~ 3.2)과 그 앞에 선 폰 하나입니다. */
    struct TestClimbMovementWorld
    {
        static constexpr float32 kFrame        = 1.0f / 60.0f;
        static constexpr float32 kPlatformTop  = 3.0f;
        static constexpr float32 kPlatformFace = 0.25f;

        GameObjectManager               _manager{};
        CharacterControllerComponent*   _pController{ nullptr };
        CharacterMovementComponent*     _pMovement{ nullptr };
        PawnComponent*                  _pPawn{ nullptr };
        IntentTrackControllerComponent* _pTrack{ nullptr };

        RigidBodyComponent* addBox( const utf8* pName, const float3& position, const float3& halfExtents, bool bTrigger )
        {
            RigidBodyComponent* pBody = test::PhysicsTestBodies::addBox( _manager, pName, position, halfExtents, PhysicsBodyType::Static );
            if ( bTrigger )
            {
                pBody->setTrigger( true );
                pBody->setLayer( hashed_string( "Trigger" ) );
            }
            return pBody;
        }

        void populate()
        {
            (void)addBox( "Floor", float3{ 0.0f, -0.5f, 0.0f }, float3{ 20.0f, 0.5f, 20.0f }, false );
            (void)addBox( "Platform", float3{ 0.0f, 0.5f * kPlatformTop, kPlatformFace + 4.0f }, float3{ 4.0f, 0.5f * kPlatformTop, 4.0f }, false );
            GameObject& owner = addBox( "Ladder", float3{ 0.0f, 1.6f, 0.0f }, float3{ 0.5f, 1.6f, 0.25f }, true )->getOwner();
            (void)owner.addComponent<GimmickTriggerComponent>();
            (void)owner.addComponent<ClimbZoneComponent>();
            GameObject* pWalker = _manager.createGameObject( hashed_string( "Climber" ) );
            _pController        = pWalker->addComponent<CharacterControllerComponent>();
            _pController->setLocalPosition( float3{ 0.0f, 0.05f, -1.0f } );
            _pPawn = pWalker->addComponent<PawnComponent>();
            _pPawn->setAutoPossess( PawnAutoPossess::None );
            _pMovement = pWalker->addComponent<CharacterMovementComponent>();
            _pTrack    = _manager.createGameObject( hashed_string( "Track" ) )->addComponent<IntentTrackControllerComponent>();
            _manager.beginPlay();
            _manager.update( GameSeconds{ kFrame } ); // 첫 물리 프레임이 캐릭터 · 바디를 짓는다
        }

        /** @brief 의도 (@p moveForward, @p moveUp)를 @p frameCount 프레임 동안 냅니다(조종 요 0 — 앞은 +Z). */
        void drive( float32 moveForward, float32 moveUp, uint32 frameCount )
        {
            ControlIntent intent;
            intent._move   = float2{ 0.0f, moveForward };
            intent._moveUp = moveUp;
            _pTrack->play( *_pPawn, vector<ControlIntent>( frameCount, intent ), false );
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kFrame } );
            }
        }
    };

    /** @brief 윗면 y 0 인 2D 바닥과 그 위 사다리 구역(x -0.5 ~ 0.5, y 0 ~ 5), 그 안에 선 2D 폰 하나입니다. */
    struct TestClimbMovement2DWorld
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;

        GameObjectManager               _manager{};
        CharacterController2DComponent* _pController{ nullptr };
        CharacterMovement2DComponent*   _pMovement{ nullptr };
        PawnComponent*                  _pPawn{ nullptr };
        IntentTrackControllerComponent* _pTrack{ nullptr };

        GameObject* addBox( const utf8* pName, const float3& position, const float2& halfExtents, bool bTrigger )
        {
            GameObject*           pObject = _manager.createGameObject( hashed_string( pName ) );
            RigidBody2DComponent* pBody   = pObject->addComponent<RigidBody2DComponent>();
            PhysicsShapeDesc2D    box;
            box._type        = PhysicsShapeType2D::Box;
            box._halfExtents = halfExtents;
            pBody->setShape( box );
            pBody->setBodyType( PhysicsBodyType::Static );
            pBody->setLocalPosition( position );
            if ( bTrigger )
            {
                pBody->setTrigger( true );
                pBody->setLayer( hashed_string( "Trigger" ) );
            }
            return pObject;
        }

        void populate()
        {
            (void)addBox( "Floor2D", float3{ 0.0f, -0.5f, 0.0f }, float2{ 20.0f, 0.5f }, false );
            GameObject* pLadder = addBox( "Ladder2D", float3{ 0.0f, 2.5f, 0.0f }, float2{ 0.5f, 2.5f }, true );
            (void)pLadder->addComponent<GimmickTriggerComponent>();
            (void)pLadder->addComponent<ClimbZoneComponent>();
            GameObject* pHero = _manager.createGameObject( hashed_string( "Hero2D" ) );
            _pController      = pHero->addComponent<CharacterController2DComponent>();
            _pController->setLocalPosition( float3{ 0.0f, 0.05f, 0.0f } );
            _pPawn = pHero->addComponent<PawnComponent>();
            _pPawn->setAutoPossess( PawnAutoPossess::None );
            _pMovement = pHero->addComponent<CharacterMovement2DComponent>();
            _pTrack    = _manager.createGameObject( hashed_string( "Track2D" ) )->addComponent<IntentTrackControllerComponent>();
            _manager.beginPlay();
            drive( float2{}, 10 ); // 바디 · 속 바디가 서고 사다리 트리거가 겹침을 안다
        }

        /** @brief 의도의 이동 @p move 를 @p frameCount 프레임 동안 냅니다. */
        void drive( const float2& move, uint32 frameCount )
        {
            ControlIntent intent;
            intent._move = move;
            _pTrack->play( *_pPawn, vector<ControlIntent>( frameCount, intent ), false );
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kFrame } );
            }
        }
    };
} // namespace

/** @brief [ClimbMovementTest] 사다리 쪽으로 계속 밀면 올라가 발판 위에 선다 — 이동 방식은 오르는 동안 Climbing, 선 뒤 Walking 이다 */
SW_TEST_CASE( ClimbMovementTest, PushingIntoALadderClimbsOntoThePlatform )
{
    TestClimbMovementWorld world;
    world.populate();
    world.drive( 1.0f, 0.0f, 45 ); // 0.75 초 — 구역에 들어 오르는 중이다
    SW_EXPECT_TRUE( world._pMovement->isClimbing() );
    SW_EXPECT_TRUE( world._pController->getMovementMode() == CharacterMovementMode::Climbing );
    SW_EXPECT_TRUE( world._pController->getSimulatedPosition()._y > 0.3f );

    world.drive( 1.0f, 0.0f, 75 );
    const float3 position = world._pController->getSimulatedPosition();
    SW_EXPECT_NEAR( TestClimbMovementWorld::kPlatformTop, position._y, 0.1f );
    SW_EXPECT_TRUE( position._z > TestClimbMovementWorld::kPlatformFace );
    SW_EXPECT_FALSE( world._pMovement->isClimbing() );
    SW_EXPECT_TRUE( world._pController->getMovementMode() == CharacterMovementMode::Walking );
}

/** @brief [ClimbMovementTest] 매달린 채 의도를 놓으면 떨어지지 않고 머물고, 아래를 누르면 내려와 땅에 선다 */
SW_TEST_CASE( ClimbMovementTest, ReleasedIntentHoldsAndDownClimbsBack )
{
    TestClimbMovementWorld world;
    world.populate();
    world.drive( 1.0f, 0.0f, 60 );
    SW_REQUIRE_TRUE( world._pMovement->isClimbing() );

    world.drive( 0.0f, 0.0f, 2 ); // 오르던 마지막 스텝을 넘긴다
    const float32 held = world._pController->getSimulatedPosition()._y;
    world.drive( 0.0f, 0.0f, 60 );
    SW_EXPECT_TRUE( world._pMovement->isClimbing() );
    SW_EXPECT_NEAR( held, world._pController->getSimulatedPosition()._y, 1.0e-3f );

    world.drive( 0.0f, -1.0f, 120 );
    SW_EXPECT_FALSE( world._pMovement->isClimbing() );
    SW_EXPECT_TRUE( world._pController->isGrounded() );
    SW_EXPECT_NEAR( 0.0f, world._pController->getSimulatedPosition()._y, 0.1f );
}

/** @brief [ClimbMovementTest] 같은 의도 열은 같은 궤적을 낸다(비트 동일) — 매달림 상태가 의도 밖에서 오지 않는다 */
SW_TEST_CASE( ClimbMovementTest, SameIntentsGiveTheSamePath )
{
    TestClimbMovementWorld first;
    TestClimbMovementWorld second;
    first.populate();
    second.populate();
    for ( const float32 moveForward : { 1.0f, 0.0f, 1.0f, -1.0f } )
    {
        first.drive( moveForward, 0.25f, 30 );
        second.drive( moveForward, 0.25f, 30 );
        const float3 a = first._pController->getSimulatedPosition();
        const float3 b = second._pController->getSimulatedPosition();
        SW_EXPECT_EQUAL( a._x, b._x );
        SW_EXPECT_EQUAL( a._y, b._y );
        SW_EXPECT_EQUAL( a._z, b._z );
    }
}

/** @brief [ClimbMovementTest] 2D 캐릭터도 사다리에서 위를 누르면 오르고, 놓으면 머물고, 옆으로 벗어나면 떨어져 땅에 선다 */
SW_TEST_CASE( ClimbMovementTest, LadderIn2DHoldsAndReleasesSideways )
{
    TestClimbMovement2DWorld world;
    world.populate();
    SW_REQUIRE_TRUE( world._pController->isGrounded() );
    SW_EXPECT_FALSE( world._pMovement->isClimbing() ); // 겹친 것만으로는 매달리지 않는다

    world.drive( float2{ 0.0f, 1.0f }, 40 );
    SW_EXPECT_TRUE( world._pMovement->isClimbing() );
    SW_EXPECT_TRUE( world._pController->getMovementMode() == CharacterMovementMode::Climbing );
    SW_EXPECT_TRUE( world._pController->getSimulatedPosition()._y > 0.5f );

    world.drive( float2{}, 2 ); // 오르던 마지막 스텝을 넘긴다
    const float32 held = world._pController->getSimulatedPosition()._y;
    world.drive( float2{}, 60 );
    SW_EXPECT_TRUE( world._pMovement->isClimbing() );
    SW_EXPECT_NEAR( held, world._pController->getSimulatedPosition()._y, 1.0e-3f );

    world.drive( float2{ 1.0f, 0.0f }, 90 );
    SW_EXPECT_FALSE( world._pMovement->isClimbing() );
    SW_EXPECT_TRUE( world._pController->isGrounded() );
    SW_EXPECT_TRUE( world._pController->getSimulatedPosition()._x > 0.8f );
}

/** @brief [ClimbMovementTest] 운동을 지우는 순간이동(리스폰)은 2D 이동기의 걷는 속도도 지운다 — 남기면 다음 틱에 옛 속도로 미끄러져 나간다(3D 이동기와 같다) */
SW_TEST_CASE( ClimbMovementTest, ResetTeleportClearsThe2DWalkSpeed )
{
    TestClimbMovement2DWorld world;
    world.populate();
    world.drive( float2{ 1.0f, 0.0f }, 30 );
    SW_REQUIRE_TRUE( world._pMovement->getVelocity() > 1.0f );

    world._pController->teleportTo( float3{ 10.0f, 0.05f, 0.0f }, TeleportType::ResetPhysics );
    world.drive( float2{}, 1 );
    SW_EXPECT_EQUAL( 0.0f, world._pMovement->getVelocity() );
}

/** @brief [ClimbMovementTest] 시작 전에 든 겹친 것도 구역이 찾고(겹침 색인을 시작이 채운다), 빼면 찾지 못한다 */
SW_TEST_CASE( ClimbMovementTest, FindClimbZoneFollowsOccupantListFromBeginPlay )
{
    GameObjectManager   manager;
    RigidBodyComponent* pSensor = test::PhysicsTestBodies::addBox( manager, "LadderIndex", float3{}, float3{ 0.5f, 1.6f, 0.25f }, PhysicsBodyType::Static );
    SW_REQUIRE_NOT_NULL( pSensor );
    pSensor->setTrigger( true ); // 구역은 시작할 때 감지 트리거를 요구한다(`OccupantIndex::requireOverlapSensor`)
    GameObject*              pLadder  = &pSensor->getOwner();
    GimmickTriggerComponent* pTrigger = pLadder->addComponent<GimmickTriggerComponent>();
    ClimbZoneComponent*      pZone    = pLadder->addComponent<ClimbZoneComponent>();
    GameObject*              pOccupant = manager.createGameObject( hashed_string( "OccupantIndexTest" ) );
    GimmickTriggerComponentTestAccess::addOccupant( *pTrigger, *pOccupant );
    manager.beginPlay();
    SW_EXPECT_TRUE( ClimbZoneComponent::findClimbZone( manager, pOccupant->getHandle() ) == pZone );

    GimmickTriggerComponentTestAccess::removeOccupant( *pTrigger, pOccupant->getHandle() );
    SW_EXPECT_TRUE( ClimbZoneComponent::findClimbZone( manager, pOccupant->getHandle() ) == nullptr );
}

SW_TEST_FILE_END()
