// ConveyorTest — 벨트 위 동적 강체는 접촉 면 속도로 실려 간다(3D Jolt · 2D Box2D), 디바이스 없음(nogpu).
// 벨트 · 감지 트리거 구성은 프리팹(`gimmicks/movement/conveyor*.prefab.xml`)과 같다.
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"
#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

SW_TEST_FILE_BEGIN( TestConveyor )

using namespace sw;

namespace
{
    struct TestConveyorInternal
    {
        static constexpr float32 kFrame    = 1.0f / 60.0f;
        static constexpr float32 kSpeed    = 2.0f;
        static constexpr float32 kBeltTop  = 0.3f;
        static constexpr float32 kBoxHalf  = 0.25f;
        static constexpr float32 kRestingY = kBeltTop + kBoxHalf + 0.01f;

        static void run( GameObjectManager& manager, uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                manager.update( GameSeconds{ kFrame } );
            }
        }

        /** @brief 정적 2D 상자(반 크기 @p halfExtents)를 답니다. */
        static RigidBody2DComponent* addStatic2D( GameObject& object, const float3& position, const float2& halfExtents, bool bTrigger )
        {
            RigidBody2DComponent* pBody = test::PhysicsTestBodies::addBox2D( object, position, 0.5f, PhysicsBodyType::Static, bTrigger );
            if ( pBody == nullptr )
                return nullptr;
            PhysicsShapeDesc2D box;
            box._type        = PhysicsShapeType2D::Box;
            box._halfExtents = halfExtents;
            pBody->setShape( box );
            return pBody;
        }

        static RigidBodyComponent* addStatic3D( GameObject& object, const float3& position, const float3& halfExtents, bool bTrigger )
        {
            RigidBodyComponent* pBody = test::PhysicsTestBodies::addBox( object, position, halfExtents, PhysicsBodyType::Static );
            if ( pBody != nullptr )
                pBody->setTrigger( bTrigger );
            return pBody;
        }

        static void setVelocity( Component& conveyor, const float3& velocity )
        {
            const PropertyInfo* pVelocity = conveyor.getTypeInfo()->findProperty( hashed_string( "_velocity" ) );
            SW_REQUIRE_NOT_NULL( pVelocity );
            pVelocity->setValue<float3>( &conveyor, velocity );
        }

