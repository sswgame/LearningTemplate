// SceneRenderFeatureTest — 씬 컴포넌트 기능(볼륨 구름 · 볼륨 안개)이 배포 계열 파이프라인에서 빠지면 씬 쿠킹이 알린다. 설정 층이 끈 기능(모바일)은 자리가 아니다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "DevTools/Cook/SceneCooker.h"
#include "DevTools/Cook/ShippedRenderLayer.h"

#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Environment/Fog/FogComponent.h"
#include "Engine/Environment/Sky/SkyComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

using namespace sw;

namespace
{
    struct SceneRenderFeatureTestUtil
    {
        /** @brief 출처 이름에 @p pText 가 든 층(단계 없는 판)입니다. 없으면 nullptr 입니다. */
        static const ShippedRenderLayer* findLayer( const vector<ShippedRenderLayer>& listLayer, const utf8* pText )
        {
            for ( const ShippedRenderLayer& layer : listLayer )
            {
                if ( layer._sourceName.find( pText ) != string::npos && layer._sourceName.find( "[" ) == string::npos )
                    return &layer;
            }
            return nullptr;
        }

        static bool hasGap( const vector<SceneRenderFeatureGap>& listGap, RenderPipelineFeature feature )
        {
            return VectorUtil::containsIf( listGap, [feature]( const SceneRenderFeatureGap& gap )
            { return gap._feature == feature; } );
        }
    };
    using Util = SceneRenderFeatureTestUtil;
} // namespace

/** @brief [SceneRenderFeatureTest] 하늘의 볼륨 구름과 안개의 Volumetric 만 기능으로 센다(평면 구름 · 평범한 안개는 아니다). 같은 기능은 한 번이다 */
SW_TEST_CASE( SceneRenderFeatureTest, ComponentsReportTheirVolumetricFeatures )
{
    GameObjectManager manager;
    GameObject*       pSkyObject = manager.createGameObject( hashed_string( "Sky" ) );
    GameObject*       pFogObject = manager.createGameObject( hashed_string( "Fog" ) );
    SW_REQUIRE_NOT_NULL( pSkyObject );
    SW_REQUIRE_NOT_NULL( pFogObject );
    SkyComponent* pSky = pSkyObject->addComponent<SkyComponent>();
    FogComponent* pFog = pFogObject->addComponent<FogComponent>();
    SW_REQUIRE_NOT_NULL( pSky );
    SW_REQUIRE_NOT_NULL( pFog );

    pSky->setCloudMode( SkyCloudMode::Layer );
    pFog->setVolumetric( false );
    vector<RenderPipelineFeature> listFeature;
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_TRUE( listFeature.empty() );

    pSky->setCloudMode( SkyCloudMode::Volumetric );
    pFog->setVolumetric( true );
    GameObject* pSecondSky = manager.createGameObject( hashed_string( "SecondSky" ) );
    SW_REQUIRE_NOT_NULL( pSecondSky );
    pSecondSky->addComponent<SkyComponent>()->setCloudMode( SkyCloudMode::Volumetric );
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_EQUAL( size_t{ 2 }, listFeature.size() );
    SW_EXPECT_TRUE( VectorUtil::contains( listFeature, RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listFeature, RenderPipelineFeature::VolumetricFog ) );
}

/**
 * @brief [SceneRenderFeatureTest] 프로젝트의 배포 설정 층(바탕 · 플랫폼 × 품질 단계)은 끄지 않은 씬 기능을 모두 계열 파이프라인이 그린다 — 모바일 계열은 두 볼륨 기능을 설정으로 끈다.
 * @details 플랫폼 층이 froxel · 구름 패스가 없는 계열을 고르면서 그 기능을 끄지 않으면 여기서 진다(씬 쿠킹은 그 기능을 쓰는 씬마다 `SceneCooker.SceneFeatureNotDrawn`).
 */
SW_TEST_CASE( SceneRenderFeatureTest, ShippedLayersDrawEveryFeatureTheyKeep )
{
    vector<ShippedRenderLayer> listLayer;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( listLayer ) );
    vector<SceneRenderFeatureGap> listGap;
    SW_REQUIRE_TRUE( SceneCooker::findMissingRenderFeatures( listLayer, listGap ) );
    SW_EXPECT_TRUE_MSG( listGap.empty(), listGap.empty() ? "" : listGap.front()._pipelinePath.c_str() );

    const ShippedRenderLayer* pAndroid = Util::findLayer( listLayer, "Android" );
    SW_REQUIRE_NOT_NULL( pAndroid );
    SW_EXPECT_TRUE( pAndroid->isScaledOff( RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_TRUE( pAndroid->isScaledOff( RenderPipelineFeature::VolumetricFog ) );
    SW_EXPECT_FALSE( pAndroid->isScaledOff( RenderPipelineFeature::DBufferDecal ) ); // 끄는 칸이 없는 기능
}

/** @brief [SceneRenderFeatureTest] 모바일 층이 볼륨 기능을 끄지 않으면 패스가 없는 계열 파이프라인마다 자리다. 데스크톱 바탕 층은 두 기능을 켜도 자리가 없다 */
SW_TEST_CASE( SceneRenderFeatureTest, UnscaledFeatureWithoutPassIsAGap )
{
    vector<ShippedRenderLayer> listLayer;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( listLayer ) );
    const ShippedRenderLayer* pAndroid = Util::findLayer( listLayer, "Android" );
    SW_REQUIRE_NOT_NULL( pAndroid );

    vector<ShippedRenderLayer> listProbe{ *pAndroid, listLayer.front() }; // 앞 줄은 바탕 층의 단계 없는 판이다(`collect` 의 차례)
    for ( ShippedRenderLayer& layer : listProbe )
    {
        layer._render._skyClouds._bVolumetric     = true;
        layer._render._volumetricFog._bVolumetric = true;
    }
    vector<SceneRenderFeatureGap> listGap;
    SW_REQUIRE_TRUE( SceneCooker::findMissingRenderFeatures( listProbe, listGap ) );
    SW_EXPECT_TRUE( Util::hasGap( listGap, RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_TRUE( Util::hasGap( listGap, RenderPipelineFeature::VolumetricFog ) );
    for ( const SceneRenderFeatureGap& gap : listGap ) // 바탕 층(데스크톱 계열)은 자리가 없다
        SW_EXPECT_TRUE( gap._layerName == pAndroid->_sourceName );
}
