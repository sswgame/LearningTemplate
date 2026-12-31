#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Rendering/Graphics/Material/CachedMaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Environment/Water/WaterWakeComponent.h"
#include "Engine/World/Environment/Water/WaterWaveMath.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Environment/Water/WaterBodyComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestWater )

// 물 — 거스트너 변위 · 노멀 · 수면 높이 질의(부력의 기반) · 호수 · 강 · 물속 판정. GPU 는 같은 식(gerstner_math.hlsli, 두 언어 공유 헤더)을 함께 컴파일한다.

using namespace sw;

namespace
{
    /** @struct WaterWaveMathTestAccess @brief `WaterWaveMath` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WaterWaveMathTestAccess
    {
        static constexpr const utf8* kComputeDisplacement = "computeDisplacement";

        template <typename... Args>
        static decltype( auto ) computeDisplacement( Args&&... args )
        {
            return test::ReflectedMethod<float3( const float2&, float32, float32, const float4( & )[WaterWaveMath::kMaxWaveCount] )>::callStatic<WaterWaveMath>( kComputeDisplacement, std::forward<Args>( args )... );
        }
    };

    struct WaterTestUtil
    {
        static constexpr float32 kGravity = 9.81f; ///< 테스트의 파도 분산 중력(m/s²) — 엔진 설정 표의 기본값과 같다

        /** @brief 수면 배치를 지었는지입니다(개발 구성 칸). */
        static bool hasSurface( const WaterBodyComponent& water ) { return WaterBodyComponentTestAccess::findSurfaceMesh( water ) != nullptr; }

        static void makeWaves( float4 ( &outArrWave )[WaterWaveMath::kMaxWaveCount] )
        {
            outArrWave[0] = GerstnerWave{ Radians::fromRadians( 0.3f ), 12.0f, 0.35f, 0.8f }.toVector();
            outArrWave[1] = GerstnerWave{ Radians::fromRadians( 2.1f ), 5.0f, 0.12f, 0.6f }.toVector();
            outArrWave[2] = GerstnerWave{ Radians::fromRadians( -1.0f ), 2.5f, 0.05f, 0.5f }.toVector();
            outArrWave[3] = float4{ 0.0f, 1.0f, 0.0f, 0.0f }; // 빈 칸
        }
    };

    /** @brief @p manager 에 한 변 @p count 개씩 20 m 간격으로 10 m 호수를 깝니다(파도 하나, 흐름 있음). 생성 순서로 담습니다. */
    void makeLakeGrid( GameObjectManager& manager, uint32 count, vector<WaterBodyComponent*>& outListWater )
    {
        outListWater.clear();
        for ( uint32 index = 0; index < count * count; ++index )
        {
            WaterBodyComponent* pWater = manager.createGameObject( hashed_string( "Lake" ) )->addComponent<WaterBodyComponent>();
            pWater->setLocalPosition( float3{ static_cast<float32>( index % count ) * 20.0f, 1.0f, static_cast<float32>( index / count ) * 20.0f } );
            pWater->setSize( float2{ 10.0f, 10.0f } );
            pWater->setWaves( {
                GerstnerWave{ Radians::fromRadians( 0.4f ), 8.0f, 0.2f, 0.5f }
            } );
            pWater->setFlow( 1.5f, 0.3f );
            pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
            WaterBodyComponentTestAccess::rebuildSurface( *pWater ); // 색인 항목도 지금 자리 · 크기로 고친다
            outListWater.push_back( pWater );
        }
    }
} // namespace

/**
 * @brief [WaterTest] 파도가 없으면 변위 0 · 노멀 위쪽이고, 사인 파도 하나(가파름 0)는 높이가 A sin(k x − ω t) 다
 */
SW_TEST_CASE( WaterTest, SingleSineWaveMatchesClosedForm )
{
    float4 arrWave[WaterWaveMath::kMaxWaveCount] = {};
    for ( float4& wave : arrWave )
    {
        wave = float4{ 0.0f, 1.0f, 0.0f, 0.0f };
    }
    const float3 still = WaterWaveMathTestAccess::computeDisplacement( float2{ 3.0f, 4.0f }, 2.0f, WaterTestUtil::kGravity, arrWave );
    SW_EXPECT_NEAR( 0.0f, still.getLength(), 1.0e-7f );
    SW_EXPECT_NEAR( 1.0f, WaterWaveMath::computeNormal( float2{ 3.0f, 4.0f }, 2.0f, WaterTestUtil::kGravity, arrWave )._y, 1.0e-7f );

    arrWave[0]                 = GerstnerWave{ Radians::fromRadians( 0.0f ), 10.0f, 0.5f, 0.0f }.toVector();
    const float32 waveNumber   = 6.28318530718f / 10.0f;
    const float32 angularSpeed = MathUtil::sqrt( WaterTestUtil::kGravity * waveNumber );
    for ( uint32 probe = 0; probe < 16; ++probe )
    {
        const float32 x            = static_cast<float32>( probe ) * 1.3f;
        const float32 time         = 0.7f + static_cast<float32>( probe ) * 0.1f;
        const float3  displacement = WaterWaveMathTestAccess::computeDisplacement( float2{ x, 5.0f }, time, WaterTestUtil::kGravity, arrWave );
        SW_EXPECT_NEAR( 0.5f * MathUtil::sin( waveNumber * x - angularSpeed * time ), displacement._y, 1.0e-5f );
        SW_EXPECT_NEAR( 0.0f, displacement._x, 1.0e-6f ); // 가파름 0 은 옆으로 옮기지 않는다
    }
}