        /** @brief 원점에 반 길이 @p halfLength 벨트(@p bSolid 면 막는 바디), 그 위의 감지 트리거, 컨베이어를 만듭니다. */
        static Component* addConveyor( GameObjectManager& manager, bool b2D, float32 halfLength, bool bSolid )
        {
            GameObject* pBelt = manager.createGameObject( hashed_string( "Belt" ) );
            if ( bSolid && b2D )
                (void)addStatic2D( *pBelt, float3{}, float2{ halfLength, kBeltTop }, false );
            else if ( bSolid )
                (void)addStatic3D( *pBelt, float3{}, float3{ halfLength, kBeltTop, 1.0f }, false );
            if ( b2D )
                (void)addStatic2D( *pBelt, float3{ 0.0f, 0.8f, 0.0f }, float2{ halfLength, 0.5f }, true );
            else
                (void)addStatic3D( *pBelt, float3{ 0.0f, 0.8f, 0.0f }, float3{ halfLength, 0.5f, 1.0f }, true );
            (void)pBelt->addComponent<GimmickTriggerComponent>();
            Component* pConveyor = manager.addComponentByName( pBelt, hashed_string( "ConveyorComponent" ) );
            if ( pConveyor != nullptr )
                setVelocity( *pConveyor, float3{ kSpeed, 0.0f, 0.0f } );
            return pConveyor;
        }
    };

    /** @brief 차원마다 다른 상자 만들기 · 속도 읽기입니다. */
    struct ConveyorBox3D
    {
        using Body                  = RigidBodyComponent;
        static constexpr bool k2D   = false;
        static Body*          add( GameObjectManager& manager, float32 x )
        {
            constexpr float32 kHalf = TestConveyorInternal::kBoxHalf;
            return test::PhysicsTestBodies::addBox( manager, "Crate", float3{ x, TestConveyorInternal::kRestingY, 0.0f }, float3{ kHalf, kHalf, kHalf }, PhysicsBodyType::Dynamic );
        }
        static void addWall( GameObjectManager& manager )
        {
            GameObject* pWall = manager.createGameObject( hashed_string( "Wall" ) );
            (void)TestConveyorInternal::addStatic3D( *pWall, float3{ 0.0f, 1.3f, 0.0f }, float3{ 0.25f, 1.0f, 1.0f }, false );
        }
    };

    struct ConveyorBox2D
    {
        using Body                = RigidBody2DComponent;
        static constexpr bool k2D = true;
        static Body*          add( GameObjectManager& manager, float32 x )
        {
            GameObject* pCrate = manager.createGameObject( hashed_string( "Crate" ) );
            Body*       pBody  = test::PhysicsTestBodies::addBox2D( *pCrate, float3{ x, TestConveyorInternal::kRestingY, 0.0f }, TestConveyorInternal::kBoxHalf,
                                                                    PhysicsBodyType::Dynamic, false );
            if ( pBody != nullptr )
                pBody->setGravityFactor( 1.0f ); // 무게가 없으면 마찰이 없어 벨트가 옮기지 못한다
            return pBody;
        }
        static void addWall( GameObjectManager& manager )
        {
            GameObject* pWall = manager.createGameObject( hashed_string( "Wall" ) );
            (void)TestConveyorInternal::addStatic2D( *pWall, float3{ 0.0f, 1.3f, 0.0f }, float2{ 0.25f, 1.0f }, false );
        }
    };

    template <typename TBox>
    void expectCarried()
    {
        GameObjectManager manager;
        SW_REQUIRE_NOT_NULL( TestConveyorInternal::addConveyor( manager, TBox::k2D, 5.0f, true ) );
        typename TBox::Body* pBody = TBox::add( manager, -3.0f );
        SW_REQUIRE_NOT_NULL( pBody );
        manager.beginPlay();
        TestConveyorInternal::run( manager, 90 );

        SW_EXPECT_NEAR( TestConveyorInternal::kSpeed, pBody->getLinearVelocity()._x, 0.2f );
        SW_EXPECT_TRUE( pBody->getWorldPosition()._x > -1.0f );
        SW_EXPECT_NEAR( TestConveyorInternal::kBeltTop + TestConveyorInternal::kBoxHalf, pBody->getWorldPosition()._y, 0.05f );
    }

    template <typename TBox>
    void expectStoppedByWall()
    {
        GameObjectManager manager;
        SW_REQUIRE_NOT_NULL( TestConveyorInternal::addConveyor( manager, TBox::k2D, 5.0f, true ) );
        TBox::addWall( manager );
        typename TBox::Body* pBody = TBox::add( manager, -2.0f );
        SW_REQUIRE_NOT_NULL( pBody );
        manager.beginPlay();
        TestConveyorInternal::run( manager, 180 ); // 막는 것이 없으면 벽을 한참 지난다

        SW_EXPECT_NEAR( -0.5f, pBody->getWorldPosition()._x, 0.05f );
    }

    template <typename TBox>
    void expectLeavesWithVelocity()
    {
        GameObjectManager manager;
        SW_REQUIRE_NOT_NULL( TestConveyorInternal::addConveyor( manager, TBox::k2D, 2.0f, true ) );
        typename TBox::Body* pBody = TBox::add( manager, 0.0f );
        SW_REQUIRE_NOT_NULL( pBody );
        manager.beginPlay();
        for ( uint32 frame = 0; frame < 240 && pBody->getWorldPosition()._x <= 2.4f; ++frame )
        {
            TestConveyorInternal::run( manager, 1 );
        }

        SW_REQUIRE_TRUE( pBody->getWorldPosition()._x > 2.4f );
        const float32 leftX = pBody->getWorldPosition()._x;
        TestConveyorInternal::run( manager, 6 );
        SW_EXPECT_TRUE( pBody->getLinearVelocity()._x > 1.5f );
        SW_EXPECT_TRUE( pBody->getWorldPosition()._x > leftX + 0.1f );
    }

    template <typename TBox>
    void expectSleepingBoxMovesAgain()
    {
        GameObjectManager manager;
        Component*        pConveyor = TestConveyorInternal::addConveyor( manager, TBox::k2D, 5.0f, true );
        SW_REQUIRE_NOT_NULL( pConveyor );
        TestConveyorInternal::setVelocity( *pConveyor, float3{} );
        typename TBox::Body* pBody = TBox::add( manager, -2.0f );
        SW_REQUIRE_NOT_NULL( pBody );
        manager.beginPlay();
        TestConveyorInternal::run( manager, 180 );
        SW_REQUIRE_TRUE( pBody->isSleeping() );

        TestConveyorInternal::setVelocity( *pConveyor, float3{ TestConveyorInternal::kSpeed, 0.0f, 0.0f } );
        TestConveyorInternal::run( manager, 60 );
        SW_EXPECT_TRUE( pBody->getWorldPosition()._x > -1.0f );
    }
} // namespace

