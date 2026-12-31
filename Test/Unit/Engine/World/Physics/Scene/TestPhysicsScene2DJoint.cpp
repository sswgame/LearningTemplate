// PhysicsScene2DJointTest — Box2D 백엔드 입구의 관절 · 바디 · 캐릭터 값 검사, 바디 수, 질의 핸들의 세대. 디바이스 없음(nogpu).
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestPhysicsScene2DJoint )

using namespace sw;

/** @brief [PhysicsScene2DJointTest] 결함: `setBodyType` 이 셰이프로 질량을 다시 세어 지정한 질량이 사라졌다 */
SW_TEST_CASE( PhysicsScene2DJointTest, BodyTypeChangeKeepsTheAuthoredMass )
{
    constexpr float32                 kMass  = 7.5f; // 1 m² 상자의 셰이프 질량과 다른 값
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D bodyDesc;
    bodyDesc._listShape.push_back( box );
    bodyDesc._type               = PhysicsBodyType::Dynamic;
    bodyDesc._mass               = kMass;
    const PhysicsBodyHandle body = pScene->createBody( bodyDesc );
    SW_REQUIRE_TRUE( body.isValid() );
    SW_EXPECT_NEAR( kMass, pScene->getBodyMass( body ), 1.0e-3f );

    pScene->setBodyType( body, PhysicsBodyType::Kinematic );
    pScene->setBodyType( body, PhysicsBodyType::Dynamic );
    SW_EXPECT_NEAR( kMass, pScene->getBodyMass( body ), 1.0e-3f );
}

/** @brief [PhysicsScene2DJointTest] 결함: 호출자가 다시 쓰는 캐스트 결과에 앞 결과의 재질 이름이 남았다 */
SW_TEST_CASE( PhysicsScene2DJointTest, ReusedCastHitDropsTheOldMaterialName )
{
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D bodyDesc;
    bodyDesc._listShape.push_back( box );
    bodyDesc._type = PhysicsBodyType::Static;
    SW_REQUIRE_TRUE( pScene->createBody( bodyDesc ).isValid() );
    pScene->step( 1.0f / 60.0f );

    PhysicsCastHit2D hit;
    SW_REQUIRE_TRUE( pScene->raycast( float2{ -5.0f, 0.0f }, float2{ 1.0f, 0.0f }, 10.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) );
    SW_REQUIRE_FALSE( hit._material.empty() ); // 기본 재질 이름 — 비면 이 테스트는 결함 자리를 지나지 않는다
    PhysicsShapeDesc2D probe;
    probe._type   = PhysicsShapeType2D::Circle;
    probe._radius = 0.25f;
    SW_REQUIRE_TRUE( pScene->shapeCast( probe, float2{ -5.0f, 0.0f }, 0.0f, float2{ 1.0f, 0.0f }, 10.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) );
    SW_EXPECT_TRUE( hit._material.empty() );
}

/** @brief [PhysicsScene2DJointTest] 결함: 정적 바디를 옮겨도 자는 바디가 깨지 않아 받침 없이 뜨거나 묻힌 채 잤다 */
SW_TEST_CASE( PhysicsScene2DJointTest, MovingAStaticBodyWakesSleepingBodies )
{
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D floor;
    floor._listShape.push_back( box );
    floor._type                       = PhysicsBodyType::Static;
    floor._position                   = float2{ 0.0f, -0.5f };
    PhysicsBodyDesc2D crate           = floor;
    crate._type                       = PhysicsBodyType::Dynamic;
    crate._position                   = float2{ 0.0f, 0.5f };
    PhysicsBodyDesc2D wall            = floor;
    wall._position                    = float2{ 5.0f, 0.5f };
    floor._listShape[0]._halfExtents  = float2{ 8.0f, 0.5f }; // 밀려난 상자가 떨어지지 않게 넓다
    const PhysicsBodyHandle floorBody = pScene->createBody( floor );
    const PhysicsBodyHandle crateBody = pScene->createBody( crate );
    const PhysicsBodyHandle wallBody  = pScene->createBody( wall );
    SW_REQUIRE_TRUE( floorBody.isValid() && crateBody.isValid() && wallBody.isValid() );
    const auto stepUntilSleeping = [&pScene, crateBody]
    {
        for ( uint32 step = 0; step < 600 && pScene->isBodySleeping( crateBody ) == false; ++step )
        {
            pScene->step( 1.0f / 60.0f );
        }
        return pScene->isBodySleeping( crateBody );
    };

    SW_REQUIRE_TRUE( stepUntilSleeping() );
    pScene->setBodyTransform( wallBody, float2{ 0.8f, 0.5f }, 0.0f ); // 상자에 0.2 m 겹친다
    SW_EXPECT_FALSE( pScene->isBodySleeping( crateBody ) );

    SW_REQUIRE_TRUE( stepUntilSleeping() );
    pScene->setBodyTransform( floorBody, float2{ 0.0f, -3.0f }, 0.0f ); // 받침이 사라진다
    SW_EXPECT_FALSE( pScene->isBodySleeping( crateBody ) );
}