/**
 * @brief [WaterTest] 수면 높이 질의는 그 자리로 옮겨 오는 원점을 찾는다 — 원점 + 수평 변위 = 질의 자리, 높이 = 그 원점의 변위 y
 */
SW_TEST_CASE( WaterTest, SurfaceHeightQueryInvertsHorizontalDisplacement )
{
    float4 arrWave[WaterWaveMath::kMaxWaveCount];
    WaterTestUtil::makeWaves( arrWave );
    float32 worstMiss{ 0.0f };
    for ( uint32 probe = 0; probe < 64; ++probe )
    {
        const uint32  probeRow = probe / 8;
        const float2  position{ -20.0f + static_cast<float32>( probe % 8 ) * 5.3f, -15.0f + static_cast<float32>( probeRow ) * 4.1f };
        const float32 time = 1.0f + static_cast<float32>( probe ) * 0.05f;
        float2        origin{};
        const float32 height       = WaterWaveMath::computeSurfaceHeight( position, time, WaterTestUtil::kGravity, arrWave, 8u, &origin );
        const float3  displacement = WaterWaveMathTestAccess::computeDisplacement( origin, time, WaterTestUtil::kGravity, arrWave );
        worstMiss                  = MathUtil::max( worstMiss, ( origin + float2{ displacement._x, displacement._z } - position ).getLength() );
        SW_EXPECT_NEAR( displacement._y, height, 1.0e-6f );
    }
    SW_EXPECT_TRUE( worstMiss < 1.0e-3f );
}

/**
 * @brief [WaterTest] 노멀은 옮겨 간 면의 접선 둘(유한 차분)에 수직이다
 */
SW_TEST_CASE( WaterTest, NormalIsPerpendicularToTheDisplacedSurface )
{
    float4 arrWave[WaterWaveMath::kMaxWaveCount];
    WaterTestUtil::makeWaves( arrWave );
    constexpr float32 kStep = 1.0e-2f;
    float32           worstDot{ 0.0f };
    for ( uint32 probe = 0; probe < 32; ++probe )
    {
        const float2  origin{ static_cast<float32>( probe ) * 0.77f, static_cast<float32>( probe ) * -0.41f };
        const float32 time    = 3.0f;
        auto          surface = [&]( const float2& point )
        {
            const float3 displacement = WaterWaveMathTestAccess::computeDisplacement( point, time, WaterTestUtil::kGravity, arrWave );
            return float3{ point._x + displacement._x, displacement._y, point._y + displacement._z };
        };
        const float3 tangentX = surface( origin + float2{ kStep, 0.0f } ) - surface( origin - float2{ kStep, 0.0f } );
        const float3 tangentZ = surface( origin + float2{ 0.0f, kStep } ) - surface( origin - float2{ 0.0f, kStep } );
        const float3 normal   = WaterWaveMath::computeNormal( origin, time, WaterTestUtil::kGravity, arrWave );
        worstDot              = MathUtil::max( worstDot, MathUtil::max( MathUtil::abs( normal.dot( tangentX.normalized() ) ), MathUtil::abs( normal.dot( tangentZ.normalized() ) ) ) );
    }
    SW_EXPECT_TRUE( worstDot < 2.0e-3f );
}

/**
 * @brief [WaterTest] 호수 컴포넌트 — 덮는 자리 · 수면 높이(오너 높이 + 파도) · 물속 판정과 깊이 · 물속 안개 찾기
 */