/** @brief [ConveyorTest] 3D 동적 상자는 벨트 속도로 실려 간다 */
SW_TEST_CASE( ConveyorTest, CarriesDynamicBox3D )
{
    expectCarried<ConveyorBox3D>();
}

/** @brief [ConveyorTest] 2D 동적 상자는 벨트 속도로 실려 간다 */
SW_TEST_CASE( ConveyorTest, CarriesDynamicBox2D )
{
    expectCarried<ConveyorBox2D>();
}

/** @brief [ConveyorTest] 3D 상자는 벽을 뚫지 않고 멈춘다 */
SW_TEST_CASE( ConveyorTest, WallStopsBox3D )
{
    expectStoppedByWall<ConveyorBox3D>();
}

/** @brief [ConveyorTest] 2D 상자는 벽을 뚫지 않고 멈춘다 */
SW_TEST_CASE( ConveyorTest, WallStopsBox2D )
{
    expectStoppedByWall<ConveyorBox2D>();
}

/** @brief [ConveyorTest] 3D 상자는 벨트를 벗어나도 속도를 지닌다 */
SW_TEST_CASE( ConveyorTest, BoxKeepsVelocityOffBelt3D )
{
    expectLeavesWithVelocity<ConveyorBox3D>();
}

/** @brief [ConveyorTest] 2D 상자는 벨트를 벗어나도 속도를 지닌다 */
SW_TEST_CASE( ConveyorTest, BoxKeepsVelocityOffBelt2D )
{
    expectLeavesWithVelocity<ConveyorBox2D>();
}

/** @brief [ConveyorTest] 멈춘 벨트에서 잠든 3D 상자는 벨트가 돌면 다시 움직인다 */
SW_TEST_CASE( ConveyorTest, SleepingBoxMovesAgain3D )
{
    expectSleepingBoxMovesAgain<ConveyorBox3D>();
}

/** @brief [ConveyorTest] 멈춘 벨트에서 잠든 2D 상자는 벨트가 돌면 다시 움직인다 */
SW_TEST_CASE( ConveyorTest, SleepingBoxMovesAgain2D )
{
    expectSleepingBoxMovesAgain<ConveyorBox2D>();
}

/** @brief [ConveyorTest] 막는 벨트가 없는 흐름(트리거만)은 떠 있는 동적 상자의 흐름 방향 속도를 맞춘다 */
SW_TEST_CASE( ConveyorTest, TriggerOnlyFlowDrivesFloatingBox )
{
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( TestConveyorInternal::addConveyor( manager, true, 5.0f, false ) );
    GameObject*           pCrate = manager.createGameObject( hashed_string( "Crate" ) );
    RigidBody2DComponent* pBody  = test::PhysicsTestBodies::addBox2D( *pCrate, float3{ -2.0f, 0.8f, 0.0f }, TestConveyorInternal::kBoxHalf, PhysicsBodyType::Dynamic, false );
    SW_REQUIRE_NOT_NULL( pBody );
    manager.beginPlay();
    TestConveyorInternal::run( manager, 30 );

    SW_EXPECT_NEAR( TestConveyorInternal::kSpeed, pBody->getLinearVelocity()._x, 1e-3f );
    SW_EXPECT_NEAR( 0.0f, pBody->getLinearVelocity()._y, 1e-3f );
}

