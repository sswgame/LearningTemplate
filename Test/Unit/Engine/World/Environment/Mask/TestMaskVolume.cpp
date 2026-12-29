#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Environment/Water/WaterBodyComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMaskVolume )

// 마스크 볼륨 — 게임 질의(채널 · 모양 · 붙은 오브젝트의 회전 · 배율), GPU 원소, 물속 판정 · 식생 배치가 볼륨을 따르는지.

using namespace sw;

namespace
{
    /** @struct MaskVolumeComponentTestAccess @brief `MaskVolumeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaskVolumeComponentTestAccess
    {
        static constexpr const utf8* kContainsPoint = "containsPoint";

        static bool containsPoint( const MaskVolumeComponent& self, const float3& worldPosition ) { return test::ReflectedMethod<bool( const float3& )>::call( self, kContainsPoint, worldPosition ); }
    };

    struct MaskVolumeTestUtil
    {
        static MaskVolumeComponent* addMask( GameObjectManager& manager, const VolumeShape& shape, MaskChannel channels, const float3& position )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "Mask" ) );
            if ( pObject == nullptr )
                return nullptr;
            MaskVolumeComponent* pMask = pObject->addComponent<MaskVolumeComponent>();
            if ( pMask == nullptr )
                return nullptr;
            pMask->setVolume( shape );
            pMask->setChannels( channels );
            pMask->setLocalPosition( position );
            return pMask;
        }
    };
} // namespace

/**
 * @brief [MaskVolumeTest] 상자는 컴포넌트의 회전 · 배율을 따른다 — 요 90° 면 로컬 z(긴 축)가 월드 x 가 되고, x 배율 2 면 덮는 폭이 두 배다
 */
SW_TEST_CASE( MaskVolumeTest, BoxFollowsComponentTransform )
{
    GameObjectManager    manager;
    MaskVolumeComponent* pMask = MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 1.0f, 0.5f, 3.0f } ), MaskChannel::WaterSurface, float3{ 10.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pMask );

    SW_EXPECT_TRUE( MaskVolumeComponentTestAccess::containsPoint( *pMask, float3{ 10.0f, 0.0f, 2.5f } ) );
    SW_EXPECT_FALSE( MaskVolumeComponentTestAccess::containsPoint( *pMask, float3{ 12.5f, 0.0f, 0.0f } ) );
    SW_EXPECT_FALSE( MaskVolumeComponentTestAccess::containsPoint( *pMask, float3{ 10.0f, 0.6f, 0.0f } ) );

    pMask->setLocalRotation( float3{ 0.0f, MathUtil::kHalfPi, 0.0f } );
    SW_EXPECT_TRUE( MaskVolumeComponentTestAccess::containsPoint( *pMask, float3{ 12.5f, 0.0f, 0.0f } ) );
    SW_EXPECT_FALSE( MaskVolumeComponentTestAccess::containsPoint( *pMask, float3{ 10.0f, 0.0f, 2.5f } ) );

    pMask->setLocalRotation( float3{} );
    pMask->setLocalScale( float3{ 2.0f, 1.0f, 1.0f } );
    SW_EXPECT_TRUE( MaskVolumeComponentTestAccess::containsPoint( *pMask, float3{ 11.5f, 0.0f, 0.0f } ) );
    SW_EXPECT_FALSE( MaskVolumeComponentTestAccess::containsPoint( *pMask, float3{ 12.5f, 0.0f, 0.0f } ) );
}

/**
 * @brief [MaskVolumeTest] 질의는 덮는 볼륨의 채널을 합친다 — 구 · 무한 모양, 채널 없는 볼륨 · 크기 0 모양은 아무것도 가리지 않는다
 */