SW_TEST_CASE( WaterTest, LakeQueriesAndUnderwater )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    WaterBodyComponent* pWater = pObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setLocalPosition( float3{ 10.0f, 3.0f, -5.0f } );
    pWater->setSize( float2{ 20.0f, 10.0f } );
    pWater->setWaves( {
        GerstnerWave{ Radians::fromRadians( 0.4f ), 8.0f, 0.2f, 0.5f }
    } );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    pWater->setWaveTime( 1.5f );
    SW_EXPECT_TRUE( WaterTestUtil::hasSurface( *pWater ) );

    SW_EXPECT_TRUE( WaterBodyComponentTestAccess::containsPosition( *pWater, 19.0f, -1.0f ) );
    SW_EXPECT_FALSE( WaterBodyComponentTestAccess::containsPosition( *pWater, 21.0f, -1.0f ) );
    float32 height{ 0.0f };
    SW_REQUIRE_TRUE( WaterBodyComponentTestAccess::tryComputeSurfaceHeight( *pWater, 12.0f, -4.0f, height ) );
    float4 arrWave[WaterWaveMath::kMaxWaveCount];
    WaterBodyComponentTestAccess::getWaveVectors( *pWater, arrWave );
    SW_EXPECT_NEAR( 3.0f + WaterWaveMath::computeSurfaceHeight( float2{ 12.0f, -4.0f }, 1.5f, WaterTestUtil::kGravity, arrWave ), height, 1.0e-5f );

    float32 depth{ 0.0f };
    SW_EXPECT_TRUE( WaterBodyComponentTestAccess::isUnderwater( *pWater, float3{ 12.0f, 1.0f, -4.0f }, depth ) );
    SW_EXPECT_NEAR( height - 1.0f, depth, 1.0e-5f );
    SW_EXPECT_FALSE( WaterBodyComponentTestAccess::isUnderwater( *pWater, float3{ 12.0f, 4.0f, -4.0f }, depth ) );
    FogSettings fog;
    SW_EXPECT_TRUE( WaterBodyComponent::tryGetUnderwaterFog( manager, float3{ 12.0f, 1.0f, -4.0f }, fog ) );
    SW_EXPECT_NEAR( 0.0331f, fog._color._y, 1.0e-4f ); // 적은 sRGB 0.2 가 선형으로 풀려 안개 패스로 간다
    SW_EXPECT_NEAR( 0.0f, fog._heightFalloff, 1.0e-6f );
    SW_EXPECT_TRUE( fog._bUnderwater );
    SW_EXPECT_FALSE( WaterBodyComponent::tryGetUnderwaterFog( manager, float3{ 50.0f, 1.0f, -4.0f }, fog ) );
    SW_EXPECT_TRUE( WaterBodyComponent::findWaterAt( manager, 12.0f, -4.0f ) == pWater );
}

/**
 * @brief [WaterTest] 장애물 둘레의 흐름 — 면에서는 접선만 남고, 멀리서는 그대로이며, 흐름을 따라간 점은 벽을 뚫지 않고 돌아 지나간다
 */
SW_TEST_CASE( WaterTest, CurrentGoesAroundObstacles )
{
    GameObjectManager   manager;
    WaterBodyComponent* pWater = manager.createGameObject( hashed_string( "Lake" ) )->addComponent<WaterBodyComponent>();
    pWater->setLocalPosition( float3{ 100.0f, 0.0f, 50.0f } );
    pWater->setSize( float2{ 40.0f, 20.0f } );
    pWater->setFlow( 1.0f, 0.0f );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    const auto getFlowAt = [pWater]( const float2& local )
    {
        float3 velocity{};
        SW_EXPECT_TRUE( pWater->tryComputeFlowVelocity( 100.0f + local._x, 50.0f + local._y, velocity ) );
        return float2{ velocity._x, velocity._z };
    };

    // 기둥: 면 바로 밖에서 법선 성분이 없고, 옆구리는 막히지 않은 물보다 빠르며, 영향 밖과 기둥 속은 각각 그대로 · 0 이다.
    WaterBodyComponentTestAccess::setFlowObstacle( *pWater, WaterFlowObstacle{ float2{}, float2{}, 2.0f } );
    constexpr uint32 kProbeCount = 12;
    for ( uint32 probe = 0; probe < kProbeCount; ++probe )
    {
        const float32 angle = MathUtil::kTwoPi * static_cast<float32>( probe ) / static_cast<float32>( kProbeCount );
        const float2  normal{ MathUtil::cos( angle ), MathUtil::sin( angle ) };
        SW_EXPECT_NEAR( 0.0f, getFlowAt( normal * 2.001f ).dot( normal ), 2.0e-3f );
    }
    SW_EXPECT_TRUE( getFlowAt( float2{ 0.0f, 2.1f } )._x > 1.5f );
    SW_EXPECT_NEAR( 1.0f, getFlowAt( float2{ 0.0f, 4.5f } )._x, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, getFlowAt( float2{ 0.0f, 1.0f } ).getLength(), 1.0e-6f );

    // 물길을 가로막은 벽: 상류의 점이 벽 끝을 돌아 하류로 간다. 둑에 붙은 벽(한 끝이 물 밖)은 물이 모두 열린 끝으로 돈다.
    const auto driftPast = [&getFlowAt]( float2 local, float32& outClosest, const WaterFlowObstacle& wall )
    {
        constexpr float32 kStep      = 0.02f;
        constexpr uint32  kStepCount = 4000;
        outClosest                   = MathUtil::kMaxFloat;
        for ( uint32 step = 0; step < kStepCount && local._x < 8.0f; ++step )
        {
            const float2 middle = local + getFlowAt( local ) * ( 0.5f * kStep );
            local               = local + getFlowAt( middle ) * kStep;
            outClosest          = MathUtil::min( outClosest, MathUtil::sqrt( float2::getDistanceSquaredToSegment( local, wall._start, wall._end ) ) );
        }
        return local;
    };
    float32                 closest{ 0.0f };
    const WaterFlowObstacle freeWall{
        float2{0.0f, -3.0f},
        float2{0.0f,  3.0f},
        0.25f
    };
    WaterBodyComponentTestAccess::setFlowObstacle( *pWater, freeWall );
    SW_EXPECT_TRUE( driftPast( float2{ -8.0f, 0.5f }, closest, freeWall )._x >= 8.0f );
    SW_EXPECT_TRUE( closest > freeWall._radius );
    const WaterFlowObstacle bankWall{
        float2{0.0f, -11.0f},
        float2{0.0f,  -4.0f},
        0.25f
    };
    WaterBodyComponentTestAccess::setFlowObstacle( *pWater, bankWall );
    SW_EXPECT_TRUE( driftPast( float2{ -8.0f, -8.0f }, closest, bankWall )._x >= 8.0f );
    SW_EXPECT_TRUE( closest > bankWall._radius );
}

