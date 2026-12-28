// ShippedPipelineFeatureTest — 배포 계열 파이프라인이 씬 컴포넌트 기능을 그리는지 렌더러 창구(`IShaderCookProvider::tryGetMissingRenderFeatures`)로 대조한다.
// 파이프라인을 읽는 쪽이라 렌더러를 짓는 구성(Client 폴더)에만 있다. 컴포넌트 → 기능 표와 대조 범위 테스트는 `Test/Unit/Dev/Tools/Cook/TestSceneRenderFeatures.cpp` 에 있다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"

#include "Dev/Tools/Cook/IShaderCookProvider.h"
#include "Dev/Tools/Cook/SceneCooker.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"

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
        static constexpr RenderPipelineFeature kDecalPacks[] = { RenderPipelineFeature::DBufferDecal }; ///< Hub 팩의 요구(gamesettings.xml)와 같다

        /** @brief 출처 이름에 @p pText 가 든 층(단계 없는 판)입니다. 없으면 nullptr 입니다. */
        static const ShippedRenderLayer* findLayer( const vector<ShippedRenderLayer>& layers, const utf8* pText )
        {
            for ( const ShippedRenderLayer& layer : layers )
            {
                if ( layer._sourceName.find( pText ) != string::npos && layer._sourceName.find( "[" ) == string::npos )
                    return &layer;
            }
            return nullptr;
        }

        static bool hasGap( const vector<SceneRenderFeatureGap>& gaps, RenderPipelineFeature feature )
        {
            return ContainerUtil::containsIf( gaps, [feature]( const SceneRenderFeatureGap& gap )
            { return gap._feature == feature; } );
        }
        /** @brief 렌더러 창구로 자리를 구합니다. 창구가 없으면(렌더러를 짓지 않은 구성) false 다. */
        static bool findMissingFeatures( const vector<ShippedRenderLayer>& layers, span<const RenderPipelineFeature> requiredList, vector<SceneRenderFeatureGap>& outGaps )
        {
            IShaderCookProvider* const pService = IShaderCookProvider::find();
            return pService != nullptr && pService->tryGetMissingRenderFeatures( layers, requiredList, outGaps );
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
    vector<ShippedRenderLayer> layers;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( layers ) );
    vector<SceneRenderFeatureGap> gaps;
    SW_REQUIRE_TRUE( Util::findMissingFeatures( layers, Util::kDecalPacks, gaps ) );
    SW_EXPECT_TRUE_MSG( gaps.empty(), gaps.empty() ? "" : gaps.front()._pipelinePath.c_str() );

    const ShippedRenderLayer* pAndroid = Util::findLayer( layers, "Android" );
    SW_REQUIRE_NOT_NULL( pAndroid );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::VolumetricFog ) );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::DepthOfField ) );
    SW_EXPECT_TRUE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::MotionBlur ) );
    SW_EXPECT_FALSE( layers.front()._render.isFeatureScaledOff( RenderPipelineFeature::MotionBlur ) ); // 바탕 층은 켠다
    SW_EXPECT_FALSE( pAndroid->_render.isFeatureScaledOff( RenderPipelineFeature::DBufferDecal ) );       // 끄는 칸이 없는 기능
}

