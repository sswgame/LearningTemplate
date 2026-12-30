// RenderPipelineCoverageTest — 쿠커가 파이프라인마다 묻는 두 판정: 답하지 않은 기능과 머티리얼을 그리지 못하는 패스(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Cook/RenderPipelineCoverage.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"

SW_TEST_FILE_BEGIN( TestRenderPipelineCoverage )

using namespace sw;
using test::RenderPipelineTestUtil;

/**
 * @brief [RenderPipelineCoverageTest] 콘텐츠의 파이프라인 파일은 기능마다 패스가 있거나 일부러 뺐다고 적는다
 * @details 새 효과(기능 열거자)를 디퍼드에만 넣으면 첫 묶음이 그 효과를 답하지 않은 파일 이름으로 진다(쿠커 `ShaderCooker.PipelineFeatureUndeclared` 와 같은 질의).
 *          변이: `findUndeclaredFeature` 가 선언을 보지 않으면 첫 묶음이 진다. 선언 지우기(`_op="Remove"`)가 물려받지 않으면 프리패스 · GI 판이 진다.
 */
SW_TEST_CASE( RenderPipelineCoverageTest, PipelinesAnswerEveryFeature )
{
    for ( const utf8* pPath : { "engine/pipelines/forward/forward_pipeline.xml", "engine/pipelines/forward/forward_prepass_pipeline.xml", "engine/pipelines/forward/forward_pipeline_staged.xml",
                                "engine/pipelines/forward/forward_toon_pipeline.xml", "engine/pipelines/forward/forward_2d_pipeline.xml", "engine/pipelines/forward/forward_mobile_pipeline.xml",
                                "engine/pipelines/forward/forward_mobile_prepass_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline_gi.xml",
                                "engine/pipelines/forward/forward_order_independent_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline_order_independent.xml",
                                "engine/pipelines/forward/forward_multisample_pipeline.xml", "dev/engine/pipelines/tessellation_stage_pipeline.xml", "dev/engine/pipelines/compute_pass_pipeline.xml",
                                "dev/engine/pipelines/fullscreen_pass_pipeline.xml", "dev/engine/pipelines/geometry_stage_pipeline.xml",
                                "dev/engine/pipelines/extension_pass_pipeline.xml" } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        SW_EXPECT_TRUE_MSG( RenderPipelineCoverage::findUndeclaredFeature( asset ).has_value() == false, pPath );
    }

    // 패스 하나짜리 파일은 아무 기능에도 답하지 않았다 — 첫 기능이 나온다.
    RenderPipelineAsset minimal;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::loadMeshState( minimal, RenderPipelineTestUtil::kOpaqueState ) );
    SW_EXPECT_TRUE( RenderPipelineCoverage::findUndeclaredFeature( minimal ) == RenderPipelineFeature::DBufferDecal );

    string forwardText;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ "engine/pipelines/forward/forward_pipeline.xml" }, forwardText ) );
    const string undeclared = StringUtil::replace( forwardText, "<item>ScreenSpaceGI</item>", "" ); // 포워드는 SSGI 패스가 없다(G버퍼 노멀을 읽는 디퍼드 전용)
    SW_REQUIRE_TRUE( undeclared.size() < forwardText.size() );
    RenderPipelineAsset withoutScreenSpaceGI;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( withoutScreenSpaceGI, undeclared ) );
    SW_EXPECT_TRUE( RenderPipelineCoverage::findUndeclaredFeature( withoutScreenSpaceGI ) == RenderPipelineFeature::ScreenSpaceGI );
}

/**
 * @brief [RenderPipelineCoverageTest] 머티리얼의 기능 define(왜곡 · 외곽선)은 그 define 을 요구하는 패스가, 블렌드와 포워드 전용은 그것을 받는 장면 색 패스가 있어야 그린다
 * @details 쿠커가 배포 계열 파이프라인마다 이 판정으로 머티리얼을 본다(`ShaderCookRequestCollector`). 패스를 지운 사본으로 빠진 경우를 만든다.
 */
