// ShippedPipelineFeatureTest — 배포 계열 파이프라인이 씬 컴포넌트 기능을 그리는지 렌더러 창구(`IShaderCookProvider::tryGetMissingRenderFeatures`)로 대조한다.
// 파이프라인을 읽는 쪽이라 렌더러를 짓는 구성(Client 폴더)에만 있다. 컴포넌트 → 기능 표와 대조 범위 테스트는 `Test/Unit/Dev/Tools/Cook/TestSceneRenderFeatures.cpp` 에 있다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"

#include "Dev/Tools/Cook/IShaderCookProvider.h"
#include "Dev/Tools/Cook/SceneCooker.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShippedPipelineFeatures )

using namespace sw;

namespace
{
    struct ShippedPipelineFeatureTestUtil
    {
        static constexpr RenderPipelineFeature kArrDecalPack[] = { RenderPipelineFeature::DBufferDecal }; ///< Hub 팩의 요구(gamesettings.xml)와 같다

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

        /** @brief 포워드가 기본인 플랫폼(Android · 웹)의 층인지입니다(품질 단계 판 포함). */
        static bool isForwardLayer( const ShippedRenderLayer& layer )
        {
            return layer._sourceName.find( "Android" ) != string::npos || layer._sourceName.find( "Web" ) != string::npos;
        }

        static bool hasGap( const vector<SceneRenderFeatureGap>& listGap, RenderPipelineFeature feature )
        {
            return ContainerUtil::containsIf( listGap, [feature]( const SceneRenderFeatureGap& gap )
            { return gap._feature == feature; } );
        }
        /** @brief 렌더러 창구로 자리를 구합니다. 창구가 없으면(렌더러를 짓지 않은 구성) false 다. */
        static bool findMissingFeatures( const vector<ShippedRenderLayer>& listLayer, span<const RenderPipelineFeature> listRequired, vector<SceneRenderFeatureGap>& outListGap )
        {
            IShaderCookProvider* const pService = IShaderCookProvider::find();
            return pService != nullptr && pService->tryGetMissingRenderFeatures( listLayer, listRequired, outListGap );
        }
    };
    using Util = ShippedPipelineFeatureTestUtil;
} // namespace

/**
 * @brief [ShippedPipelineFeatureTest] 프로젝트의 배포 설정 층(바탕 · 플랫폼 × 품질 단계)은 끄지 않은 씬 기능을 모두 계열 파이프라인이 그린다 — 모바일 계열은 두 볼륨 기능을 설정으로 끈다.
 * @details 플랫폼 층이 froxel · 구름 패스가 없는 계열을 고르면서 그 기능을 끄지 않으면 여기서 진다(씬 쿠킹은 그 기능을 쓰는 씬마다 `SceneCooker.RenderFeatureNotDrawn`).
 */
SW_TEST_CASE( ShippedPipelineFeatureTest, ShippedLayersDrawEveryFeatureTheyKeep )
{
    vector<ShippedRenderLayer> listLayer;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( listLayer ) );
    vector<SceneRenderFeatureGap> listGap;
    SW_REQUIRE_TRUE( Util::findMissingFeatures( listLayer, Util::kArrDecalPack, listGap ) );
    SW_EXPECT_TRUE_MSG( listGap.empty(), listGap.empty() ? "" : listGap.front()._pipelinePath.c_str() );

    const ShippedRenderLayer* pAndroid = Util::findLayer( listLayer, "Android" );
    SW_REQUIRE_NOT_NULL( pAndroid );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::VolumetricFog ) );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::DepthOfField ) );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::MotionBlur ) );
    SW_EXPECT_FALSE( listLayer.front()._render.isFeatureScaledOff( RenderPipelineFeature::MotionBlur ) ); // 바탕 층은 켠다
    SW_EXPECT_FALSE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::DBufferDecal ) );       // 끄는 칸이 없는 기능
}