SW_TEST_CASE( MaskVolumeTest, ChannelsCombineAcrossShapes )
{
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeSphere( 2.0f ), MaskChannel::Precipitation, float3{ 0.0f, 0.0f, 0.0f } ) );
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 1.0f, 1.0f, 1.0f } ), MaskChannel::Placement | MaskChannel::Decal, float3{ 1.5f, 0.0f, 0.0f } ) );
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 9.0f, 9.0f, 9.0f } ), MaskChannel::None, float3{} ) );
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeSphere( 0.0f ), MaskChannel::WaterSurface, float3{} ) );

    SW_EXPECT_TRUE( MaskVolumeComponent::findChannelsAt( manager, float3{ 0.0f, 1.9f, 0.0f } ) == MaskChannel::Precipitation );
    SW_EXPECT_TRUE( MaskVolumeComponent::findChannelsAt( manager, float3{ 1.5f, 0.5f, 0.0f } ) == ( MaskChannel::Precipitation | MaskChannel::Placement | MaskChannel::Decal ) );
    SW_EXPECT_TRUE( MaskVolumeComponent::findChannelsAt( manager, float3{ 2.4f, 0.0f, 0.0f } ) == ( MaskChannel::Placement | MaskChannel::Decal ) );
    SW_EXPECT_TRUE( MaskVolumeComponent::findChannelsAt( manager, float3{ 0.0f, 3.0f, 0.0f } ) == MaskChannel::None );

    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeUnbound(), MaskChannel::VolumetricFog, float3{} ) );
    SW_EXPECT_TRUE( MaskVolumeComponent::findChannelsAt( manager, float3{ 500.0f, -40.0f, 900.0f } ) == MaskChannel::VolumetricFog );
}

/**
 * @brief [MaskVolumeTest] GPU 원소는 질의와 같은 행을 싣는다 — 가운데는 단위 원점, 면은 1, 채널 · 모양 칸이 맞고, 채널 없는 · 빈 볼륨은 수집에서 빠진다
 */
SW_TEST_CASE( MaskVolumeTest, GPUElementsMatchTheQuery )
{
    GameObjectManager    manager;
    MaskVolumeComponent* pMask = MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 2.0f, 1.0f, 4.0f } ), MaskChannel::WaterSurface | MaskChannel::Underwater, float3{ 3.0f, 1.0f, -2.0f } );
    SW_REQUIRE_NOT_NULL( pMask );
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 1.0f, 1.0f, 1.0f } ), MaskChannel::None, float3{} ) );
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 0.0f, 1.0f, 1.0f } ), MaskChannel::WaterSurface, float3{} ) );

    vector<GPULight> listElement;
    MaskVolumeComponent::collectGPUElements( manager, listElement );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listElement.size() );
    const GPULight& element = listElement[0];
    auto            toUnit  = []( const float4& row, const float3& point )
    { return row._x * point._x + row._y * point._y + row._z * point._z + row._w; };
    const float3 center{ 3.0f, 1.0f, -2.0f };
    SW_EXPECT_NEAR( 0.0f, toUnit( element._positionRadius, center ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, toUnit( element._colorIntensity, center ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, toUnit( element._params, center ), 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, toUnit( element._positionRadius, center + float3{ 2.0f, 0.0f, 0.0f } ), 1.0e-5f );
    SW_EXPECT_NEAR( -1.0f, toUnit( element._params, center - float3{ 0.0f, 0.0f, 4.0f } ), 1.0e-5f );
    SW_EXPECT_NEAR( static_cast<float32>( SW_MASK_SHAPE_BOX ), element._extra._x, 1.0e-6f );
    SW_EXPECT_NEAR( static_cast<float32>( SW_MASK_CHANNEL_WATER_SURFACE | SW_MASK_CHANNEL_UNDERWATER ), element._extra._y, 1.0e-6f );
}

/**
 * @brief [MaskVolumeTest] 식생은 Placement 채널 볼륨 안에 놓지 않는다. 땅에 닿는 상자 안만 비고 밖은 볼륨이 없을 때와 같다.
 *        땅 위에 뜬 Placement 볼륨 · 다른 채널 볼륨은 아무것도 비우지 않는다
 */
SW_TEST_CASE( MaskVolumeTest, PlacementChannelEmptiesFoliage )
{
    GameObjectManager manager;
    GameObject*       pField = manager.createGameObject( hashed_string( "Field" ) );
    SW_REQUIRE_NOT_NULL( pField );
    FoliageComponent* pFoliage = pField->addComponent<FoliageComponent>();
    SW_REQUIRE_NOT_NULL( pFoliage );
    pFoliage->setLocalPosition( float3{ 0.0f, 2.0f, 0.0f } ); // 지형이 없어 높이 2 의 평면이다
    pFoliage->setRegionSize( float2{ 40.0f, 40.0f } );
    FoliageLayer layer;
    layer._rule._density = 0.5f;
    pFoliage->setLayers( { layer } );

    vector<PlacementInstance> listOpen;
    SW_REQUIRE_TRUE( pFoliage->tryComputeLayerPlacements( 0, listOpen ) );
    SW_REQUIRE_TRUE( listOpen.empty() == false );

    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 4.0f, 3.0f, 6.0f } ), MaskChannel::Placement, float3{ 5.0f, 2.0f, -3.0f } ) );
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 6.0f, 2.0f, 6.0f } ), MaskChannel::Placement, float3{ -10.0f, 9.0f, -10.0f } ) );
    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeUnbound(), MaskChannel::Water, float3{} ) );
    vector<PlacementInstance> listMasked;
    SW_REQUIRE_TRUE( pFoliage->tryComputeLayerPlacements( 0, listMasked ) );

    auto isInGroundBox = []( const PlacementInstance& instance )
    { return MathUtil::abs( instance._planePosition._x - 5.0f ) <= 4.0f && MathUtil::abs( instance._planePosition._y + 3.0f ) <= 6.0f; };
    size_t keptCount = 0;
    for ( const PlacementInstance& instance : listOpen )
    {
        keptCount += isInGroundBox( instance ) ? 0u : 1u;
    }
    bool bOutside = true;
    for ( const PlacementInstance& instance : listMasked )
    {
        bOutside = bOutside && isInGroundBox( instance ) == false && MathUtil::abs( instance._height - 2.0f ) <= 1.0e-5f;
    }
    SW_EXPECT_TRUE( keptCount < listOpen.size() );
    SW_EXPECT_TRUE( bOutside );
    SW_EXPECT_EQUAL( keptCount, listMasked.size() );
}

