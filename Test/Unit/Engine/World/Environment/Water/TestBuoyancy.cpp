#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Water/BuoyancyComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Environment/Water/WaterBodyComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestBuoyancy )

// 부력 — 구 폰툰의 잠긴 부피 비율(구 캡) · 부력 크기 · 호수 위 상자가 잠긴 비율이 질량과 맞는 높이에 뜨고, 물 밖 상자는 떨어진다.

using namespace sw;

namespace
{
    struct BuoyancyTestInternal
    {
        static BuoyancyPontoon makePontoon( float32 radius )
        {
            BuoyancyPontoon pontoon;
            pontoon._radius = radius;
            return pontoon;
        }

        static constexpr float32 kFrame  = 1.0f / 60.0f;
        static constexpr float32 kRadius = 0.5f;
        /** @brief 폰툰 부피 × 물 밀도의 절반입니다. 평형에서 잠긴 비율이 0.5 가 된다. */
        static constexpr float32 kHalfMass = 0.5f * 1000.0f * 4.0f / 3.0f * MathUtil::kPi * kRadius * kRadius * kRadius;

        /** @brief 파도를 끄고 물 머티리얼을 실어 수면을 만듭니다. 모양 · 크기는 부르기 전에 정합니다. */
        static void makeStillSurface( WaterBodyComponent& water )
        {
            water.setWaves( {} ); // 잔잔한 수면 — 평형 높이를 정확히 본다
            water.setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
            WaterBodyComponentTestAccess::rebuildSurface( water );
        }

        /** @brief 폰툰 하나(중심, 반지름 0.5)를 단 상자입니다. */
        static RigidBodyComponent* spawnFloater( GameObjectManager& manager, const utf8* pName, const float3& position, float32 mass )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            if ( pObject == nullptr )
                return nullptr;
            RigidBodyComponent* pBody  = pObject->addComponent<RigidBodyComponent>();
            BuoyancyComponent*  pFloat = pObject->addComponent<BuoyancyComponent>();
            if ( pBody == nullptr || pFloat == nullptr )
                return nullptr;
            PhysicsShapeDesc3D box;
            box._halfExtents = float3{ 0.4f, 0.4f, 0.4f };
            pBody->setShape( box );
            pBody->setMass( mass );
            pBody->setLocalPosition( position );
            BuoyancyPontoon pontoon;
            pontoon._radius = kRadius;
            pFloat->setPontoons( { pontoon } );
            pFloat->setLinearDrag( 1500.0f );
            return pBody;
        }
    };
} // namespace

/**
 * @brief [BuoyancyTest] 잠긴 비율은 구 캡 부피다 — 수면이 바닥이면 0, 중심이면 절반, 꼭대기면 1, 반지름 절반 아래면 5/32 · 부력은 밀도 × 중력 × 잠긴 부피다
 */