/**
 * @brief [PhysicsScene2DJointTest] Box2D 가 Debug 단언으로만 보는 조건(Hinge 한계 [-0.99π, 0.99π] · 아래 <= 위, Slider 이동축 · 아래 <= 0 <= 위, Distance 길이)을 어기면 짓지 않고 오류를 낸다
 */
SW_TEST_CASE( PhysicsScene2DJointTest, JointDescIsValidatedBeforeBox2D )
{
    SW_EXPECT_LOG( "PhysicsScene.JointHingeLimitsInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.JointSliderInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.JointDistanceInvalid" );
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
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
    hinge._minLimit = 0.2f; // 지을 때의 각(0)이 한계 밖 — Box2D 는 받지만 Jolt 는 단언한다(공용 규칙 `isHingeValid`)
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
    SW_EXPECT_LOG( "PhysicsScene.JointValuesInvalid" ); // NaN 점은 공용 유한 검사가 Distance 규칙보다 먼저 거절한다
    distance._anchorB = float2{ std::numeric_limits<float32>::quiet_NaN(), 0.0f };
    SW_EXPECT_FALSE( pScene->createJoint( distance ).isValid() );
}

/** @brief [PhysicsScene2DJointTest] 도르래: 무거운 짐이 가벼운 짐을 올리고 로프의 합은 지을 때 길이를 넘지 않는다. 원점을 옮겨도 바퀴 점이 함께 가 당기지 않는다 */
SW_TEST_CASE( PhysicsScene2DJointTest, PulleyLiftsTheLighterLoad )
{
    constexpr float32                 kStep   = 1.0f / 60.0f;
    constexpr float32                 kLength = 10.0f; // 두 로프가 5 m 씩
    const unique_ptr<IPhysicsScene2D> pScene  = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D load;
    load._listShape.push_back( box );
    load._type                    = PhysicsBodyType::Dynamic;
    load._position                = float2{ -2.0f, 0.0f };
    load._mass                    = 20.0f;
    const PhysicsBodyHandle heavy = pScene->createBody( load );
    load._position                = float2{ 2.0f, 0.0f };
    load._mass                    = 10.0f;
    const PhysicsBodyHandle light = pScene->createBody( load );

    PhysicsJointDesc2D pulley;
    pulley._type                    = PhysicsJointType::Pulley;
    pulley._bodyA                   = heavy;
    pulley._bodyB                   = light;
    pulley._anchor                  = float2{ -2.0f, 0.0f };
    pulley._anchorB                 = float2{ 2.0f, 0.0f };
    pulley._fixedPointA             = float2{ -2.0f, 5.0f };
    pulley._fixedPointB             = float2{ 2.0f, 5.0f };
    const PhysicsJointHandle joint = pScene->createJoint( pulley );
    SW_REQUIRE_TRUE( joint.isValid() );
    SW_EXPECT_NEAR( kLength, pScene->getJointPosition( joint ), 1.0e-3f );

    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        pScene->step( kStep );
        SW_EXPECT_TRUE( pScene->getJointPosition( joint ) < kLength + 0.02f );
    }
    float2  heavyPosition{};
    float2  lightPosition{};
    float32 rotation = 0.0f;
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( heavy, heavyPosition, rotation ) );
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( light, lightPosition, rotation ) );
    // 애트우드 기계: 가속도 = 중력 × (20 - 10) / (20 + 10), 0.5 초면 약 0.41 m
    SW_EXPECT_NEAR( 0.41f, lightPosition._y, 0.05f );
    SW_EXPECT_NEAR( -lightPosition._y, heavyPosition._y, 0.02f );

    const float2 offset{ 1000.0f, -500.0f };
    pScene->applyWorldOffset( offset );
    SW_EXPECT_NEAR( kLength, pScene->getJointPosition( joint ), 0.02f );
    pScene->step( kStep );
    float2 shiftedPosition{};
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( light, shiftedPosition, rotation ) );
    SW_EXPECT_NEAR( offset._x + lightPosition._x, shiftedPosition._x, 0.01f );
}