/**
 * @brief [MaskVolumeTest] 물속을 끈 볼륨 안은 수면 아래여도 물속이 아니다(배 선체 안) — 물속 안개도 없고, 볼륨 밖은 그대로 물속이다
 */
SW_TEST_CASE( MaskVolumeTest, UnderwaterChannelKeepsHullDry )
{
    GameObjectManager manager;
    GameObject*       pLake = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pLake );
    WaterBodyComponent* pWater = pLake->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setLocalPosition( float3{ 0.0f, 3.0f, 0.0f } );
    pWater->setSize( float2{ 40.0f, 40.0f } );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );

    const float3 inHull{ 2.0f, 2.5f, 0.0f };
    const float3 outside{ 8.0f, 2.5f, 0.0f };
    float32      depth{ 0.0f };
    FogSettings  fog;
    SW_EXPECT_TRUE( WaterBodyComponentTestAccess::isUnderwater( *pWater, inHull, depth ) );

    SW_REQUIRE_NOT_NULL( MaskVolumeTestUtil::addMask( manager, VolumeShape::makeBox( float3{ 1.0f, 0.6f, 3.0f } ), MaskChannel::Underwater, float3{ 2.0f, 2.8f, 0.0f } ) );
    SW_EXPECT_FALSE( WaterBodyComponentTestAccess::isUnderwater( *pWater, inHull, depth ) );
    SW_EXPECT_FALSE( WaterBodyComponent::tryGetUnderwaterFog( manager, inHull, fog ) );
    SW_EXPECT_TRUE( WaterBodyComponentTestAccess::isUnderwater( *pWater, outside, depth ) );
    SW_EXPECT_NEAR( 0.5f, depth, 1.0e-5f );
    SW_EXPECT_TRUE( WaterBodyComponent::tryGetUnderwaterFog( manager, outside, fog ) );
}

SW_TEST_FILE_END()