/** @brief [WaterTest] 겹친 물(위 · 아래)은 점 위의 가장 낮은 수면을 고른다 — 예전에는 높이를 보지 않고 첫 물을 골랐다 */
SW_TEST_CASE( WaterTest, StackedWatersChooseByHeight )
{
    GameObjectManager   manager;
    WaterBodyComponent* pUpper = manager.createGameObject( hashed_string( "Upper" ) )->addComponent<WaterBodyComponent>();
    WaterBodyComponent* pLower = manager.createGameObject( hashed_string( "Lower" ) )->addComponent<WaterBodyComponent>();
    pUpper->setLocalPosition( float3{ 0.0f, 10.0f, 0.0f } );
    pUpper->setSize( float2{ 10.0f, 10.0f } );
    WaterBodyComponentTestAccess::rebuildSurface( *pUpper );
    pLower->setSize( float2{ 10.0f, 10.0f } );
    WaterBodyComponentTestAccess::rebuildSurface( *pLower );

    float32 height{ 0.0f };
    float3  flow{};
    SW_EXPECT_TRUE( WaterBodyComponent::findSurfaceAt( manager, float3{ 1.0f, -1.0f, 1.0f }, height, flow ) == pLower );
    SW_EXPECT_TRUE( WaterBodyComponent::findSurfaceAt( manager, float3{ 1.0f, 9.0f, 1.0f }, height, flow ) == pUpper );
    SW_EXPECT_TRUE( WaterBodyComponent::findSurfaceAt( manager, float3{ 1.0f, 20.0f, 1.0f }, height, flow ) == pUpper );
    SW_EXPECT_NEAR( 10.0f, height, 1.0e-5f );
}

/**
 * @brief [WaterTest] 바다 — 크기 밖 먼 자리도 덮고, 같은 자리의 호수가 이기며, 그리는 격자 자리는 가장 거친 셀의 배수로 시점을 따른다
 */
SW_TEST_CASE( WaterTest, OceanCoversEverywhereAndLakesWin )
{
    GameObjectManager   manager;
    WaterBodyComponent* pLake = manager.createGameObject( hashed_string( "Lake" ) )->addComponent<WaterBodyComponent>();
    pLake->setLocalPosition( float3{ 0.0f, 5.0f, 0.0f } );
    pLake->setSize( float2{ 10.0f, 10.0f } );
    pLake->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pLake );
    WaterBodyComponent* pOcean = manager.createGameObject( hashed_string( "Sea" ) )->addComponent<WaterBodyComponent>();
    pOcean->setShape( WaterBodyShape::Ocean );
    pOcean->setSize( float2{ 256.0f, 256.0f } );
    pOcean->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pOcean );

    SW_EXPECT_TRUE( WaterBodyComponentTestAccess::containsPosition( *pOcean, 100000.0f, -100000.0f ) );
    SW_EXPECT_TRUE( WaterBodyComponent::findWaterAt( manager, 100000.0f, -100000.0f ) == pOcean );
    SW_EXPECT_TRUE( WaterBodyComponent::findWaterAt( manager, 1.0f, 1.0f ) == pLake );
    float32 height{ 0.0f };
    float3  flow{};
    SW_EXPECT_TRUE( WaterBodyComponent::findSurfaceAt( manager, float3{ 1.0f, 0.0f, 1.0f }, height, flow ) == pLake );
    SW_EXPECT_NEAR( 5.0f, height, 1.0e-5f );
    float32 depth{ 0.0f };
    SW_EXPECT_TRUE( WaterBodyComponent::findUnderwaterAt( manager, float3{ 500.0f, -2.0f, 500.0f }, depth ) == pOcean );
    SW_EXPECT_NEAR( 2.0f, depth, 1.0e-5f );

    // 기본 셀 1 m · 반 폭 128 m: 안쪽 32 m 가 두 배씩 커져 3 단, 가장 거친 셀은 4 m
    SW_EXPECT_EQUAL( 3u, WaterBodyComponent::computeOceanLevelCount( 128.0f, 1.0f ) );
    const float3 center = WaterBodyComponentTestAccess::computeOceanCenter( *pOcean, float3{ 10.5f, 30.0f, -3.0f } );
    SW_EXPECT_NEAR( 8.0f, center._x, 1.0e-5f );
    SW_EXPECT_NEAR( -4.0f, center._z, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, center._y, 1.0e-5f );
}