/** @brief [PhysicsScene2DJointTest] 도르래: 두 도르래가 한 판을 나눠 들면 판이 떨지 않고 서고, 짐이 하나인 도르래(윈치)는 저작한 길이에서 멈춘다 */
SW_TEST_CASE( PhysicsScene2DJointTest, PulleysShareOneLoadAndWinchHoldsItsLength )
{
    constexpr float32                 kStep  = 1.0f / 60.0f;
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 1.0f, 0.25f };
    PhysicsBodyDesc2D load;
    load._listShape.push_back( box );
    load._type                       = PhysicsBodyType::Dynamic;
    load._mass                       = 20.0f;
    const PhysicsBodyHandle platform = pScene->createBody( load );
    load._mass                       = 10.0f; // 추 둘의 합이 판과 같다
    for ( const float32 side : { -1.0f, 1.0f } )
    {
        load._position                       = float2{ side * 6.0f, 0.0f };
        const PhysicsBodyHandle counterWeight = pScene->createBody( load );
        PhysicsJointDesc2D      pulley;
        pulley._type        = PhysicsJointType::Pulley;
        pulley._bodyA       = platform;
        pulley._bodyB       = counterWeight;
        pulley._anchor      = float2{ side, 0.0f };
        pulley._anchorB     = load._position;
        pulley._fixedPointA = float2{ side, 5.0f };
        pulley._fixedPointB = float2{ side * 6.0f, 5.0f };
        SW_REQUIRE_TRUE( pScene->createJoint( pulley ).isValid() );
    }
    load._position                  = float2{ 20.0f, 0.0f };
    const PhysicsBodyHandle hanging = pScene->createBody( load );
    PhysicsJointDesc2D      winch;
    winch._type                          = PhysicsJointType::Pulley;
    winch._bodyA                         = hanging;
    winch._anchor                        = load._position;
    winch._fixedPointA                   = float2{ 20.0f, 3.0f };
    winch._fixedPointB                   = winch._fixedPointA;
    winch._anchorB                       = winch._fixedPointA;
    winch._bLimitsEnabled                = true;
    winch._maxLimit                      = 4.0f;
    const PhysicsJointHandle winchJoint = pScene->createJoint( winch );
    SW_REQUIRE_TRUE( winchJoint.isValid() );

    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        pScene->step( kStep );
    }
    float2  position{};
    float32 rotation = 0.0f;
    SW_REQUIRE_TRUE( pScene->tryGetBodyTransform( platform, position, rotation ) );
    SW_EXPECT_NEAR( 0.0f, position._y, 0.02f );
    SW_EXPECT_NEAR( 0.0f, rotation, 0.01f );
    SW_EXPECT_NEAR( 4.0f, pScene->getJointPosition( winchJoint ), 0.05f );
}

/**
 * @brief [PhysicsScene2DJointTest] 범위 밖 레이어 · NaN 자세 · 음수 질량인 바디, 음수 크기 셰이프, NaN 반지름 · 범위 밖 레이어인 캐릭터는 짓지 않고 오류를 낸다
 * @details 레이어 번호는 Box2D 필터의 비트 자리(1 << 레이어)라 범위 밖이면 다른 레이어와 부딪친다. NaN 은 `<= 0` 비교를 통과해 백엔드까지 갔다.
 */
