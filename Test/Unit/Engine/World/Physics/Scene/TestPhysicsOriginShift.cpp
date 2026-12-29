// PhysicsOriginShiftTest — 월드 원점 이동은 컴포넌트가 주인이 아닌 바디(래그돌 · 파편 자리)도 옮기고 속도를 지킨다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPhysicsOriginShift )

using namespace sw;

/** @brief [PhysicsOriginShiftTest] 물리 씬의 바디가 원점 이동만큼 함께 옮고 속도 · 잠듦은 그대로다 — 예전에는 컴포넌트가 순간이동시키는 바디만 옮았다 */
SW_TEST_CASE( PhysicsOriginShiftTest, BodiesWithoutComponentsMoveWithTheOrigin )
{
    Scene            scene{ "Shift" };
    IPhysicsScene3D* pScene = scene.getObjectManager()->getSubsystem<ScenePhysicsSubsystem>().getScene3D();
    SW_REQUIRE_NOT_NULL( pScene );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    PhysicsBodyDesc3D desc;
    desc._listShape.push_back( box );
    desc._position               = float3{ 10.0f, 5.0f, 3.0f };
    desc._type                   = PhysicsBodyType::Dynamic;
    const PhysicsBodyHandle body = pScene->createBody( desc );
    SW_REQUIRE_TRUE( body.isValid() );
    pScene->setLinearVelocity( body, float3{ 1.0f, 0.0f, 2.0f } );

    SW_REQUIRE_TRUE( scene.shiftWorldOrigin( double3{ 100.0, 0.0, 40.0 } ) );
    float3     position{};
    quaternion rotation{};
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( body, position, rotation ) );
    SW_EXPECT_NEAR( -90.0f, position._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, position._y, 1e-4f );
    SW_EXPECT_NEAR( -37.0f, position._z, 1e-4f );
    SW_EXPECT_NEAR( 2.0f, pScene->getLinearVelocity( body )._z, 1e-4f );
}

namespace
{
    /** @brief 날아가는 강체와 떨어지는 캐릭터를 프레임마다 스텝이 어긋나는 시간으로 돌린 끝 자리입니다. 중간에 원점을 옮길 수 있습니다. */
    struct PhysicsOriginShiftRun
    {
        float3 _body{};
        float3 _character{};

        explicit PhysicsOriginShiftRun( const double3& newOrigin )
        {
            constexpr float32             kOddFrame = 0.013f; // 고정 스텝(1/60 초)의 배수가 아니라 그린 자리가 두 스텝 사이다
            Scene                         scene{ "ShiftRun" };
            GameObjectManager&            manager    = *scene.getObjectManager();
            RigidBodyComponent*           pBody      = manager.createGameObject( hashed_string( "Ball" ) )->addComponent<RigidBodyComponent>();
            CharacterControllerComponent* pCharacter = manager.createGameObject( hashed_string( "Walker" ) )->addComponent<CharacterControllerComponent>();
            pBody->setWorldPosition( float3{ 0.0f, 500.0f, 0.0f } );
            pCharacter->setWorldPosition( float3{ 50.0f, 500.0f, 0.0f } );
            manager.beginPlay();
            manager.update( GameSeconds{ kOddFrame } );
            pBody->setLinearVelocity( float3{ 60.0f, 0.0f, 0.0f } );
            for ( int32 frame = 0; frame < 40; ++frame )
            {
                manager.update( GameSeconds{ kOddFrame } );
                if ( frame == 20 || frame == 25 )
                    SW_EXPECT_TRUE( scene.shiftWorldOrigin( frame == 20 ? newOrigin : double3{} ) );
            }
            _body      = pBody->getWorldPosition();
            _character = pCharacter->getWorldPosition();
            manager.endPlay();
        }
    };

    /** @brief `PhysicsOriginShiftRun` 의 2D 판입니다(2D 강체 · 2D 캐릭터, 깊이 Z 가 0 이 아니다). 원점을 옮긴 동안(되돌리기 전)의 깊이도 잰다. */
    struct PhysicsOriginShiftRun2D
    {
        float3  _body{};
        float3  _character{};
        float32 _bodyShiftedZ      = 0.0f;
        float32 _characterShiftedZ = 0.0f;