/**
 * @brief [WaterTest] 강 — 경로 띠 안만 덮고, 기준 높이는 경로 점 높이를 따라 보간된다(파도 없이)
 */
SW_TEST_CASE( WaterTest, RiverFollowsItsPath )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "River" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    WaterBodyComponent* pWater = pObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setShape( WaterBodyShape::River );
    pWater->setRiverPath( {
                              float3{ 0.0f, 4.0f,  0.0f},
                              float3{20.0f, 2.0f,  0.0f},
                              float3{20.0f, 0.0f, 20.0f}
    },
                          4.0f );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    SW_EXPECT_TRUE( WaterTestUtil::hasSurface( *pWater ) );

    float32 height{ 0.0f };
    SW_REQUIRE_TRUE( WaterBodyComponentTestAccess::tryComputeSurfaceHeight( *pWater, 10.0f, 1.5f, height ) );
    SW_EXPECT_NEAR( 3.0f, height, 1.0e-5f );
    SW_REQUIRE_TRUE( WaterBodyComponentTestAccess::tryComputeSurfaceHeight( *pWater, 21.0f, 10.0f, height ) );
    SW_EXPECT_NEAR( 1.0f, height, 1.0e-5f );
    SW_EXPECT_FALSE( WaterBodyComponentTestAccess::tryComputeSurfaceHeight( *pWater, 10.0f, 3.0f, height ) ); // 반폭 2 밖
    SW_EXPECT_FALSE( WaterBodyComponentTestAccess::containsPosition( *pWater, 10.0f, 10.0f ) );
}

/**
 * @brief [WaterTest] 흐름 — 강은 가장 가까운 구간의 진행 방향(첫 점 → 끝 점)으로, 호수는 흐름 방향으로 흐름 속도만큼 흐르고, 덮지 않는 자리는 값이 없다
 */
SW_TEST_CASE( WaterTest, FlowFollowsRiverPathAndLakeDirection )
{
    GameObjectManager manager;
    GameObject*       pRiverObject = manager.createGameObject( hashed_string( "River" ) );
    GameObject*       pLakeObject  = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pRiverObject );
    SW_REQUIRE_NOT_NULL( pLakeObject );
    WaterBodyComponent* pRiver = pRiverObject->addComponent<WaterBodyComponent>();
    WaterBodyComponent* pLake  = pLakeObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pRiver );
    SW_REQUIRE_NOT_NULL( pLake );
    pRiver->setShape( WaterBodyShape::River );
    pRiver->setRiverPath( {
                              float3{ 0.0f, 0.0f,  0.0f},
                              float3{20.0f, 0.0f,  0.0f},
                              float3{20.0f, 0.0f, 20.0f}
    },
                          4.0f );
    pRiver->setFlow( 1.5f, 0.0f );
    pRiver->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pRiver );
    pLake->setLocalPosition( float3{ 100.0f, 0.0f, 0.0f } );
    pLake->setSize( float2{ 10.0f, 10.0f } );
    pLake->setFlow( 2.0f, 0.5f * MathUtil::kPi ); // +z 쪽
    pLake->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pLake );

    float3 flow{};
    SW_REQUIRE_TRUE( pRiver->tryComputeFlowVelocity( 10.0f, 1.0f, flow ) );
    SW_EXPECT_NEAR( 1.5f, flow._x, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, flow._z, 1.0e-5f );
    SW_REQUIRE_TRUE( pRiver->tryComputeFlowVelocity( 21.0f, 12.0f, flow ) );
    SW_EXPECT_NEAR( 0.0f, flow._x, 1.0e-5f );
    SW_EXPECT_NEAR( 1.5f, flow._z, 1.0e-5f );
    // 꺾인 점 바깥은 두 구간이 같은 거리다 — 평균 방향이라야 상류 방향(+x)만 남아 물체가 강 밖으로 밀리지 않는다.
    SW_REQUIRE_TRUE( pRiver->tryComputeFlowVelocity( 20.5f, -0.5f, flow ) );
    SW_EXPECT_NEAR( 1.5f * 0.7071068f, flow._x, 1.0e-4f );
    SW_EXPECT_NEAR( 1.5f * 0.7071068f, flow._z, 1.0e-4f );
    SW_EXPECT_FALSE( pRiver->tryComputeFlowVelocity( 10.0f, 10.0f, flow ) );
    // 띠는 양 끝에서 끝난다 — 끝 너머는 물이 아니다(폭포 아래 웅덩이를 위쪽 강이 덮지 않는다).
    SW_EXPECT_FALSE( pRiver->tryComputeFlowVelocity( -0.5f, 0.0f, flow ) );
    SW_EXPECT_FALSE( pRiver->tryComputeFlowVelocity( 20.0f, 20.5f, flow ) );

    SW_REQUIRE_TRUE( pLake->tryComputeFlowVelocity( 102.0f, 3.0f, flow ) );
    SW_EXPECT_NEAR( 0.0f, flow._x, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, flow._y, 1.0e-5f );
    SW_EXPECT_NEAR( 2.0f, flow._z, 1.0e-5f );
    SW_EXPECT_FALSE( pLake->tryComputeFlowVelocity( 120.0f, 0.0f, flow ) );
}

