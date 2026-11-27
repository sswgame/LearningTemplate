// PhysicsScene2DJointTest — Box2D 백엔드 입구의 관절 값 검사. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/PhysicsSubsystem.h"

using namespace sw;

/**
 * @brief [PhysicsScene2DJointTest] Box2D 가 Debug 단언으로만 보는 조건(Hinge 한계 [-0.99π, 0.99π] · 아래 <= 위, Slider 이동축 · 아래 <= 0 <= 위, Distance 길이)을 어기면 짓지 않고 오류를 낸다
 */
SW_TEST_CASE( PhysicsScene2DJointTest, JointDescIsValidatedBeforeBox2D )
{
    SW_EXPECT_LOG( "Box2DPhysicsScene.HingeLimitsInvalid" );
    SW_EXPECT_LOG( "Box2DPhysicsScene.SliderInvalid" );
    SW_EXPECT_LOG( "Box2DPhysicsScene.DistanceInvalid" );
    const unique_ptr<IPhysicsScene2D> pScene = engine::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D bodyDesc;
    bodyDesc._listShape.push_back( box );
    bodyDesc._position           = float2{ 0.0f, 2.0f };
    bodyDesc._type               = PhysicsBodyType::Dynamic;
    const PhysicsBodyHandle body = pScene->createBody( bodyDesc );
    SW_REQUIRE_TRUE( body.isValid() );

    PhysicsJointDesc2D hinge;
    hinge._bodyA                        = body;
    hinge._anchor                       = float2{ 0.0f, 2.5f };
    hinge._type                         = PhysicsJointType::Hinge;
    hinge._bLimitsEnabled               = true;
    hinge._minLimit                     = -0.5f;
    hinge._maxLimit                     = 0.5f;
    const PhysicsJointHandle validHinge = pScene->createJoint( hinge );
    SW_EXPECT_TRUE( validHinge.isValid() );
    pScene->destroyJoint( validHinge );
    hinge._minLimit = 0.6f; // 아래 > 위
    SW_EXPECT_FALSE( pScene->createJoint( hinge ).isValid() );
    hinge._minLimit = -3.2f; // -0.99π 아래
    SW_EXPECT_FALSE( pScene->createJoint( hinge ).isValid() );
    hinge._minLimit = 0.2f; // 지을 때의 각(0)이 한계 밖 — Box2D 는 받지만 Jolt 는 단언한다(공용 규칙 `isHingeUsable`)
    hinge._maxLimit = 0.5f;
    SW_EXPECT_FALSE( pScene->createJoint( hinge ).isValid() );
    hinge._bLimitsEnabled              = false; // 끈 한계는 보지 않는다
    const PhysicsJointHandle freeHinge = pScene->createJoint( hinge );
    SW_EXPECT_TRUE( freeHinge.isValid() );
    pScene->destroyJoint( freeHinge );

    PhysicsJointDesc2D slider;
    slider._bodyA                        = body;
    slider._anchor                       = float2{ 0.0f, 2.0f };
    slider._axis                         = float2{ 1.0f, 0.0f };
    slider._type                         = PhysicsJointType::Slider;
    slider._bLimitsEnabled               = true;
    slider._minLimit                     = -1.0f;
    slider._maxLimit                     = 1.0f;
    const PhysicsJointHandle validSlider = pScene->createJoint( slider );
    SW_EXPECT_TRUE( validSlider.isValid() );
    pScene->destroyJoint( validSlider );
    slider._axis = float2{}; // 이동축이 없다
    SW_EXPECT_FALSE( pScene->createJoint( slider ).isValid() );
    slider._axis     = float2{ 1.0f, 0.0f };
    slider._minLimit = 2.0f; // 아래 > 위
    SW_EXPECT_FALSE( pScene->createJoint( slider ).isValid() );
    slider._minLimit = 0.5f; // 지을 때의 자리(0)가 한계 밖 — Box2D 는 받지만 엔진 규칙이 거절한다
    slider._maxLimit = 1.5f;
    SW_EXPECT_FALSE( pScene->createJoint( slider ).isValid() );

    PhysicsJointDesc2D distance;
    distance._bodyA                        = body;
    distance._anchor                       = float2{ 0.0f, 2.0f };
    distance._anchorB                      = float2{ 0.0f, 4.0f };
    distance._type                         = PhysicsJointType::Distance;
    const PhysicsJointHandle validDistance = pScene->createJoint( distance );
    SW_EXPECT_TRUE( validDistance.isValid() );
    pScene->destroyJoint( validDistance );
    distance._bLimitsEnabled = true;
    distance._minLimit       = 3.0f; // 아래 > 위
    distance._maxLimit       = 1.0f;
    SW_EXPECT_FALSE( pScene->createJoint( distance ).isValid() );
    distance._bLimitsEnabled = false;
    distance._anchorB        = distance._anchor; // 길이 0(월드에 이은 Distance 의 모양)
    SW_EXPECT_FALSE( pScene->createJoint( distance ).isValid() );
}