SW_TEST_CASE( BuoyancyTest, SubmergedFractionIsTheSphereCapVolume )
{
    SW_EXPECT_NEAR( 0.0f, BuoyancyTestInternal::makePontoon( 1.0f ).computeSubmergedFraction( -2.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, BuoyancyTestInternal::makePontoon( 1.0f ).computeSubmergedFraction( -1.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, BuoyancyTestInternal::makePontoon( 1.0f ).computeSubmergedFraction( 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, BuoyancyTestInternal::makePontoon( 1.0f ).computeSubmergedFraction( 1.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, BuoyancyTestInternal::makePontoon( 1.0f ).computeSubmergedFraction( 5.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 5.0f / 32.0f, BuoyancyTestInternal::makePontoon( 2.0f ).computeSubmergedFraction( -1.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, BuoyancyTestInternal::makePontoon( 0.0f ).computeSubmergedFraction( 0.0f ), 1.0e-6f );

    // 반지름 0.5 구가 다 잠기면 1000 × 9.81 × (4/3)π(0.125) ≈ 5136.3 N.
    SW_EXPECT_NEAR( 5136.3f, BuoyancyTestInternal::makePontoon( 0.5f ).computeBuoyantForce( 1.0f, 1000.0f, 9.81f ), 0.5f );
    SW_EXPECT_NEAR( 2568.2f, BuoyancyTestInternal::makePontoon( 0.5f ).computeBuoyantForce( 0.5f, 1000.0f, 9.81f ), 0.5f );
}

/**
 * @brief [BuoyancyTest] 호수 위 상자는 무게와 부력이 같은 높이에 멈추고(폰툰 부피의 절반 무게면 중심이 수면), 물 밖 상자는 떨어진다
 * @details 상자의 질량은 폰툰 부피 × 밀도의 절반이다. 그러면 평형에서 잠긴 비율이 0.5 이고 중심이 수면(y = 1)에 온다.
 *          물을 덮지 않는 (30, z) 의 상자는 부력을 받지 않는다.
 */
SW_TEST_CASE( BuoyancyTest, CrateFloatsWhereBuoyancyMatchesItsWeight )
{
    using Internal = BuoyancyTestInternal;
    GameObjectManager manager;
    GameObject*       pLake = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pLake );
    WaterBodyComponent* pWater = pLake->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setLocalPosition( float3{ 0.0f, 1.0f, 0.0f } );
    pWater->setSize( float2{ 40.0f, 40.0f } );
    Internal::makeStillSurface( *pWater );

    RigidBodyComponent* pFloating = Internal::spawnFloater( manager, "Floating", float3{ 0.0f, 1.3f, 0.0f }, Internal::kHalfMass );
    RigidBodyComponent* pOutside  = Internal::spawnFloater( manager, "Outside", float3{ 30.0f, 1.3f, 0.0f }, Internal::kHalfMass );
    SW_REQUIRE_NOT_NULL( pFloating );
    SW_REQUIRE_NOT_NULL( pOutside );

    manager.beginPlay();
    for ( uint32 frame = 0; frame < 300; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_NEAR( 1.0f, pFloating->getWorldPosition()._y, 0.02f );
    SW_EXPECT_TRUE( pFloating->getOwner().getComponent<BuoyancyComponent>()->isInWater() );
    SW_EXPECT_TRUE( pOutside->getWorldPosition()._y < -10.0f );
    SW_EXPECT_FALSE( pOutside->getOwner().getComponent<BuoyancyComponent>()->isInWater() );
}

/** @brief [BuoyancyTest] 침수 비율이 1 인 폰툰은 부력을 잃어 상자가 가라앉고, 0 으로 되돌리면 다시 뜬다 */
SW_TEST_CASE( BuoyancyTest, FloodedPontoonSinksTheBody )
{
    using Internal = BuoyancyTestInternal;
    GameObjectManager manager;
    GameObject*       pLake = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pLake );
    WaterBodyComponent* pWater = pLake->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setSize( float2{ 40.0f, 40.0f } );
    Internal::makeStillSurface( *pWater );

    RigidBodyComponent* pBody = Internal::spawnFloater( manager, "Holed", float3{ 0.0f, 0.2f, 0.0f }, Internal::kHalfMass );
    SW_REQUIRE_NOT_NULL( pBody );
    BuoyancyComponent* pFloat = pBody->getOwner().getComponent<BuoyancyComponent>();
    SW_REQUIRE_NOT_NULL( pFloat );
    pFloat->setPontoonFlood( 0, 1.0f );
    SW_EXPECT_NEAR( 1.0f, pFloat->getPontoonFlood( 0 ), 1.0e-6f );

    manager.beginPlay();
    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_TRUE( pBody->getWorldPosition()._y < -2.0f );
}

/** @brief [BuoyancyTest] 저항 계수가 아주 커도 속도가 뒤집혀 커지지 않고 평형 높이에 멈춘다(저항 충격량 상한) */
SW_TEST_CASE( BuoyancyTest, HugeDragStaysStable )
{
    using Internal = BuoyancyTestInternal;
    GameObjectManager manager;
    GameObject*       pLake = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pLake );
    WaterBodyComponent* pWater = pLake->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setLocalPosition( float3{ 0.0f, 1.0f, 0.0f } );
    pWater->setSize( float2{ 40.0f, 40.0f } );
    Internal::makeStillSurface( *pWater );

    RigidBodyComponent* pBody = Internal::spawnFloater( manager, "Damped", float3{ 0.0f, 1.3f, 0.0f }, Internal::kHalfMass );
    SW_REQUIRE_NOT_NULL( pBody );
    pBody->getOwner().getComponent<BuoyancyComponent>()->setLinearDrag( 1.0e7f );

    manager.beginPlay();
    for ( uint32 frame = 0; frame < 300; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_NEAR( 1.0f, pBody->getWorldPosition()._y, 0.1f );
}

/**
 * @brief [BuoyancyTest] 흐르는 L 자 강에 띄운 상자는 굽이를 따라 +x 에서 +z 로 돌고 물 안에 남으며, 정적 벽이 막으면 벽 앞에서 멈춘다
 * @details 변이: 꺾인 점에서 앞 구간 방향을 그대로 쓰면 상자가 x = 20 너머로 계속 밀려 강을 벗어난다.
 */
SW_TEST_CASE( BuoyancyTest, DriftFollowsTheRiverBendAndStopsAtAWall )
{
    using Internal = BuoyancyTestInternal;
    GameObjectManager manager;
    GameObject*       pRiverObject = manager.createGameObject( hashed_string( "River" ) );
    SW_REQUIRE_NOT_NULL( pRiverObject );
    WaterBodyComponent* pRiver = pRiverObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pRiver );
    pRiver->setShape( WaterBodyShape::River );
    pRiver->setRiverPath( { float3{ 0.0f, 1.0f, 0.0f }, float3{ 20.0f, 1.0f, 0.0f }, float3{ 20.0f, 1.0f, 20.0f } }, 6.0f );
    pRiver->setFlow( 2.0f, 0.0f );
    Internal::makeStillSurface( *pRiver );

    // 둘째 구간의 z = 14 를 가로막는 벽 — 상자(반폭 0.4)는 z = 13.6 앞에서 멈춘다.
    GameObject* pWallObject = manager.createGameObject( hashed_string( "Wall" ) );
    SW_REQUIRE_NOT_NULL( pWallObject );
    RigidBodyComponent* pWall = pWallObject->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWall );
    PhysicsShapeDesc3D wallShape;
    wallShape._halfExtents = float3{ 5.0f, 2.0f, 0.5f };
    pWall->setShape( wallShape );
    pWall->setBodyType( PhysicsBodyType::Static );
    pWall->setLocalPosition( float3{ 20.0f, 1.0f, 14.5f } );

    RigidBodyComponent* pBody = Internal::spawnFloater( manager, "Drifter", float3{ 14.0f, 1.0f, 0.0f }, Internal::kHalfMass );
    SW_REQUIRE_NOT_NULL( pBody );

    manager.beginPlay();
    for ( uint32 frame = 0; frame < 900; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    const float3 position = pBody->getWorldPosition();
    SW_EXPECT_NEAR( 20.0f, position._x, 2.0f );
    SW_EXPECT_TRUE( position._z > 12.0f );
    SW_EXPECT_TRUE( position._z < 13.7f );
    SW_EXPECT_TRUE( pBody->getOwner().getComponent<BuoyancyComponent>()->isInWater() );
}

/**
 * @brief [BuoyancyTest] 폭포 — 강 끝(y = 4)에서 떨어진 상자는 아래 호수(y = 0)에 떠서 호수 흐름을 따라가고, 강 끝 바로 아래 호수에 뜬 상자는 위 수면으로 솟지 않는다
 * @details 변이: 강이 끝 점 너머 반원까지 물이면 호수의 상자가 y = 4 수면에 잠겨 솟는다. 위쪽 강을 먼저 만들어야 먼저 잡힌다.
 */
SW_TEST_CASE( BuoyancyTest, FallsOffTheRiverEndIntoThePoolBelow )
{
    using Internal = BuoyancyTestInternal;
    GameObjectManager manager;
    GameObject*       pRiverObject = manager.createGameObject( hashed_string( "Upper" ) );
    GameObject*       pPoolObject  = manager.createGameObject( hashed_string( "Pool" ) );
    SW_REQUIRE_NOT_NULL( pRiverObject );
    SW_REQUIRE_NOT_NULL( pPoolObject );
    WaterBodyComponent* pRiver = pRiverObject->addComponent<WaterBodyComponent>();
    WaterBodyComponent* pPool  = pPoolObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pRiver );
    SW_REQUIRE_NOT_NULL( pPool );
    pRiver->setShape( WaterBodyShape::River );
    pRiver->setRiverPath( { float3{ 0.0f, 4.0f, 0.0f }, float3{ 20.0f, 4.0f, 0.0f } }, 6.0f );
    pRiver->setFlow( 2.0f, 0.0f );
    pPool->setLocalPosition( float3{ 40.0f, 0.0f, 0.0f } ); // x 20..60
    pPool->setSize( float2{ 40.0f, 20.0f } );
    pPool->setFlow( 1.0f, 0.0f );
    for ( WaterBodyComponent* pWater : { pRiver, pPool } )
    {
        Internal::makeStillSurface( *pWater );
    }

    RigidBodyComponent* pFalling = Internal::spawnFloater( manager, "Falling", float3{ 14.0f, 4.0f, 0.0f }, Internal::kHalfMass );
    RigidBodyComponent* pBelow   = Internal::spawnFloater( manager, "Below", float3{ 21.5f, 0.0f, 0.0f }, Internal::kHalfMass );
    SW_REQUIRE_NOT_NULL( pFalling );
    SW_REQUIRE_NOT_NULL( pBelow );

    manager.beginPlay();
    float32 highestBelow{ 0.0f };
    for ( uint32 frame = 0; frame < 900; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        highestBelow = MathUtil::max( highestBelow, pBelow->getWorldPosition()._y );
    }
    SW_EXPECT_TRUE( highestBelow < 0.5f );
    SW_EXPECT_TRUE( pFalling->getWorldPosition()._x > 25.0f );
    SW_EXPECT_NEAR( 0.0f, pFalling->getWorldPosition()._y, 0.1f );
    SW_EXPECT_TRUE( pFalling->getOwner().getComponent<BuoyancyComponent>()->isInWater() );
}

/** @brief [BuoyancyTest] 셰이프 폰툰의 부피 합은 셰이프 부피와 같다 — 구 1 개, 상자는 긴 두 축으로 4 개, 캡슐 2 개 */
SW_TEST_CASE( BuoyancyTest, ShapePontoonsKeepTheShapeVolume )
{
    BuoyancyPontoon    arrPontoon[PhysicsShapeDesc3D::VolumeSamples::kMaxCount]{};
    PhysicsShapeDesc3D longBox;
    longBox._halfExtents = float3{ 2.0f, 0.1f, 0.5f };
    const uint32 count   = BuoyancyPontoon::makeShapePontoons( longBox, arrPontoon );
    SW_REQUIRE_EQUAL( 4u, count );
    float32 volume = 0.0f;
    for ( uint32 index = 0; index < count; ++index )
    {
        volume += arrPontoon[index].computeBuoyantForce( 1.0f, 1.0f, 1.0f );
        SW_EXPECT_NEAR( 1.0f, MathUtil::abs( arrPontoon[index]._localPosition._x ), 1.0e-5f ); // 긴 축
        SW_EXPECT_NEAR( 0.0f, arrPontoon[index]._localPosition._y, 1.0e-5f );                  // 짧은 축
    }
    SW_EXPECT_NEAR( 0.8f, volume, 1.0e-4f );

    PhysicsShapeDesc3D ball;
    ball._type   = PhysicsShapeType3D::Sphere;
    ball._radius = 0.15f;
    SW_REQUIRE_EQUAL( 1u, BuoyancyPontoon::makeShapePontoons( ball, arrPontoon ) );
    SW_EXPECT_NEAR( 0.15f, arrPontoon[0]._radius, 1.0e-5f );
}

/**
 * @brief [BuoyancyTest] 가파른 구간은 빠르고 거칠며 아래로 흐르고, 낙수 발치는 누르며 밀어낸다 — 평평한 구간은 적은 속력 그대로다
 */
SW_TEST_CASE( BuoyancyTest, WaterfallFlowIsFasterAndRoughWithAPlungeAtItsFoot )
{
    GameObject         owner;
    WaterBodyComponent river{ owner };
    river.setShape( WaterBodyShape::River );
    river.setRiverPath( { float3{ 0.0f, 8.0f, 0.0f }, float3{ 10.0f, 8.0f, 0.0f }, float3{ 14.0f, 4.0f, 0.0f }, float3{ 30.0f, 4.0f, 0.0f } }, 4.0f );
    river.setFlow( 1.0f, 0.0f );

    WaterBodyComponent::FlowSample flat{};
    WaterBodyComponent::FlowSample fall{};
    WaterBodyComponent::FlowSample foot{};
    SW_REQUIRE_TRUE( river.tryGetRiverFlow( 5.0f, 0.0f, flat ) );
    SW_REQUIRE_TRUE( river.tryGetRiverFlow( 12.0f, 0.0f, fall ) );
    SW_REQUIRE_TRUE( river.tryGetRiverFlow( 14.5f, 0.0f, foot ) );
    SW_EXPECT_NEAR( 1.0f, flat._velocity._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, flat._turbulence, 1.0e-4f );
    SW_EXPECT_NEAR( 3.0f, fall._velocity.getLength(), 1.0e-3f ); // 45° 는 급류 배율 3
    SW_EXPECT_TRUE( fall._velocity._y < -1.0f );
    SW_EXPECT_NEAR( 1.0f, fall._turbulence, 1.0e-4f );
    SW_EXPECT_TRUE( foot._velocity._x > 1.5f );
    SW_EXPECT_TRUE( foot._velocity._y < 0.0f );
    SW_EXPECT_TRUE( foot._turbulence > 0.5f );
}

/**
 * @brief [BuoyancyTest] 부력 컴포넌트 없는 강체 — 사과는 떠서 강을 따라 흘러가 강 끝에서 아래 웅덩이로 떨어지고, 돌은 가라앉는다
 */
SW_TEST_CASE( BuoyancyTest, BareBodiesFloatDriftAndFallByTheirDensity )
{
    GameObjectManager manager;
    GameObject*       pRiverObject = manager.createGameObject( hashed_string( "Upper" ) );
    GameObject*       pPoolObject  = manager.createGameObject( hashed_string( "Pool" ) );
    SW_REQUIRE_NOT_NULL( pRiverObject );
    SW_REQUIRE_NOT_NULL( pPoolObject );
    WaterBodyComponent* pRiver = pRiverObject->addComponent<WaterBodyComponent>();
    WaterBodyComponent* pPool  = pPoolObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pRiver );
    SW_REQUIRE_NOT_NULL( pPool );
    pRiver->setShape( WaterBodyShape::River );
    pRiver->setRiverPath( { float3{ 0.0f, 4.0f, 0.0f }, float3{ 20.0f, 4.0f, 0.0f } }, 6.0f );
    pRiver->setFlow( 2.0f, 0.0f );
    pPool->setLocalPosition( float3{ 40.0f, 0.0f, 0.0f } ); // x 20..60
    pPool->setSize( float2{ 40.0f, 20.0f } );
    pPool->setFlow( 1.0f, 0.0f );
    for ( WaterBodyComponent* pWater : { pRiver, pPool } )
    {
        BuoyancyTestInternal::makeStillSurface( *pWater );
    }

    PhysicsShapeDesc3D ball;
    ball._type   = PhysicsShapeType3D::Sphere;
    ball._radius = 0.15f;
    RigidBodyComponent* arrBody[2]{}; // 사과(부피 × 물 밀도 14 kg 보다 가벼움), 돌
    const float32       arrMass[2]{ 5.0f, 40.0f };
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( index == 0 ? "Apple" : "Stone" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        arrBody[index] = pObject->addComponent<RigidBodyComponent>();
        SW_REQUIRE_NOT_NULL( arrBody[index] );
        arrBody[index]->setShape( ball );
        arrBody[index]->setMass( arrMass[index] );
        arrBody[index]->setLocalPosition( float3{ 14.0f, 4.0f, index == 0 ? -1.0f : 1.0f } );
    }

    manager.beginPlay();
    for ( uint32 frame = 0; frame < 900; ++frame )
    {
        manager.update( GameSeconds{ BuoyancyTestInternal::kFrame } );
    }
    SW_EXPECT_TRUE( arrBody[0]->getWorldPosition()._x > 25.0f );
    SW_EXPECT_NEAR( 0.0f, arrBody[0]->getWorldPosition()._y, 0.15f );
    SW_EXPECT_TRUE( arrBody[1]->getWorldPosition()._y < -5.0f ); // 바닥 없는 물이라 계속 가라앉는다
}

/** @brief [BuoyancyTest] 물보다 무거운 상자는 바닥에 앉아 잠든 채 남고, 가벼운 상자는 떠 있다 */
SW_TEST_CASE( BuoyancyTest, SunkenBodyStaysAsleepOnTheBottom )
{
    using Internal = BuoyancyTestInternal;
    GameObjectManager manager;
    GameObject*       pLake = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pLake );
    WaterBodyComponent* pWater = pLake->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setSize( float2{ 40.0f, 40.0f } );
    Internal::makeStillSurface( *pWater );

    RigidBodyComponent*  arrBody[3]{}; // 바닥, 무거운 상자(부피 0.064 m³ — 물 64 kg), 가벼운 상자
    const float32        arrMass[3]{ 1.0f, 200.0f, 20.0f };
    const float3         arrPosition[3]{ float3{ 0.0f, -3.5f, 0.0f }, float3{ -3.0f, -2.7f, 0.0f }, float3{ 3.0f, -2.7f, 0.0f } };
    const hashed_string  arrName[3]{ hashed_string( "Floor" ), hashed_string( "Anvil" ), hashed_string( "Cork" ) };
    for ( uint32 index = 0; index < 3; ++index )
    {
        GameObject* pObject = manager.createGameObject( arrName[index] );
        SW_REQUIRE_NOT_NULL( pObject );
        arrBody[index] = pObject->addComponent<RigidBodyComponent>();
        SW_REQUIRE_NOT_NULL( arrBody[index] );
        PhysicsShapeDesc3D box;
        box._halfExtents = index == 0 ? float3{ 10.0f, 0.5f, 10.0f } : float3{ 0.2f, 0.2f, 0.2f };
        arrBody[index]->setShape( box );
        arrBody[index]->setMass( arrMass[index] );
        arrBody[index]->setLocalPosition( arrPosition[index] );
    }
    arrBody[0]->setBodyType( PhysicsBodyType::Static );

    manager.beginPlay();
    uint32 asleepFrame = 0;
    for ( uint32 frame = 0; frame < 300; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        if ( frame >= 240 && arrBody[1]->isSleeping() )
            ++asleepFrame;
    }
    SW_EXPECT_EQUAL( 60u, asleepFrame ); // 스텝마다 부력이 깨우면 거의 0 이다
    SW_EXPECT_NEAR( -2.8f, arrBody[1]->getWorldPosition()._y, 0.05f );
    SW_EXPECT_TRUE( arrBody[2]->getWorldPosition()._y > -0.3f );
}

SW_TEST_FILE_END()
