#include "pch.h"

#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Environment/Foliage/FoliageInfluencerComponent.h"
#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Environment/Sky/SkyGradient.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Field/WindComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Engine/Rendering/Graphics/Material/MaterialGlobals.h"

SW_TEST_FILE_BEGIN( TestSceneEnvironmentSubsystem )

using namespace sw;

namespace
{
    /** @struct MaterialGlobalsTestAccess @brief `MaterialGlobals` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialGlobalsTestAccess
    {
        static constexpr const utf8* kGetFoliageInfluencerKey = "getFoliageInfluencerKey";

        static const float4& getFoliageInfluencer( const MaterialGlobals& self, uint32 slot ) { return self._arrValue[test::ReflectedMethod<MaterialGlobal( uint32 )>::callStatic<MaterialGlobals>( kGetFoliageInfluencerKey, slot )]; }
    };
} // namespace

/**
 * @brief [SceneEnvironmentTest] 렌더러가 읽는 하늘 칸이 하늘 찾기와 같은 답을 낸다 — 하늘이 없으면 false, 활성 하늘이 있으면 그 값이다(에디터 정지 중에도 묻는 칸이라 새 값)
 */
SW_TEST_CASE( SceneEnvironmentTest, SkySlotMatchesTheComponentLookup )
{
    GameObjectManager                manager;
    const SceneEnvironmentSubsystem& environment = manager.getSubsystem<SceneEnvironmentSubsystem>();
    SkyGradient                      gradient;
    SW_EXPECT_FALSE( environment.tryGetSky( gradient ) );

    GameObject*   pObject = manager.createGameObject( hashed_string( "Sky" ) );
    SkyComponent* pSky    = pObject != nullptr ? pObject->addComponent<SkyComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pSky );
    pSky->setIntensity( 3.0f );

    SW_EXPECT_TRUE( environment.tryGetSky( gradient ) );
    SW_EXPECT_NEAR( 3.0f, gradient._intensity, 1.0e-6f );
}

/**
 * @brief [SceneEnvironmentTest] 렌더러가 읽는 안개가 안개 찾기와 같은 답을 낸다 — 안개가 없으면 false, 안개 컴포넌트가 있으면 그 값이다
 * @details 변이: `tryGetFog` 가 컴포넌트를 찾지 않으면 둘째 단언이 진다.
 */
SW_TEST_CASE( SceneEnvironmentTest, FogMatchesTheComponentLookup )
{
    GameObjectManager                manager;
    const SceneEnvironmentSubsystem& environment = manager.getSubsystem<SceneEnvironmentSubsystem>();
    FogSettings                      settings;
    SW_EXPECT_FALSE( environment.tryGetFog( float3{}, settings ) );

    GameObject*   pObject = manager.createGameObject( hashed_string( "Fog" ) );
    FogComponent* pFog    = pObject != nullptr ? pObject->addComponent<FogComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pFog );
    pFog->setDensity( 0.25f );

    SW_EXPECT_TRUE( environment.tryGetFog( float3{}, settings ) );
    SW_EXPECT_NEAR( 0.25f, settings._density, 1.0e-6f );
}

/**
 * @brief [SceneEnvironmentTest] 환경 시간은 씬이 도는 동안 흐르고 씬을 비우면 0 에서 다시 시작한다 — 모든 식생이 이 한 값을 읽는다(컴포넌트마다 따로 세지 않는다)
 */