/**
 * @brief [WaterTest] 진폭 배율 — 셰이더에 싣는 파도 값과 수면 질의가 같은 배율을 본다(배율 3 이면 진폭 3 배인 파도와 같은 수면), 음수는 0(잔잔한 수면)이다
 */
SW_TEST_CASE( WaterTest, WaveAmplitudeScaleReachesShaderValuesAndQueries )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sea" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    WaterBodyComponent* pWater = pObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setSize( float2{ 40.0f, 40.0f } );
    pWater->setWaves( {
        GerstnerWave{ Radians::fromRadians( 0.3f ), 10.0f, 0.2f, 0.4f }
    } );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    pWater->setWaveTime( 0.7f );

    pWater->setWaveAmplitudeScale( 3.0f );
    float4 arrWave[WaterWaveMath::kMaxWaveCount];
    WaterBodyComponentTestAccess::getWaveVectors( *pWater, arrWave );
    SW_EXPECT_NEAR( 0.6f, arrWave[0]._z, 1.0e-6f );

    float4 arrExpected[WaterWaveMath::kMaxWaveCount];
    for ( float4& wave : arrExpected )
    {
        wave = float4{ 0.0f, 1.0f, 0.0f, 0.0f };
    }
    arrExpected[0] = GerstnerWave{ Radians::fromRadians( 0.3f ), 10.0f, 0.6f, 0.4f }.toVector();
    float32 height{ 0.0f };
    SW_REQUIRE_TRUE( WaterBodyComponentTestAccess::tryComputeSurfaceHeight( *pWater, 3.0f, -2.0f, height ) );
    SW_EXPECT_NEAR( WaterWaveMath::computeSurfaceHeight( float2{ 3.0f, -2.0f }, 0.7f, WaterTestUtil::kGravity, arrExpected ), height, 1.0e-5f );

    pWater->setWaveAmplitudeScale( -1.0f );
    SW_REQUIRE_TRUE( WaterBodyComponentTestAccess::tryComputeSurfaceHeight( *pWater, 3.0f, -2.0f, height ) );
    SW_EXPECT_NEAR( 0.0f, height, 1.0e-6f );
}

/**
 * @brief [WaterTest] 색 · 파도 · 안개 값을 고치면 수면 배치를 다시 짓지 않고, 격자 셀 크기를 고치면 다시 짓는다
 * @details 변이: 모든 속성에서 다시 지으면 앞의 단언이, 모양 칸을 값 목록에 넣으면 뒤의 단언이 진다. 배치를 빼고 넣으면 레지스트리의 집합 세대가 오른다.
 */
SW_TEST_CASE( WaterTest, ShadingPropertyKeepsSurface )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    WaterBodyComponent* pWater = pObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setSize( float2{ 8.0f, 8.0f } );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    SW_REQUIRE_TRUE( WaterTestUtil::hasSurface( *pWater ) );

    const uint64 generation = manager.getPrimitiveRegistry().getSetGeneration();
    for ( const utf8* pName : { "_shallowColor", "_deepDepth", "_listWave", "_fogDensity" } )
    {
        pWater->onPropertyChanged( PropertyName::fromData( hashed_string( pName ) ) );
    }
    SW_EXPECT_EQUAL( generation, manager.getPrimitiveRegistry().getSetGeneration() );

    pWater->onPropertyChanged( PropertyName::fromData( hashed_string( "_cellSize" ) ) );
    WaterBodyComponentTestAccess::finishSurfaceBuild( *pWater );
    SW_EXPECT_TRUE( manager.getPrimitiveRegistry().getSetGeneration() != generation );
    SW_EXPECT_TRUE( WaterTestUtil::hasSurface( *pWater ) );
}

/**
 * @brief [WaterTest] 흐름 세터는 틱을 기다리지 않고 셰이더 값(`_waveParams`)을 쓴다(일시 정지 · 에디터)
 * @details 변이: `setFlow` 가 값을 싣지 않으면 세터 전후의 `_waveParams` 가 같다.
 */
