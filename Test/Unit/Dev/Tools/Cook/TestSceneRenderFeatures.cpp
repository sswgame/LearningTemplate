// SceneRenderFeatureTest — 씬 컴포넌트 기능(볼륨 구름 · 볼륨 안개 · DBuffer 데칼 · 피사계 심도 · 모션 블러 · 접촉 그림자 · 화면 공간 반사)이 배포 계열 파이프라인에서 빠지면 씬 쿠킹이 알린다.
// 설정 층이 끈 기능(모바일)과 층에 칸이 없어 파이프라인 파일이 뺐다고 적은 화면 효과는 자리가 아니다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"

#include "Dev/Tools/Cook/PrefabCooker.h"
#include "Dev/Tools/Cook/SceneCooker.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSceneRenderFeatures )

using namespace sw;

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
 * @brief [SceneRenderFeatureTest] 프리팹 쿠킹의 기능 대조는 루트뿐 아니라 펼친 중첩 노드도 짓는다 — 데칼을 중첩 인스턴스로 넣은 프리팹도 DBufferDecal 이다.
 * @details 펼치지 않은 노드(원본 경로만 있는 저작본 노드)는 지을 상태가 없어 false 다. 쿠커는 펼친(`PrefabCache::flattenNestedInstances`) 자산만 넘긴다.
 */
SW_TEST_CASE( SceneRenderFeatureTest, PrefabNestedDecalIsAFeature )
{
    GameObjectManager manager;
    GameObject*       pRoot  = manager.createGameObject( hashed_string( "Gun" ) );
    GameObject*       pDecal = manager.createGameObject( hashed_string( "Scorch" ) );
    SW_REQUIRE_NOT_NULL( pRoot );
    SW_REQUIRE_NOT_NULL( pDecal );
    SW_REQUIRE_NOT_NULL( pDecal->addComponent<DecalComponent>() );
    const ObjectSaveParams params{ SerializePurpose::Authoring };
    const expected<string> rootState  = ObjectStateSerializer::save( pRoot, SerializeFormat::XML, params );
    const expected<string> decalState = ObjectStateSerializer::save( pDecal, SerializeFormat::XML, params );
    SW_REQUIRE_TRUE( rootState.has_value() && decalState.has_value() );

    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.setNameAndState( "Gun", *rootState, SerializeFormat::XML ) );
    vector<RenderPipelineFeature> listFeature;
    SW_REQUIRE_TRUE( PrefabCooker::collectRenderFeatures( asset, listFeature ) );
    SW_EXPECT_TRUE( listFeature.empty() );

    PrefabInstanceNode node{};
    node._name             = "Scorch";
    node._resolvedStateXML = *decalState;
    node._partPath         = "0";
    node._localID          = 1;
    SW_REQUIRE_TRUE( asset.setNestedInstances( { node } ) );
    SW_REQUIRE_TRUE( PrefabCooker::collectRenderFeatures( asset, listFeature ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listFeature, RenderPipelineFeature::DBufferDecal ) );

    PrefabInstanceNode authored{};
    authored._name       = "Scorch";
    authored._prefabPath = "game/prefabs/hub/scorch.prefab.xml";
    authored._localID    = 2;
    SW_REQUIRE_TRUE( asset.setNestedInstances( { authored } ) );
    listFeature.clear();
    SW_EXPECT_FALSE( PrefabCooker::collectRenderFeatures( asset, listFeature ) );
}

/** @brief [SceneRenderFeatureTest] 카메라는 모션 블러를 쓰고, 조리개를 연 원근 카메라만 피사계 심도를 쓴다 */
SW_TEST_CASE( SceneRenderFeatureTest, CameraReportsMotionBlurAndLensDepthOfField )
{
    GameObjectManager manager;
    GameObject*       pCameraObject = manager.createGameObject( hashed_string( "Camera" ) );
    SW_REQUIRE_NOT_NULL( pCameraObject );
    CameraComponent* pCamera = pCameraObject->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );

    vector<RenderPipelineFeature> listFeature;
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_TRUE( listFeature.size() == 1 && listFeature.front() == RenderPipelineFeature::MotionBlur ); // 기본 렌즈는 핀홀(조리개 0)

    DepthOfFieldSettings lens{};
    lens._aperture = 2.8f;
    pCamera->setDepthOfField( lens );
    listFeature.clear();
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_TRUE( VectorUtil::contains( listFeature, RenderPipelineFeature::DepthOfField ) );

    pCamera->setOrthographic( true ); // 직교는 피사계 심도 패스가 돌지 않는다
    listFeature.clear();
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_FALSE( VectorUtil::contains( listFeature, RenderPipelineFeature::DepthOfField ) );
}

/**
 * @brief [SceneRenderFeatureTest] 셰이더 LOD 상한은 층마다 합친 값을 같은 값은 한 번, 처음 나온 차례로 모은다. 바탕 층의 값이 맨 앞이다
 * @details 머티리얼 쿠킹이 이 목록의 상한마다 셰이더 LOD 를 굽는다. 변이: 같은 값을 거르지 않으면 같은 변형을 두 번 요청하고, 층 하나를 빼면 그 층의 상한 변형이 빠진다.
 */
SW_TEST_CASE( SceneRenderFeatureTest, ShaderLODCapsAreTheUniqueLayerValues )
{
    vector<ShippedRenderLayer> listProbe( 3 );
    listProbe[0]._render._maxShaderLOD = 600;
    listProbe[1]._render._maxShaderLOD = 300;
    listProbe[2]._render._maxShaderLOD = 600;
    vector<uint32> listCap;
    ShippedRenderLayer::collectShaderLODCaps( listProbe, listCap );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listCap.size() ) );
    SW_EXPECT_EQUAL( 600u, listCap[0] );
    SW_EXPECT_EQUAL( 300u, listCap[1] );

    vector<ShippedRenderLayer> listLayer;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( listLayer ) );
    vector<uint32> listProjectCap;
    ShippedRenderLayer::collectShaderLODCaps( listLayer, listProjectCap );
    SW_REQUIRE_FALSE( listProjectCap.empty() );
    SW_EXPECT_EQUAL( listLayer.front()._render._maxShaderLOD, listProjectCap.front() );
}