SW_TEST_CASE( PhysicsScene2DJointTest, BodyAndCharacterValuesAreValidated )
{
    SW_EXPECT_LOG( "PhysicsScene.BodyLayerOutOfRange" );
    SW_EXPECT_LOG( "PhysicsScene.BodyValuesInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.ShapeValuesInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.CharacterCapsuleInvalid" );
    SW_EXPECT_LOG( "PhysicsScene.CharacterValuesInvalid" );
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    const float32      nan = std::numeric_limits<float32>::quiet_NaN();
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D valid;
    valid._listShape.push_back( box );
    valid._type = PhysicsBodyType::Dynamic;

    PhysicsBodyDesc2D badLayer = valid;
    badLayer._layer            = 64;
    SW_EXPECT_FALSE( pScene->createBody( badLayer ).isValid() );
    PhysicsBodyDesc2D nanPosition = valid;
    nanPosition._position._x      = nan;
    SW_EXPECT_FALSE( pScene->createBody( nanPosition ).isValid() );
    PhysicsBodyDesc2D negativeMass = valid;
    negativeMass._mass             = -1.0f;
    SW_EXPECT_FALSE( pScene->createBody( negativeMass ).isValid() );
    PhysicsBodyDesc2D negativeExtent        = valid;
    negativeExtent._listShape[0]._halfExtents = float2{ -0.5f, 0.5f };
    SW_EXPECT_FALSE( pScene->createBody( negativeExtent ).isValid() );
    SW_EXPECT_LOG( "PhysicsScene.PolygonTooManyPoints" ); // 9 점 다각형은 8 점으로 자르지 않는다
    PhysicsBodyDesc2D tooManyPoints = valid;
    tooManyPoints._listShape[0]._type = PhysicsShapeType2D::Polygon;
    for ( uint32 index = 0; index <= PhysicsShapeDesc2D::kMaxPolygonPointCount; ++index )
    {
        const float32 x = static_cast<float32>( index ) * 0.25f;
        tooManyPoints._listShape[0]._listPoint.push_back( float2{ x, x * x } ); // 포물선 위의 점은 모두 볼록 껍질에 든다
    }
    SW_EXPECT_FALSE( pScene->createBody( tooManyPoints ).isValid() );
    SW_EXPECT_LOG( "PhysicsScene.OverlapShapeUnusable" ); // 질의 셰이프도 잘라서 답하지 않는다
    vector<PhysicsBodyHandle> listOverlap;
    SW_EXPECT_EQUAL( pScene->overlapShape( tooManyPoints._listShape[0], float2{}, 0.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, listOverlap ), 0u );
    SW_EXPECT_EQUAL( pScene->getBodyCount(), 0u );

    PhysicsCharacterDesc2D nanRadius;
    nanRadius._radius = nan;
    SW_EXPECT_FALSE( pScene->createCharacter( nanRadius ).isValid() );
    PhysicsCharacterDesc2D characterLayer;
    characterLayer._layer = 64;
    SW_EXPECT_FALSE( pScene->createCharacter( characterLayer ).isValid() );
}

/**
 * @brief [PhysicsScene2DJointTest] 셰이프를 붙이지 못해 만들다 진 바디는 바디 수를 바꾸지 않는다(언더플로로 4294967295 가 되지 않는다)
 */
SW_TEST_CASE( PhysicsScene2DJointTest, FailedBodyKeepsTheBodyCount )
{
    SW_EXPECT_LOG( "PhysicsScene.UnknownPhysicsMaterialShape" );
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D desc;
    desc._listShape.push_back( box );
    desc._material = hashed_string( "NoSuchPhysicsMaterial" );
    SW_EXPECT_FALSE( pScene->createBody( desc ).isValid() );
    SW_EXPECT_EQUAL( pScene->getBodyCount(), 0u );
    desc._material = hashed_string{};
    SW_EXPECT_TRUE( pScene->createBody( desc ).isValid() );
    SW_EXPECT_EQUAL( pScene->getBodyCount(), 1u );
}

/**
 * @brief [PhysicsScene2DJointTest] 질의 · 이동 사건이 돌려주는 바디 핸들은 칸을 다시 쓴 뒤의 세대까지 맞다
 * @details Box2D 사용자 데이터에는 칸 번호만 싣고 세대는 씬의 칸 표에서 되찾는다(32 비트 포인터에 64 비트 핸들이 들어가지 않는다).
 */
SW_TEST_CASE( PhysicsScene2DJointTest, QueriesReturnTheCurrentGeneration )
{
    const unique_ptr<IPhysicsScene2D> pScene = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene.get() );
    PhysicsShapeDesc2D box;
    box._type        = PhysicsShapeType2D::Box;
    box._halfExtents = float2{ 0.5f, 0.5f };
    PhysicsBodyDesc2D desc;
    desc._listShape.push_back( box );
    desc._type = PhysicsBodyType::Dynamic;
    pScene->destroyBody( pScene->createBody( desc ) ); // 같은 칸을 다음 바디가 다음 세대로 쓴다
    const PhysicsBodyHandle body = pScene->createBody( desc );
    SW_REQUIRE_TRUE( body.isValid() );
    SW_REQUIRE_TRUE( body.getSlot().generation() > 1u );

    vector<PhysicsBodyHandle> listBody;
    SW_EXPECT_EQUAL( pScene->overlapShape( box, float2{}, 0.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, listBody ), 1u );
    SW_EXPECT_TRUE( listBody.size() == 1 && listBody[0] == body );
    PhysicsCastHit2D hit;
    SW_REQUIRE_TRUE( pScene->raycast( float2{ -5.0f, 0.0f }, float2{ 1.0f, 0.0f }, 10.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) );
    SW_EXPECT_TRUE( hit._body == body );
    pScene->step( 1.0f / 60.0f );
    const vector<PhysicsBodyHandle>& listMoved = pScene->getMovedBodies();
    SW_EXPECT_TRUE( listMoved.size() == 1 && listMoved[0] == body );
}

SW_TEST_FILE_END()