        explicit PhysicsOriginShiftRun2D( const double3& newOrigin )
        {
            constexpr float32               kOddFrame = 0.013f;
            Scene                           scene{ "ShiftRun2D" };
            GameObjectManager&              manager    = *scene.getObjectManager();
            RigidBody2DComponent*           pBody      = manager.createGameObject( hashed_string( "Ball" ) )->addComponent<RigidBody2DComponent>();
            CharacterController2DComponent* pCharacter = manager.createGameObject( hashed_string( "Walker" ) )->addComponent<CharacterController2DComponent>();
            pBody->setWorldPosition( float3{ 0.0f, 500.0f, 2.0f } );
            pCharacter->setWorldPosition( float3{ 50.0f, 500.0f, 2.0f } );
            manager.beginPlay();
            manager.update( GameSeconds{ kOddFrame } );
            pBody->setLinearVelocity( float2{ 60.0f, 0.0f } );
            for ( int32 frame = 0; frame < 40; ++frame )
            {
                manager.update( GameSeconds{ kOddFrame } );
                if ( frame == 20 || frame == 25 )
                    SW_EXPECT_TRUE( scene.shiftWorldOrigin( frame == 20 ? newOrigin : double3{} ) );
                if ( frame == 23 )
                {
                    _bodyShiftedZ      = pBody->getWorldPosition()._z;
                    _characterShiftedZ = pCharacter->getWorldPosition()._z;
                }
            }
            _body      = pBody->getWorldPosition();
            _character = pCharacter->getWorldPosition();
            manager.endPlay();
        }
    };
} // namespace

/** @brief [PhysicsOriginShiftTest] 결함: 원점을 옮길 때 움직이는 몸을 그린 자리(두 스텝 사이)로 되돌려 한 스텝치까지 잃었다 — 옮긴 것과 옮기지 않은 것의 끝 자리가 같다 */
SW_TEST_CASE( PhysicsOriginShiftTest, MovingBodiesKeepTheirSimulatedPlace )
{
    const PhysicsOriginShiftRun still( double3{} );
    const PhysicsOriginShiftRun shifted( double3{ 128.0, 0.0, 64.0 } );
    SW_REQUIRE_TRUE( still._body._x > 20.0f && still._character._y < 499.0f );
    SW_EXPECT_NEAR( still._body._x, shifted._body._x, 2.0e-2f );
    SW_EXPECT_NEAR( still._body._y, shifted._body._y, 2.0e-2f );
    SW_EXPECT_NEAR( still._character._y, shifted._character._y, 2.0e-2f );
}

/**
 * @brief [PhysicsOriginShiftTest] 결함: 2D 강체 · 2D 캐릭터는 원점 이동을 받지 않아, 다음 프레임이 옮긴 트랜스폼(그린 자리)으로 순간이동하고 깊이 Z 를 옛 값으로 덮었다
 * @details 옮긴 것과 옮기지 않은 것의 끝 자리(평면과 깊이)가 같고, 옮긴 동안의 깊이는 옮긴 만큼(2 − 64)이다.
 *          변이: `RigidBodyMotion::applyWorldOffset` 이나 2D 캐릭터의 `onWorldOriginShifted` 가 `_worldPosition` 을 옮기지 않으면 옮긴 동안의 Z 가 옛 값(2)으로 돌아간다.
 */