/**
 * @brief [SceneRenderFeatureTest] 대조는 팩이 담는 원본만 보고, 담는지가 작업 키에 든다. 자리가 없으면 아무것도 보지 않고 키도 그대로다
 * @details 변이: 범위를 보지 않으면(전처럼 씬은 모두 대조) 담지 않는 원본의 기대가 진다. 키에 담는지를 섞지 않으면 팩이 새로 닿은 원본이 구운 판을 그대로 써 검사를 건너뛴다.
 */
SW_TEST_CASE( SceneRenderFeatureTest, CheckCoversOnlyReachedSources )
{
    const unordered_set<string>     uniqueReached{ "game/maps/hub/hub.scene.xml" };
    const ShippedRenderFeatureCheck check{ { SceneRenderFeatureGap{ RenderPipelineFeature::DepthOfField, "Android", "mobile.renderpipeline.xml" } }, &uniqueReached };
    SW_EXPECT_TRUE( check.shouldCheck( "game/maps/hub/hub.scene.xml" ) );
    SW_EXPECT_FALSE( check.shouldCheck( "engine/scenes/preview.scene.xml" ) );
    SW_EXPECT_NOT_EQUAL( check.mixSettingsHash( 7u, "game/maps/hub/hub.scene.xml" ), check.mixSettingsHash( 7u, "engine/scenes/preview.scene.xml" ) );

    SW_EXPECT_LOG( "SceneCooker.RenderFeatureNotDrawn" );
    SW_EXPECT_TRUE( check.validate( "hub.scene.xml", { RenderPipelineFeature::MotionBlur } ) );
    SW_EXPECT_FALSE( check.validate( "hub.scene.xml", { RenderPipelineFeature::DepthOfField } ) );

    const ShippedRenderFeatureCheck noGap{ {}, nullptr };
    SW_EXPECT_FALSE( noGap.shouldCheck( "game/maps/hub/hub.scene.xml" ) );
    SW_EXPECT_EQUAL( uint64{ 7 }, noGap.mixSettingsHash( 7u, "game/maps/hub/hub.scene.xml" ) );
    SW_EXPECT_TRUE( noGap.validateDataSources( AbsolutePath{} ) ); // 자리가 없으면 원본을 훑지 않는다

    const ShippedRenderFeatureCheck allSources{ { SceneRenderFeatureGap{ RenderPipelineFeature::DepthOfField, "Android", "mobile.renderpipeline.xml" } }, nullptr };
    SW_EXPECT_TRUE( allSources.shouldCheck( "engine/scenes/preview.scene.xml" ) ); // 팩을 굽지 않으면(`--cook-scenes`) 모두 본다
}

/**
 * @brief [SceneRenderFeatureTest] 접촉 그림자는 길이를 준 빛이, 화면 공간 반사는 세기를 준 카메라나 그 칸을 덮어쓴 후처리 볼륨이 쓴다
 * @details 변이: 볼륨의 덮어쓰기 표시를 보지 않으면 표시 없이 세기만 적은 볼륨에서 첫 묶음이 진다.
 */
SW_TEST_CASE( SceneRenderFeatureTest, LightsAndVolumesReportScreenEffects )
{
    GameObjectManager manager;
    GameObject*       pLightObject  = manager.createGameObject( hashed_string( "Spot" ) );
    GameObject*       pVolumeObject = manager.createGameObject( hashed_string( "Volume" ) );
    SW_REQUIRE_NOT_NULL( pLightObject );
    SW_REQUIRE_NOT_NULL( pVolumeObject );
    SpotLightComponent*         pSpot   = pLightObject->addComponent<SpotLightComponent>();
    PostProcessVolumeComponent* pVolume = pVolumeObject->addComponent<PostProcessVolumeComponent>();
    SW_REQUIRE_NOT_NULL( pSpot );
    SW_REQUIRE_NOT_NULL( pVolume );

    PostProcessSettings values{};
    values._screenSpaceReflectionIntensity = 1.0f;
    pVolume->setSettings( values, PostProcessOverrides{} ); // 덮어쓰지 않는 칸의 값은 섞이지 않는다
    vector<RenderPipelineFeature> listFeature;
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_TRUE( listFeature.empty() );

    PostProcessOverrides overrides{};
    overrides._bScreenSpaceReflectionIntensity = SW_TRUE;
    pVolume->setSettings( values, overrides );
    LightShadowSettings shadow  = *pSpot->findShadowSettings();
    shadow._contactShadowLength = 0.1f;
    pSpot->setShadowSettings( shadow );
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_TRUE( VectorUtil::contains( listFeature, RenderPipelineFeature::ScreenSpaceReflection ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listFeature, RenderPipelineFeature::ContactShadow ) );

    GameObjectManager cameraOnly;
    GameObject*       pCameraObject = cameraOnly.createGameObject( hashed_string( "Camera" ) );
    SW_REQUIRE_NOT_NULL( pCameraObject );
    CameraComponent* pCamera = pCameraObject->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );
    pCamera->setPostProcess( values );
    listFeature.clear();
    SceneCooker::collectRenderFeatures( cameraOnly, listFeature );
    SW_EXPECT_TRUE( VectorUtil::contains( listFeature, RenderPipelineFeature::ScreenSpaceReflection ) );
}

SW_TEST_FILE_END()