SW_TEST_CASE( WaterTest, SetFlowReachesShaderValuesImmediately )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    WaterBodyComponent* pWater = pObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    const shared_ptr<MaterialInstance>& instance = test::ReflectedFieldRead::readReference<CachedMaterialInstance>( *pWater, "_material" ).getInstance();
    SW_REQUIRE_TRUE( instance != nullptr );

    const hashed_string name( "_waveParams" );
    string              before;
    string              afterSetFlow;
    string              afterFullWrite;
    SW_REQUIRE_TRUE( instance->tryGetParameter( name, before ) );
    pWater->setFlow( 2.0f, 0.5f * MathUtil::kPi );
    SW_REQUIRE_TRUE( instance->tryGetParameter( name, afterSetFlow ) );
    pWater->setWaveTime( pWater->getWaveTime() ); // 모든 값을 다시 싣는 길
    SW_REQUIRE_TRUE( instance->tryGetParameter( name, afterFullWrite ) );
    SW_EXPECT_TRUE( before != afterSetFlow );
    SW_EXPECT_TRUE( afterFullWrite == afterSetFlow );
}

/**
 * @brief [WaterTest] 물가 원은 셰이더 값(`_shore0`)에 실리고 원점 이동을 따라가며, 빈 목록이면 0 으로 돌아온다
 */