SW_TEST_CASE( PhysicsOriginShiftTest, PlanarBodiesKeepTheirSimulatedPlace )
{
    const PhysicsOriginShiftRun2D still( double3{} );
    const PhysicsOriginShiftRun2D shifted( double3{ 128.0, 0.0, 64.0 } );
    SW_REQUIRE_TRUE( still._body._x > 20.0f && still._character._y < 499.0f );
    SW_EXPECT_NEAR( still._body._x, shifted._body._x, 2.0e-2f );
    SW_EXPECT_NEAR( still._body._y, shifted._body._y, 2.0e-2f );
    SW_EXPECT_NEAR( still._body._z, shifted._body._z, 1.0e-4f );
    SW_EXPECT_NEAR( still._character._x, shifted._character._x, 2.0e-2f );
    SW_EXPECT_NEAR( still._character._y, shifted._character._y, 2.0e-2f );
    SW_EXPECT_NEAR( still._character._z, shifted._character._z, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, still._bodyShiftedZ, 1.0e-4f );
    SW_EXPECT_NEAR( -62.0f, shifted._bodyShiftedZ, 1.0e-4f );
    SW_EXPECT_NEAR( -62.0f, shifted._characterShiftedZ, 1.0e-4f );
}

/**
 * @brief [PhysicsOriginShiftTest] 씬의 원점 이동은 캐릭터(3D 가상 캐릭터 · 2D 무버)의 자리도 옮겨, 함께 옮는 속 바디와 어긋나지 않는다
 * @details 컴포넌트 없이 씬만 부른다. 컴포넌트가 다시 적어 주지 않는 캐릭터(서버 · 도구)도 같은 자리를 받아야 한다.
 */
SW_TEST_CASE( PhysicsOriginShiftTest, CharactersMoveWithTheOrigin )
{
    const PhysicsSubsystem&           system   = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene3D = system.createScene3D();
    SW_REQUIRE_TRUE( pScene3D != nullptr );
    PhysicsCharacterDesc3D desc3D;
    desc3D._position                         = float3{ 10.0f, 5.0f, 3.0f };
    const PhysicsCharacterHandle character3D = pScene3D->createCharacter( desc3D );
    SW_REQUIRE_TRUE( character3D.isValid() );
    pScene3D->applyWorldOffset( float3{ -100.0f, 0.0f, -40.0f } );
    PhysicsCharacterState3D state3D;
    SW_REQUIRE_TRUE( pScene3D->tryGetCharacterState( character3D, state3D ) );
    SW_EXPECT_NEAR( -90.0f, state3D._position._x, 1e-4f );
    SW_EXPECT_NEAR( -37.0f, state3D._position._z, 1e-4f );
    // 다음 이동이 가상 캐릭터의 자리에서 시작한다 — 옮기지 않았으면 옛 자리로 되돌아간다
    state3D = pScene3D->moveCharacter( character3D, float3{}, 1.0f / 60.0f, CharacterMotionPass::Live );
    SW_EXPECT_NEAR( -90.0f, state3D._position._x, 1e-3f );

    const unique_ptr<IPhysicsScene2D> pScene2D = system.createScene2D();
    SW_REQUIRE_TRUE( pScene2D != nullptr );
    PhysicsCharacterDesc2D desc2D;
    desc2D._position                         = float2{ 10.0f, 5.0f };
    const PhysicsCharacterHandle character2D = pScene2D->createCharacter( desc2D );
    SW_REQUIRE_TRUE( character2D.isValid() );
    pScene2D->applyWorldOffset( float2{ -100.0f, 0.0f } );
    PhysicsCharacterState2D state2D;
    SW_REQUIRE_TRUE( pScene2D->tryGetCharacterState( character2D, state2D ) );
    SW_EXPECT_NEAR( -90.0f, state2D._position._x, 1e-4f );
}

/**
 * @brief [PhysicsOriginShiftTest] 결함: 원점을 옮겨도 관절의 월드 점이 옛 자리에 남아 바디를 끌어당겼다 — 월드에 묶은 거리 관절(3D · 2D)과 바퀴 둘 도르래의 길이가 그대로다
 */