/** @brief [ShippedPipelineFeatureTest] 모바일 층이 볼륨 기능을 끄지 않으면 패스가 없는 계열 파이프라인마다 자리다. 데스크톱 바탕 층은 두 기능을 켜도 자리가 없다 */
SW_TEST_CASE( ShippedPipelineFeatureTest, UnscaledFeatureWithoutPassIsAGap )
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
        layer._render._bDepthOfField              = true;
        layer._render._bMotionBlur                = true;
    }
    vector<SceneRenderFeatureGap> listGap;
    SW_REQUIRE_TRUE( Util::findMissingFeatures( listProbe, Util::kArrDecalPack, listGap ) );
    SW_EXPECT_TRUE( Util::hasGap( listGap, RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_TRUE( Util::hasGap( listGap, RenderPipelineFeature::VolumetricFog ) );
    SW_EXPECT_TRUE( Util::hasGap( listGap, RenderPipelineFeature::DepthOfField ) ); // 모바일 파일은 피사계 심도 · 모션 블러 패스를 지운다
    SW_EXPECT_TRUE( Util::hasGap( listGap, RenderPipelineFeature::MotionBlur ) );
    for ( const SceneRenderFeatureGap& gap : listGap )
    { // 바탕 층(데스크톱 계열)은 자리가 없다
        SW_EXPECT_TRUE( gap._layerName == pAndroid->_sourceName );
    }
    // 층에 칸이 없는 화면 효과는 모바일 파일이 뺐다고 적어 자리가 아니다. 칸이 있는 위 넷은 파일이 뺐다고 적어도 층이 꺼야 한다.
    SW_EXPECT_TRUE( pAndroid->_render.findFeatureEnabledFlag( RenderPipelineFeature::ContactShadow ) == nullptr );
    SW_EXPECT_FALSE( Util::hasGap( listGap, RenderPipelineFeature::ContactShadow ) );
    SW_EXPECT_FALSE( Util::hasGap( listGap, RenderPipelineFeature::ScreenSpaceReflection ) );
}

/**
 * @brief [ShippedPipelineFeatureTest] 배포 층의 기본 파이프라인은 데스크톱(바탕 층)이 디퍼드, Android · 웹이 포워드다. 품질 단계가 덮어도 그대로다(사용자 결정 2027-01-02)
 * @details 변이: 웹 층에서 계열을 빼면 바탕의 디퍼드를 물려받아 진다. 품질 단계가 디퍼드를 적으면 단계가 플랫폼 층보다 뒤라 Android · 웹 줄이 진다.
 */
SW_TEST_CASE( ShippedPipelineFeatureTest, DesktopDefaultsToDeferredAndMobileWebToForward )
{
    vector<ShippedRenderLayer> listLayer;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( listLayer ) );
    SW_EXPECT_NOT_NULL( Util::findLayer( listLayer, "Android" ) );
    SW_EXPECT_NOT_NULL( Util::findLayer( listLayer, "Web" ) );
    for ( const ShippedRenderLayer& layer : listLayer )
    {
        for ( const string_view path : layer._render.makePipelineOrder() )
        {
            const shared_ptr<const RenderPipelineAsset> pPipeline = SharedAssetCache<RenderPipelineAsset>::load( path ).snapshot();
            SW_REQUIRE_TRUE( pPipeline != nullptr );
            // 기본이 아닌 파일은 `gv_forwardShading` 이 고를 포워드다.
            const bool bDeferredExpected = layer._render._defaultRenderPipeline == path && Util::isForwardLayer( layer ) == false;
            const bool bDeferred         = pPipeline->getDesc()._shadingModel == RenderPipelineShadingModel::Deferred;
            SW_EXPECT_TRUE_MSG( bDeferred == bDeferredExpected, layer._sourceName.c_str() );
        }
    }
}

/**
 * @brief [ShippedPipelineFeatureTest] 데칼 컴포넌트는 DBufferDecal 이다. 팩이 그 기능을 요구하지 않으면 포워드가 기본인 층(Android · 웹)은 프리패스 없는 파일을 골라 데칼이 자리다.
 * @details 허브 플레이에서 탄흔이 안 보이던 꼴(팩 요구 없이 프리패스 없는 포워드를 그림)을 쿠킹이 잡는지 본다. 디퍼드가 기본인 층은 요구가 없어도 그리고, 요구하면 포워드 층도 프리패스 판을 골라 자리가 없다.
 */
SW_TEST_CASE( ShippedPipelineFeatureTest, DecalWithoutPackRequirementIsAGap )
{
    GameObjectManager manager;
    GameObject*       pDecalObject = manager.createGameObject( hashed_string( "Decal" ) );
    SW_REQUIRE_NOT_NULL( pDecalObject );
    SW_REQUIRE_NOT_NULL( pDecalObject->addComponent<DecalComponent>() );
    vector<RenderPipelineFeature> listFeature;
    SceneCooker::collectRenderFeatures( manager, listFeature );
    SW_EXPECT_TRUE( listFeature.size() == 1 && listFeature.front() == RenderPipelineFeature::DBufferDecal );

    vector<ShippedRenderLayer> listLayer;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( listLayer ) );
    vector<SceneRenderFeatureGap> listGap;
    SW_REQUIRE_TRUE( Util::findMissingFeatures( listLayer, span<const RenderPipelineFeature>{}, listGap ) );
    size_t decalGapCount = 0;
    for ( const SceneRenderFeatureGap& gap : listGap )
    {
        decalGapCount += gap._feature == RenderPipelineFeature::DBufferDecal ? 1u : 0u;
    }
    size_t forwardLayerCount = 0;
    for ( const ShippedRenderLayer& layer : listLayer )
    {
        forwardLayerCount += Util::isForwardLayer( layer ) ? 1u : 0u;
    }
    SW_EXPECT_TRUE( forwardLayerCount > 0 );
    SW_EXPECT_EQUAL( forwardLayerCount, decalGapCount ); // 포워드 층마다 하나(그 기본 파일에는 Decal 패스가 없다)

    listGap.clear();
    SW_REQUIRE_TRUE( Util::findMissingFeatures( listLayer, Util::kArrDecalPack, listGap ) );
    SW_EXPECT_FALSE( Util::hasGap( listGap, RenderPipelineFeature::DBufferDecal ) );
}

SW_TEST_FILE_END()