SW_TEST_CASE( SceneEnvironmentTest, EnvironmentTimeFlowsWithTheScene )
{
    GameObjectManager          manager;
    SceneEnvironmentSubsystem& environment = manager.getSubsystem<SceneEnvironmentSubsystem>();
    SW_EXPECT_NEAR( 0.0f, environment.collectMaterialGlobals()._arrValue[MaterialGlobal::Environment]._w, 1.0e-6f );
    environment.update( GameSeconds{ 0.25f } );
    environment.update( GameSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 0.75f, environment.collectMaterialGlobals()._arrValue[MaterialGlobal::Environment]._w, 1.0e-6f );
    manager.clear( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_NEAR( 0.0f, environment.collectMaterialGlobals()._arrValue[MaterialGlobal::Environment]._w, 1.0e-6f );
}

/**
 * @brief [SceneEnvironmentTest] 전역 머티리얼 바람은 씬의 `WindComponent` 값이고, 없으면 0 이다 — 헤어 카드가 풀 · 천과 같은 바람을 읽는다
 */
SW_TEST_CASE( SceneEnvironmentTest, MaterialGlobalWindComesFromTheWindComponent )
{
    GameObjectManager          manager;
    SceneEnvironmentSubsystem& environment = manager.getSubsystem<SceneEnvironmentSubsystem>();
    SW_EXPECT_NEAR( 0.0f, environment.collectMaterialGlobals()._arrValue[MaterialGlobal::Wind]._w, 1.0e-6f );

    GameObject*    pObject = manager.createGameObject( hashed_string( "Wind" ) );
    WindComponent* pWind   = pObject != nullptr ? pObject->addComponent<WindComponent>() : nullptr;
    SW_EXPECT_TRUE( pWind != nullptr );
    if ( pWind == nullptr )
        return;
    pWind->setDirection( 0.0f );
    pWind->setStrength( 0.5f );
    pWind->setSpeed( 3.0f );
    const float4 wind = environment.collectMaterialGlobals()._arrValue[MaterialGlobal::Wind];
    SW_EXPECT_NEAR( 1.0f, wind._x, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, wind._y, 1.0e-5f );
    SW_EXPECT_NEAR( 3.0f, wind._z, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, wind._w, 1.0e-6f );
}

/**
 * @brief [SceneEnvironmentTest] 전역 머티리얼 값은 시점에 가까운 식생 눕히는 구부터 싣고 남은 칸은 반지름 0 이다 — 식생마다 다시 모으지 않는다
 */
SW_TEST_CASE( SceneEnvironmentTest, MaterialGlobalsCarryTheNearestFoliageInfluencers )
{
    GameObjectManager          manager;
    SceneEnvironmentSubsystem& environment = manager.getSubsystem<SceneEnvironmentSubsystem>();
    SW_EXPECT_NEAR( 0.0f, environment.collectMaterialGlobals().getFoliageInfluencer( 0 )._w, 1.0e-6f );

    // 먼 것부터 만든다. 상한보다 하나 많아 가장 먼 것 하나가 빠진다.
    const uint32 influencerCount = MaterialGlobals::kFoliageInfluencerCount + 1u;
    for ( uint32 index = influencerCount; index > 0; --index )
    {
        GameObject*                 pObject     = manager.createGameObject( hashed_string( "Influencer" ) );
        FoliageInfluencerComponent* pInfluencer = pObject != nullptr ? pObject->addComponent<FoliageInfluencerComponent>() : nullptr;
        SW_REQUIRE_NOT_NULL( pInfluencer );
        pInfluencer->setLocalPosition( float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        pInfluencer->setRadius( 0.5f );
    }
    manager.flushSceneTransforms();
    const MaterialGlobals globals = environment.collectMaterialGlobals();
    for ( uint32 slot = 0; slot < MaterialGlobals::kFoliageInfluencerCount; ++slot )
    {
        SW_EXPECT_NEAR( static_cast<float32>( slot + 1u ), MaterialGlobalsTestAccess::getFoliageInfluencer( globals, slot )._x, 1.0e-5f );
        SW_EXPECT_NEAR( 0.5f, MaterialGlobalsTestAccess::getFoliageInfluencer( globals, slot )._w, 1.0e-6f );
    }
}

/**
 * @brief [SceneEnvironmentTest] 표면 변형 값 칸 — 쓴 값을 읽고, 씬을 비우면 층이 없다
 */
SW_TEST_CASE( SceneEnvironmentTest, SurfaceDeformValueIsClearedWithTheScene )
{
    GameObjectManager          manager;
    SceneEnvironmentSubsystem& environment = manager.getSubsystem<SceneEnvironmentSubsystem>();
    SurfaceDeformBinding       binding;
    SW_EXPECT_FALSE( environment.tryGetSurfaceDeform( binding ) );

    SurfaceDeformLayer::Desc desc;
    desc._resolution = 16;
    desc._extent     = 1.0f;
    desc._depthRange = 0.1f;
    SurfaceDeformBinding written;
    written._pLayer      = make_shared<SurfaceDeformLayer>( desc, float2{} );
    written._frameSerial = 3;
    environment.setSurfaceDeform( written );
    SW_EXPECT_TRUE( environment.tryGetSurfaceDeform( binding ) );
    SW_EXPECT_TRUE( binding._pLayer == written._pLayer );
    SW_EXPECT_EQUAL( uint64{ 3 }, binding._frameSerial );

    manager.clear( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_FALSE( environment.tryGetSurfaceDeform( binding ) );
    SW_EXPECT_NULL( binding._pLayer.get() );
}

SW_TEST_FILE_END()