SW_TEST_CASE( RenderPipelineCoverageTest, MaterialFeatureNeedsItsPassInThePipeline )
{
    const vector<string> listDistortion{ string( kMaterialTranslucentDefine ), string( kMaterialDistortionDefine ) };
    const vector<string> listOutline{ string( kMaterialOutlineDefine ) };
    const vector<string> listForwardOnly{ string( kMaterialForwardOnlyDefine ) };
    const vector<string> listGlass{ string( kMaterialTranslucentDefine ) };
    const auto           removePass = []( RenderPipelineAsset& asset, const hashed_string& type )
    {
        RenderPipelineDesc desc = asset.getDesc();
        SW_EXPECT_TRUE( VectorUtil::removeIf( desc._listPass, [type]( const RenderGraphPassDesc& pass )
        { return pass._type == type; } ) > 0 );
        asset.replaceDesc( std::move( desc ) );
    };
    const auto findMissing = []( const RenderPipelineAsset& asset, const vector<string>& listDefine )
    {
        const utf8* pMissing = RenderPipelineCoverage::findMissingMaterialPass( asset, listDefine );
        return pMissing != nullptr ? string_view( pMissing ) : string_view();
    };

    for ( const utf8* pPath : { "engine/pipelines/forward/forward_pipeline.xml", "engine/pipelines/forward/forward_mobile_pipeline.xml", "engine/pipelines/forward/forward_mobile_prepass_pipeline.xml" } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        for ( const vector<string>* pList : { &listDistortion, &listOutline, &listForwardOnly, &listGlass } )
        {
            SW_EXPECT_TRUE_MSG( findMissing( asset, *pList ).empty(), pPath );
        }
    }

    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( forward.load( AssetID{ "engine/pipelines/forward/forward_pipeline.xml" }, SerializeFormat::XML ) );
    removePass( forward, "Distortion" );
    removePass( forward, "MeshOutline" );
    SW_EXPECT_TRUE( findMissing( forward, listDistortion ) == kMaterialDistortionDefine );
    SW_EXPECT_TRUE( findMissing( forward, listOutline ) == kMaterialOutlineDefine );
    SW_EXPECT_TRUE( findMissing( forward, listGlass ).empty() ); // 기능 define 이 없는 반투명은 그대로 그린다
    removePass( forward, "Transparent" );
    SW_EXPECT_TRUE( findMissing( forward, listGlass ) == RenderPipelineCoverage::kMissingSceneColorPass );

    // 디퍼드의 G버퍼는 포워드 전용을 빼므로 그 머티리얼은 포워드 전용 불투명 패스가 그린다.
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ "engine/pipelines/deferred/deferred_pipeline.xml" }, SerializeFormat::XML ) );
    SW_EXPECT_TRUE( findMissing( deferred, listForwardOnly ).empty() );
    removePass( deferred, "ForwardOnlyOpaque" );
    SW_EXPECT_TRUE( findMissing( deferred, listForwardOnly ) == RenderPipelineCoverage::kMissingSceneColorPass );
    SW_EXPECT_TRUE( findMissing( deferred, {} ).empty() );
}

/** @brief [RenderPipelineCoverageTest] 순서 무관 반투명 머티리얼은 누적 패스가 있는 파이프라인도 없는 기본 포워드도(정렬 반투명이) 그린다 */
SW_TEST_CASE( RenderPipelineCoverageTest, OrderIndependentMaterialIsDrawnEverywhere )
{
    const vector<string> listOrderIndependent{ string( kMaterialTranslucentDefine ), string( kMaterialOrderIndependentDefine ) };
    for ( const utf8* pPath : { "engine/pipelines/forward/forward_order_independent_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline_order_independent.xml", "engine/pipelines/forward/forward_pipeline.xml" } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        SW_EXPECT_TRUE_MSG( RenderPipelineCoverage::findMissingMaterialPass( asset, listOrderIndependent ) == nullptr, pPath );
    }
}

SW_TEST_FILE_END()