SW_TEST_CASE( WaterTest, ShoreCirclesReachShaderValues )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sea" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    WaterBodyComponent* pWater = pObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    const shared_ptr<MaterialInstance>& instance = test::ReflectedFieldRead::readReference<CachedMaterialInstance>( *pWater, "_material" ).getInstance();
    SW_REQUIRE_TRUE( instance != nullptr );

    const hashed_string name( "_shore0" );
    string              empty;
    string              placed;
    string              shifted;
    string              cleared;
    SW_REQUIRE_TRUE( instance->tryGetParameter( name, empty ) );
    pWater->setShoreCircle( {
        float4{ -30.0f, 0.0f, 14.0f, 0.5f }
    } );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<uint32>( *pWater, "_shoreCircleCount" ) == 1 );
    SW_REQUIRE_TRUE( instance->tryGetParameter( name, placed ) );
    pWater->onWorldOriginShifted( float3{ 100.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( instance->tryGetParameter( name, shifted ) );
    pWater->setShoreCircle( {} );
    SW_REQUIRE_TRUE( instance->tryGetParameter( name, cleared ) );
    SW_EXPECT_TRUE( placed != empty );
    SW_EXPECT_TRUE( shifted != placed );
    SW_EXPECT_TRUE( cleared == empty );
}

/**
 * @brief [WaterTest] 물이 색인 층의 최소 수(8)를 넘으면 위치 질의가 격자로 고른다 — 고른 물 · 빈 자리 · 꺼진 물 · 높이와 흐름을 한 번에 묻는 값이 따로 묻는 값과 같다
 */
SW_TEST_CASE( WaterTest, IndexedLookupMatchesEachLake )
{
    GameObjectManager           manager;
    vector<WaterBodyComponent*> listWater;
    makeLakeGrid( manager, 3, listWater );
    for ( uint32 index = 0; index < listWater.size(); ++index )
    {
        const float32 x = static_cast<float32>( index % 3 ) * 20.0f + 3.0f;
        const float32 z = static_cast<float32>( index / 3 ) * 20.0f - 2.0f;
        SW_EXPECT_TRUE( WaterBodyComponent::findWaterAt( manager, x, z ) == listWater[index] );
        float32 height{ 0.0f };
        float3  flow{};
        SW_REQUIRE_TRUE( WaterBodyComponent::findSurfaceAt( manager, float3{ x, 0.0f, z }, height, flow ) == listWater[index] );
        float32 expectedHeight{ 0.0f };
        float3  expectedFlow{};
        SW_REQUIRE_TRUE( WaterBodyComponentTestAccess::tryComputeSurfaceHeight( *listWater[index], x, z, expectedHeight ) );
        SW_REQUIRE_TRUE( listWater[index]->tryComputeFlowVelocity( x, z, expectedFlow ) );
        SW_EXPECT_NEAR( expectedHeight, height, 1.0e-6f );
        SW_EXPECT_NEAR( 0.0f, ( expectedFlow - flow ).getLength(), 1.0e-6f );
    }
    SW_EXPECT_TRUE( WaterBodyComponent::findWaterAt( manager, 10.0f, 10.0f ) == nullptr ); // 호수 사이
    FogSettings fog;
    SW_EXPECT_TRUE( WaterBodyComponent::tryGetUnderwaterFog( manager, float3{ 40.0f, 0.0f, 40.0f }, fog ) );

    // 꺼진 물은 질의에 들지 않는다(꺼진 액터처럼 판정에서 빠진다).
    listWater[4]->getOwner().setActive( false );
    SW_EXPECT_TRUE( WaterBodyComponent::findWaterAt( manager, 20.0f, 20.0f ) == nullptr );
    listWater[4]->getOwner().setActive( true );
    SW_EXPECT_TRUE( WaterBodyComponent::findWaterAt( manager, 20.0f, 20.0f ) == listWater[4] );
}

/**
 * @brief [WaterTest] 호수 256 개에서 위치 질의(`findWaterAt`) 10 만 번의 총 시간입니다(격자 색인 측정 — 판정은 통합이 한다).
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=WaterTest.FindWaterAtBench` 5 번, 로그(`WaterTest.FindWaterAtBench`) 값의 중앙값. 견줄 값은 이 갈래 전 커밋의 목록 훑기다.
 */
SW_TEST_CASE( WaterTest, FindWaterAtBench, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다" )
{
    GameObjectManager           manager;
    vector<WaterBodyComponent*> listWater;
    makeLakeGrid( manager, 16, listWater );
    constexpr uint32 kQueryCount = 100000;
    uint32           found       = 0;
    const Stopwatch  watch;
    for ( uint32 query = 0; query < kQueryCount; ++query )
    {
        const float32 x = static_cast<float32>( query % 331 ) * 0.97f;
        const float32 z = static_cast<float32>( query % 313 ) * 1.03f;
        found += WaterBodyComponent::findWaterAt( manager, x, z ) != nullptr ? 1u : 0u;
    }
    const int64 nanos = watch.getElapsed().toNanoseconds();
    SW_EXPECT_TRUE( found > 0u );
    SW_LOG_INFO_ID( "WaterTest.FindWaterAtBench", "findWaterAt over %# lakes: %# queries, %# hits, total %# ns", static_cast<uint32>( listWater.size() ), kQueryCount, found, nanos );
}

/**
 * @brief [WaterTest] 머티리얼은 필수 칸이다. 빈 칸을 읽으면 엔진 기본 물 머티리얼로 채우지 않고 읽기가 실패한다.
 *        코드로 붙인 물은 칸을 채우기 전까지 플레이 시작 검사에 걸린다
 */
SW_TEST_CASE( WaterTest, EmptyMaterialIsAReadError )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    static constexpr const utf8* kEmpty = R"(<GameObject _schemaVersion="0" _name="Lake" _bActive="true"><_listComponent>)"
                                          R"(<WaterBodyComponent _componentName="WaterBodyComponent" _materialPath=""/>)"
                                          R"(</_listComponent></GameObject>)";
    SW_EXPECT_FALSE( ObjectStateSerializer::load( pObject, kEmpty, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );

    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" );
    WaterBodyComponent* pWater = manager.createGameObject( hashed_string( "Pond" ) )->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    SW_EXPECT_EQUAL( 1u, ObjectValidation::reportEmptyRequired( *pWater ) );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    SW_EXPECT_EQUAL( 0u, ObjectValidation::reportEmptyRequired( *pWater ) );
}

/** @brief [WaterTest] 항적 원천은 물의 수면 가까이에 있을 때만 그리기 값을 낸다. 물 밖 · 물에서 뜬 자리는 내지 않는다 */
SW_TEST_CASE( WaterTest, WakeSourceNeedsTheSurfaceNearby )
{
    GameObjectManager   manager;
    WaterBodyComponent* pLake = manager.createGameObject( hashed_string( "Lake" ) )->addComponent<WaterBodyComponent>();
    pLake->setLocalPosition( float3{ 0.0f, 5.0f, 0.0f } );
    pLake->setSize( float2{ 10.0f, 10.0f } );
    pLake->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pLake );
    GameObject*         pShip = manager.createGameObject( hashed_string( "Ship" ) );
    SceneComponent*     pRoot = pShip->addComponent<SceneComponent>();
    WaterWakeComponent* pWake = pShip->addComponent<WaterWakeComponent>();
    SW_REQUIRE_NOT_NULL( pRoot );
    SW_REQUIRE_NOT_NULL( pWake );

    vector<WaterWakeDrawData> listSource;
    pRoot->setLocalPosition( float3{ 1.0f, 5.3f, 1.0f } );
    WaterWakeComponent::collectDrawData( manager, listSource );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSource.size() );
    SW_EXPECT_NEAR( 5.3f, listSource[0]._position._y, 1.0e-5f );
    pWake->setActive( false );
    WaterWakeComponent::collectDrawData( manager, listSource );
    SW_EXPECT_TRUE( listSource.empty() );
    pWake->setActive( true );

    pRoot->setLocalPosition( float3{ 1.0f, 8.0f, 1.0f } ); // 수면에서 3 m 떴다
    WaterWakeComponent::collectDrawData( manager, listSource );
    SW_EXPECT_TRUE( listSource.empty() );
    pRoot->setLocalPosition( float3{ 50.0f, 5.0f, 1.0f } ); // 호수 밖
    WaterWakeComponent::collectDrawData( manager, listSource );
    SW_EXPECT_TRUE( listSource.empty() );
}

SW_TEST_FILE_END()