/** @brief [ShippedPipelineFeatureTest] 모바일 층이 볼륨 기능을 끄지 않으면 패스가 없는 계열 파이프라인마다 자리다. 데스크톱 바탕 층은 두 기능을 켜도 자리가 없다 */
SW_TEST_CASE( ShippedPipelineFeatureTest, UnscaledFeatureWithoutPassIsAGap )
{
    vector<ShippedRenderLayer> layers;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( layers ) );
    const ShippedRenderLayer* pAndroid = Util::findLayer( layers, "Android" );
    SW_REQUIRE_NOT_NULL( pAndroid );

    vector<ShippedRenderLayer> probes{ *pAndroid, layers.front() }; // 앞 줄은 바탕 층의 단계 없는 판이다(`collect` 의 차례)
    for ( ShippedRenderLayer& layer : probes )
    {
        layer._render._skyClouds._bVolumetric     = true;
        layer._render._volumetricFog._bVolumetric = true;
        layer._render._bDepthOfField              = true;
        layer._render._bMotionBlur                = true;
    }
    vector<SceneRenderFeatureGap> gaps;
    SW_REQUIRE_TRUE( Util::findMissingFeatures( probes, Util::kDecalPacks, gaps ) );
    SW_EXPECT_TRUE( Util::hasGap( gaps, RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_TRUE( Util::hasGap( gaps, RenderPipelineFeature::VolumetricFog ) );
    SW_EXPECT_TRUE( Util::hasGap( gaps, RenderPipelineFeature::DepthOfField ) ); // 모바일 파일은 피사계 심도 · 모션 블러 패스를 지운다
    SW_EXPECT_TRUE( Util::hasGap( gaps, RenderPipelineFeature::MotionBlur ) );
    for ( const SceneRenderFeatureGap& gap : gaps )
    { // 바탕 층(데스크톱 계열)은 자리가 없다
        SW_EXPECT_TRUE( gap._layerName == pAndroid->_sourceName );
    }
    // 층에 칸이 없는 화면 효과는 모바일 파일이 뺐다고 적어 자리가 아니다. 칸이 있는 위 넷은 파일이 뺐다고 적어도 층이 꺼야 한다.
    SW_EXPECT_TRUE( pAndroid->_render.findFeatureEnabledFlag( RenderPipelineFeature::ContactShadow ) == nullptr );
    SW_EXPECT_FALSE( Util::hasGap( gaps, RenderPipelineFeature::ContactShadow ) );
    SW_EXPECT_FALSE( Util::hasGap( gaps, RenderPipelineFeature::ScreenSpaceReflection ) );
}

/**
 * @brief [ShippedPipelineFeatureTest] 데칼 컴포넌트는 DBufferDecal 이다. 팩이 그 기능을 요구하지 않으면 층마다 고르는 파일이 프리패스 없는 기본 포워드라 데칼이 자리다.
 * @details 허브 플레이에서 탄흔이 안 보이던 꼴(팩 요구 없이 기본 포워드를 그림)을 쿠킹이 잡는지 본다. 요구하면 층마다 프리패스 판을 골라 자리가 없다.
 */
SW_TEST_CASE( ShippedPipelineFeatureTest, DecalWithoutPackRequirementIsAGap )
{
    GameObjectManager manager;
    GameObject*       pDecalObject = manager.createGameObject( hashed_string( "Decal" ) );
    SW_REQUIRE_NOT_NULL( pDecalObject );
    SW_REQUIRE_NOT_NULL( pDecalObject->addComponent<DecalComponent>() );
    vector<RenderPipelineFeature> features;
    SceneCooker::collectRenderFeatures( manager, features );
    SW_EXPECT_TRUE( features.size() == 1 && features.front() == RenderPipelineFeature::DBufferDecal );

    vector<ShippedRenderLayer> layers;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( layers ) );
    vector<SceneRenderFeatureGap> gaps;
    SW_REQUIRE_TRUE( Util::findMissingFeatures( layers, span<const RenderPipelineFeature>{}, gaps ) );
    size_t decalGapCount = 0;
    for ( const SceneRenderFeatureGap& gap : gaps )
    {
        decalGapCount += gap._feature == RenderPipelineFeature::DBufferDecal ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( layers.size(), decalGapCount ); // 층마다 하나(기본 파일에는 Decal 패스가 없다)

    gaps.clear();
    SW_REQUIRE_TRUE( Util::findMissingFeatures( layers, Util::kDecalPacks, gaps ) );
    SW_EXPECT_FALSE( Util::hasGap( gaps, RenderPipelineFeature::DBufferDecal ) );
}

SW_TEST_FILE_END()