SW_TEST_CASE( PhysicsOriginShiftTest, WorldJointPointsMoveWithTheOrigin )
{
    const PhysicsSubsystem&           system   = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pScene3D = system.createScene3D();
    const unique_ptr<IPhysicsScene2D> pScene2D = system.createScene2D();
    const bool                        bScenes  = pScene3D != nullptr && pScene2D != nullptr;
    SW_REQUIRE_TRUE( bScenes );

    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
    PhysicsBodyDesc3D body3D;
    body3D._listShape.push_back( box );
    body3D._type                  = PhysicsBodyType::Dynamic;
    body3D._position              = float3{ 10.0f, 5.0f, 3.0f };
    const PhysicsBodyHandle weight  = pScene3D->createBody( body3D );
    body3D._position              = float3{ 20.0f, 5.0f, 3.0f };
    const PhysicsBodyHandle loadA = pScene3D->createBody( body3D );
    body3D._position              = float3{ 24.0f, 5.0f, 3.0f };
    const PhysicsBodyHandle loadB = pScene3D->createBody( body3D );
    PhysicsJointDesc3D      rope;
    rope._type                    = PhysicsJointType::Distance;
    rope._bodyA                   = weight;
    rope._anchor                  = float3{ 10.0f, 5.0f, 3.0f };
    rope._anchorB                 = float3{ 10.0f, 8.0f, 3.0f };
    const PhysicsJointHandle hang = pScene3D->createJoint( rope );
    PhysicsJointDesc3D       pulley;
    pulley._type                    = PhysicsJointType::Pulley;
    pulley._bodyA                   = loadA;
    pulley._bodyB                   = loadB;
    pulley._anchor                  = float3{ 20.0f, 5.0f, 3.0f };
    pulley._anchorB                 = float3{ 24.0f, 5.0f, 3.0f };
    pulley._fixedPointA             = float3{ 20.0f, 9.0f, 3.0f };
    pulley._fixedPointB             = float3{ 24.0f, 9.0f, 3.0f };
    const PhysicsJointHandle wheels = pScene3D->createJoint( pulley );
    const bool               bMade  = hang.isValid() && wheels.isValid();
    SW_REQUIRE_TRUE( bMade );

    PhysicsShapeDesc2D square;
    square._type        = PhysicsShapeType2D::Box;
    square._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D body2D;
    body2D._listShape.push_back( square );
    body2D._type                   = PhysicsBodyType::Dynamic;
    body2D._position               = float2{ 10.0f, 5.0f };
    const PhysicsBodyHandle planar = pScene2D->createBody( body2D );
    PhysicsJointDesc2D      rope2D;
    rope2D._type                    = PhysicsJointType::Distance;
    rope2D._bodyA                   = planar;
    rope2D._anchor                  = float2{ 10.0f, 5.0f };
    rope2D._anchorB                 = float2{ 10.0f, 8.0f };
    const PhysicsJointHandle hang2D = pScene2D->createJoint( rope2D );
    SW_REQUIRE_TRUE( hang2D.isValid() );

    pScene3D->applyWorldOffset( float3{ -100.0f, 0.0f, 0.0f } );
    pScene2D->applyWorldOffset( float2{ -100.0f, 0.0f } );
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        pScene3D->step( 1.0f / 60.0f );
        pScene2D->step( 1.0f / 60.0f );
    }

    float3     position{};
    quaternion rotation{};
    SW_REQUIRE_TRUE( pScene3D->tryGetBodyTransform( weight, position, rotation ) );
    SW_EXPECT_NEAR( -90.0f, position._x, 1.0e-2f );
    SW_EXPECT_NEAR( 5.0f, position._y, 1.0e-2f );
    SW_EXPECT_NEAR( 3.0f, pScene3D->getJointPosition( hang ), 1.0e-2f );
    SW_REQUIRE_TRUE( pScene3D->tryGetBodyTransform( loadA, position, rotation ) );
    SW_EXPECT_NEAR( -80.0f, position._x, 1.0e-2f );
    SW_EXPECT_NEAR( 8.0f, pScene3D->getJointPosition( wheels ), 5.0e-2f );
    float2  position2D{};
    float32 rotation2D = 0.0f;
    SW_REQUIRE_TRUE( pScene2D->tryGetBodyTransform( planar, position2D, rotation2D ) );
    SW_EXPECT_NEAR( -90.0f, position2D._x, 1.0e-2f );
    SW_EXPECT_NEAR( 3.0f, pScene2D->getJointPosition( hang2D ), 1.0e-2f );
}

SW_TEST_FILE_END()