/** @brief [ConveyorTest] 벨트 그림 거리는 실제 속도로 흐르고, 벨트가 서면 멈추고, 거꾸로 돌면 뒤로 감긴다(메시 X 배율이 한 바퀴) */
SW_TEST_CASE( ConveyorTest, BeltTravelFollowsVelocity )
{
    GameObjectManager manager;
    Component*        pConveyor = TestConveyorInternal::addConveyor( manager, false, 5.0f, true );
    SW_REQUIRE_NOT_NULL( pConveyor );
    MeshComponent* pMesh = pConveyor->getOwner().addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setLocalScale( float3{ 10.0f, 1.0f, 1.0f } );
    const float32* pTravel = pConveyor->getTypeInfo()->requireCodeProperty( hashed_string( "_beltTravel" ) ).getValuePointer<float32>( static_cast<void*>( pConveyor ) );
    manager.beginPlay();
    TestConveyorInternal::run( manager, 60 ); // 2 m/s 로 1 초
    SW_EXPECT_NEAR( 2.0f, *pTravel, 0.05f );

    TestConveyorInternal::setVelocity( *pConveyor, float3{} );
    TestConveyorInternal::run( manager, 30 );
    SW_EXPECT_NEAR( 2.0f, *pTravel, 0.05f );

    TestConveyorInternal::setVelocity( *pConveyor, float3{ -3.0f, 0.0f, 0.0f } );
    TestConveyorInternal::run( manager, 60 ); // 2 - 3 = -1 → 10 m 로 감아 9
    SW_EXPECT_NEAR( 9.0f, *pTravel, 0.1f );
}

namespace
{
    /** @brief +Z 로 도는 긴 벨트 위의 바퀴 차(동적 차체)입니다. 차의 앞이 벨트 방향이라 바퀴가 구를 수 있는 쪽이다. */
    struct ConveyorCar
    {
        static WheeledVehicleComponent* add( GameObjectManager& manager )
        {
            GameObject* pBelt = manager.createGameObject( hashed_string( "Belt" ) );
            (void)TestConveyorInternal::addStatic3D( *pBelt, float3{}, float3{ 2.0f, TestConveyorInternal::kBeltTop, 40.0f }, false );
            (void)TestConveyorInternal::addStatic3D( *pBelt, float3{ 0.0f, 1.5f, 0.0f }, float3{ 2.0f, 1.2f, 40.0f }, true );
            (void)pBelt->addComponent<GimmickTriggerComponent>();
            Component* pConveyor = manager.addComponentByName( pBelt, hashed_string( "ConveyorComponent" ) );
            if ( pConveyor == nullptr )
                return nullptr;
            TestConveyorInternal::setVelocity( *pConveyor, float3{ 0.0f, 0.0f, TestConveyorInternal::kSpeed } );

            GameObject* pCar = manager.createGameObject( hashed_string( "Car" ) );
            (void)test::PhysicsTestBodies::addBox( *pCar, float3{ 0.0f, 1.25f, -20.0f }, float3{ 0.9f, 0.3f, 2.0f }, PhysicsBodyType::Dynamic );
            return pCar->addComponent<WheeledVehicleComponent>();
        }
    };
} // namespace

/** @brief [ConveyorTest] 운전자가 없는 바퀴 차는 벨트 속도로 실려 간다(바퀴 판정은 접촉 면 속도를 보지 않는다) */
SW_TEST_CASE( ConveyorTest, CarriesParkedWheeledVehicle )
{
    GameObjectManager        manager;
    WheeledVehicleComponent* pCar = ConveyorCar::add( manager );
    SW_REQUIRE_NOT_NULL( pCar );
    manager.beginPlay();
    TestConveyorInternal::run( manager, 240 );

    SW_EXPECT_NEAR( TestConveyorInternal::kSpeed, pCar->getVehicleState()._forwardSpeed, 0.2f );
}

/** @brief [ConveyorTest] 벨트 위의 차는 벨트를 거슬러 운전할 수 있다 */
SW_TEST_CASE( ConveyorTest, WheeledVehicleDrivesAgainstBelt )
{
    GameObjectManager        manager;
    WheeledVehicleComponent* pCar = ConveyorCar::add( manager );
    SW_REQUIRE_NOT_NULL( pCar );
    manager.beginPlay();
    TestConveyorInternal::run( manager, 120 );
    VehicleDriverInput input{};
    input._forward = -1.0f;
    pCar->setDriverInput( input );
    TestConveyorInternal::run( manager, 180 );

    SW_EXPECT_TRUE( pCar->getVehicleState()._forwardSpeed < TestConveyorInternal::kSpeed - 1.0f );
}

SW_TEST_FILE_END()
