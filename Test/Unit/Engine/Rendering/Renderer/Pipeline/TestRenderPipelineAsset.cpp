// RenderPipelineAssetTest — 파이프라인 · 렌더 패스 XML 이 실제 동작을 정하는지: 상태 값이 PSO 에 그대로 들어가고, 받아 줄 수 없는 조합은 읽기 오류이며, 렌더 패스의 첨부가 합쳐진다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/Color.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUMessageChannel.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Environment/Sky/SkyGradient.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/AssetTypeRegistryTestAccess.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"
#include "Unit/Engine/Rendering/Renderer/Frame/FrameRendererTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Frame/Resource/FramePSOManagerTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfoTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"

SW_TEST_FILE_BEGIN( TestRenderPipelineAsset )

using namespace sw;
using test::RenderPipelineTestUtil;

/** @brief [RenderPipelineAssetTest] XML 값이 표와 달라도 PSO 에 그대로 들어간다 — 데이터로 패스를 바꾼다 */
SW_TEST_CASE( RenderPipelineAssetTest, XMLStateReachesThePSO )
{
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"false\" _blendPreset=\"Transparent\" _cullMode=\"None\"" ) );
    RHIPipelineStateDesc desc{};
    FramePSOManagerTestAccess::applyPassRenderState( desc, "ForwardOpaque", &asset.getDesc()._listPass[0] );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( desc._renderState._bEnableDepthTest ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( desc._renderState._bEnableDepthWrite ) );                // 표는 깊이를 쓴다
    SW_EXPECT_TRUE( desc._renderState._arrBlendTarget[0] == BlendTargetState::makeStraightAlpha() ); // 표는 섞지 않는다
    SW_EXPECT_TRUE( desc._renderState._cullMode == CullMode::None );                                 // 표는 뒷면 컬링이다
    SW_EXPECT_TRUE( desc._depthStencilFormat != RHIFormat::Unknown );

    RenderPipelineAsset noDepth;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::loadMeshState( noDepth, "_bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\" _cullMode=\"Front\"", "ForwardOpaque", false ) );
    FramePSOManagerTestAccess::applyPassRenderState( desc, "ForwardOpaque", &noDepth.getDesc()._listPass[0] );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( desc._renderState._bEnableDepthTest ) );
    SW_EXPECT_TRUE( desc._depthStencilFormat == RHIFormat::Unknown );
    SW_EXPECT_TRUE( desc._renderState._cullMode == CullMode::Front );
}

/** @brief [RenderPipelineAssetTest] XML 이 없는 내부 슬롯은 표의 값이다 */
SW_TEST_CASE( RenderPipelineAssetTest, InternalSlotsUseTheTable )
{
    RHIPipelineStateDesc desc{};
    FramePSOManagerTestAccess::applyPassRenderState( desc, "ForwardOpaqueNoDepthWrite", nullptr );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( desc._renderState._bEnableDepthTest ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( desc._renderState._bEnableDepthWrite ) );
    SW_EXPECT_TRUE( desc._renderState._cullMode == CullMode::Back );

    FramePSOManagerTestAccess::applyPassRenderState( desc, "Canvas", nullptr );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( desc._renderState._bEnableDepthTest ) );
    SW_EXPECT_TRUE( desc._renderState._arrBlendTarget[0] == BlendTargetState::makePremultipliedAlpha() );
    SW_EXPECT_TRUE( desc._renderState._cullMode == CullMode::None );
}

/** @brief [RenderPipelineAssetTest] 실행이 받아 줄 수 없는 조합은 무시하지 않고 읽기 오류다 */
SW_TEST_CASE( RenderPipelineAssetTest, ImpossibleStateIsRejected )
{
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" ); // 오타는 enum 이 읽기에서 거절한다
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassFullscreenCull" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassRequiredInputRole" ); // 아래 Tonemap 패스는 입력을 적지 않았다
    SW_EXPECT_LOG( "RenderPipelineAsset.PassDepthTestNoDepth" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassDepthWithoutTest" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassDepthWriteNoTest" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset asset;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Sideways\"" ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\" _cullMode=\"Back\"", "Tonemap", false ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, RenderPipelineTestUtil::kOpaqueState, "ForwardOpaque", false ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\" _cullMode=\"Back\"" ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"false\" _bEnableDepthWrite=\"true\" _cullMode=\"Back\"", "ForwardOpaque", false ) );
}

/**
 * @brief [RenderPipelineAssetTest] 표가 "XML 은 끌 수만 있다" 고 적은 칸(깊이 쓰기 · 앞면 컬링)은 켜거나 뒤집으면 로드 오류다 — 실행이 받지 않는 값을 조용히 PSO 에 넣지 않는다
 * @details 변이: 두 검사를 지우면 깊이를 쓰는 반투명 · 뒷면 컬링 메시 외곽선이 읽혀 마지막 두 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, TableOnlyStatesCannotBeTurnedOn )
{
    RenderPipelineAsset asset;
    SW_EXPECT_TRUE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Front\"", "MeshOutline" ) );
    SW_EXPECT_TRUE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"None\"", "MeshOutline" ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassDepthWriteNotWritable" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassCullFrontType" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Back\" _blendPreset=\"Transparent\"", "Transparent" ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Back\"", "MeshOutline" ) );
}

/** @brief [RenderPipelineAssetTest] 반투명의 블렌드를 끄는 것은 고를 수 있지만 경고한다 */
SW_TEST_CASE( RenderPipelineAssetTest, TransparentWithoutBlendWarns )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassBlendOff" );
    RenderPipelineAsset asset;
    SW_EXPECT_TRUE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"false\" _cullMode=\"Back\"", "Transparent" ) );
}

/**
 * @brief [RenderPipelineAssetTest] 안개 패스는 반투명 앞이고, 반투명 색 패스는 안개가 읽는 볼륨 · 공중 원근을 선언 없이 물려받는다. 반투명이 앞이면 로드 오류다
 * @details 반투명은 깊이를 쓰지 않아 안개 패스가 뒤의 불투명 거리로 입힌다(하늘 앞이면 안개 없음). 변이: `inheritFogInputs` 를 지우면 입력 단언이,
 *          `validateTranslucentAfterFog` 를 지우면 마지막 단언이 지고, 배포 파이프라인의 안개를 반투명 뒤로 옮기면 로드 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, TranslucentPassesFollowFogAndInheritItsInputs )
{
    const string_view arrPath[] = { "engine/pipelines/deferred/deferred_pipeline.xml", "engine/pipelines/forward/forward_pipeline.xml",
                                    "engine/pipelines/deferred/deferred_pipeline_order_independent.xml", "engine/pipelines/forward/forward_order_independent_pipeline.xml" };
    for ( const string_view path : arrPath )
    {
        RenderPipelineAsset engine;
        SW_REQUIRE_TRUE( engine.load( AssetID{ path }, SerializeFormat::XML ) );
        const RenderGraphPassDesc* pFog             = nullptr;
        uint32                     translucentCount = 0;
        for ( const RenderGraphPassDesc& pass : engine.getDesc()._listPass )
        {
            if ( pass._type == "Fog" )
                pFog = &pass;
            if ( RenderPassTypeInfo::find( pass._type ).usesTranslucentColor() == false )
                continue;
            ++translucentCount;
            SW_REQUIRE_TRUE( pFog != nullptr ); // 목록 순서가 그리는 순서다
            for ( const EngineTextureRole role : { EngineTextureRole::FogVolume, EngineTextureRole::SkyAerialPerspective } )
            {
                SW_EXPECT_TRUE( pFog->findInputByRole( role ) != nullptr );
                SW_EXPECT_TRUE( pass.findInputByRole( role ) != nullptr );
            }
        }
        SW_EXPECT_TRUE( translucentCount > 0 );
    }

    constexpr string_view kFogPass = "<RenderGraphPassDesc _name=\"Fog\" _type=\"Fog\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\" _blendPreset=\"Premultiplied\">"
                                     "<_listInput><item>SceneDepth</item></_listInput><_listOutput><item>SceneColor</item></_listOutput></RenderGraphPassDesc>";
    // 안개가 읽는 깊이를 쓰는 불투명 패스다 — 없으면 깊이를 여는 반투명이 쓰는 쪽이 되어 안개와 서로 기다린다.
    constexpr string_view kOpaquePass = "<RenderGraphPassDesc _name=\"Opaque\" _type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Back\">"
                                        "<_listOutput><item>SceneColor</item><item>SceneDepth</item></_listOutput></RenderGraphPassDesc>";
    string                xml         = RenderPipelineTestUtil::makeXML( "_type=\"Transparent\" _depthAttachment=\"SceneDepth\" _bEnableDepthTest=\"true\" _bEnableDepthWrite=\"false\" _blendPreset=\"Transparent\" _cullMode=\"Back\"" );
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::insertBefore( xml, "<RenderGraphPassDesc _name=\"Pass\"", kOpaquePass ) );

    string fogFirst = xml;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::insertBefore( fogFirst, "<RenderGraphPassDesc _name=\"Pass\"", kFogPass ) );
    RenderPipelineAsset ordered;
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( ordered, fogFirst ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassTranslucentBeforeFog" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    string fogLast = xml;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::insertBefore( fogLast, "</_listPass>", kFogPass ) );
    RenderPipelineAsset late;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( late, fogLast ) );
}

/** @brief [RenderPipelineAssetTest] 렌더 패스의 첨부가 파이프라인 첨부 앞에 합쳐져 패스가 그 첨부를 쓴다 */
SW_TEST_CASE( RenderPipelineAssetTest, RenderPassAttachmentsAreMerged )
{
    StringBuilder<constant::buffer::kMax256> passAttributes;
    passAttributes.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    const string        xml = RenderPipelineTestUtil::makeXML( passAttributes.view(), "",
                                                               "<_listRenderFeatureRef><item>engine/render/features/default.renderfeature.xml</item></_listRenderFeatureRef>", "" );
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, xml ) );
    const vector<RenderPassAttachment>& listAttachment = asset.getDesc()._listAttachment;
    SW_REQUIRE_EQUAL( size_t( 4 ), listAttachment.size() );
    SW_EXPECT_EQUAL( hashed_string( "SceneDepth" ), listAttachment[0]._name );
    SW_EXPECT_EQUAL( hashed_string( "ShadowMap" ), listAttachment[1]._name );
    SW_EXPECT_EQUAL( hashed_string( "LocalShadowMap" ), listAttachment[2]._name );
    SW_EXPECT_EQUAL( hashed_string( "SceneColor" ), listAttachment[3]._name );
}

/** @brief [RenderPipelineAssetTest] 읽지 못한 렌더 패스는 로드 실패이고, 파이프라인과 이름이 겹치는 첨부는 검증 오류다 */
SW_TEST_CASE( RenderPipelineAssetTest, BadRenderPassRefFails )
{
    SW_EXPECT_LOG( "Xml.FileNotFound" );
    SW_EXPECT_LOG( "RenderPipelineAsset.RenderPassRefNotLoaded" );
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentNameDuplicated" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    StringBuilder<constant::buffer::kMax256> passAttributesBuilder;
    passAttributesBuilder.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    const string_view   passAttributes = passAttributesBuilder.view();
    RenderPipelineAsset missing;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( missing, RenderPipelineTestUtil::makeXML( passAttributes, "", "<_listRenderFeatureRef><item>engine/render/nothing.renderfeature.xml</item></_listRenderFeatureRef>" ) ) );
    RenderPipelineAsset duplicated; // 기본 첨부에 SceneDepth 가 있고 렌더 패스에도 있다
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( duplicated, RenderPipelineTestUtil::makeXML( passAttributes, "", "<_listRenderFeatureRef><item>engine/render/features/default.renderfeature.xml</item></_listRenderFeatureRef>" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 실패한 다시 읽기는 앞서 읽은 서술을 그대로 둔다. 다 읽은 뒤 검사가 지거나 렌더 패스를 합친 뒤 지면 고친 서술이 남지 않는다
 * @details 변이: 입구가 `_desc` 에 바로 읽으면 셰이딩 방식이 Deferred 로, 첨부가 렌더 패스와 합친 넷으로 남아 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, FailedReloadKeepsTheLoadedDesc )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.ShadingModelPassMismatch" );
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentNameDuplicated" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    StringBuilder<constant::buffer::kMax256> passAttributesBuilder;
    passAttributesBuilder.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    const string_view   passAttributes = passAttributesBuilder.view();
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes ) ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), asset.getDesc()._listAttachment.size() );

    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes, "_shadingModel=\"Deferred\"" ) ) );
    SW_EXPECT_TRUE( asset.getDesc()._shadingModel == RenderPipelineShadingModel::Forward );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes, "", "<_listRenderFeatureRef><item>engine/render/features/default.renderfeature.xml</item></_listRenderFeatureRef>" ) ) );
    SW_EXPECT_EQUAL( size_t( 2 ), asset.getDesc()._listAttachment.size() );
    SW_EXPECT_TRUE( asset.getDesc()._listRenderFeatureRef.empty() );
}

/** @brief [RenderPipelineAssetTest] 대소문자만 다른 첨부 이름은 겹침이다 — 실행 때 첨부를 대소문자를 무시하는 이름으로 찾는다 */
SW_TEST_CASE( RenderPipelineAssetTest, AttachmentNamesDifferingOnlyInCaseAreDuplicates )
{
    SW_EXPECT_LOG( "Serialization.RepeatedKey" ); // 한 파일 안의 겹침은 읽기가 막는다(렌더 패스와 합쳐 생기는 겹침은 검증이 본다)
    StringBuilder<constant::buffer::kMax256> passAttributesBuilder;
    passAttributesBuilder.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    const string_view   passAttributes = passAttributesBuilder.view();
    const string        attachments    = "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                                         "<RenderPassAttachment _name=\"scenedepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>";
    RenderPipelineAsset asset;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes, "", "", attachments ) ) );
}

/** @brief [RenderPipelineAssetTest] 셰이딩 방식은 패스 구성과 맞아야 한다. 모르는 이름은 열거 읽기가 거절한다. 진입점은 적은 값을 그대로 가진다 */
SW_TEST_CASE( RenderPipelineAssetTest, ShadingModelMatchesPasses )
{
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" ); // `Ray` 는 `RenderPipelineShadingModel` 이 아니다
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_LOG( "RenderPipelineAsset.ShadingModelPassMismatch" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    StringBuilder<constant::buffer::kMax256> passAttributesBuilder;
    passAttributesBuilder.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _vertexEntryPoint=\"MyVS\" %#", RenderPipelineTestUtil::kOpaqueState );
    const string_view   passAttributes = passAttributesBuilder.view();
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes, "_shadingModel=\"Forward\"" ) ) );
    SW_EXPECT_EQUAL( string( "MyVS" ), asset.getDesc()._listPass[0]._vertexEntryPoint );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes, "_shadingModel=\"Deferred\"" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes, "_shadingModel=\"Ray\"" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 패스 종류는 종류 표의 이름이다 — 대소문자만 다른 이름은 같은 종류이고, 표에 없는 이름은 로드 오류다
 * @details 변이: `validate` 가 `validatePassTypesKnown` 을 먼저 돌리지 않으면 뒤 규칙의 `RenderPassTypeInfo::find` 가 모르는 이름에서 멈춘다(오류 로그가 아니라 프로세스 종료).
 */
SW_TEST_CASE( RenderPipelineAssetTest, UnknownPassTypeNameIsALoadError )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassTypeUnknown" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    StringBuilder<constant::buffer::kMax256> knownPassBuilder;
    knownPassBuilder.appendFormat( "_type=\"forwardopaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( knownPassBuilder.view(), "_shadingModel=\"Forward\"" ) ) );
    SW_EXPECT_TRUE( asset.hasPass( "ForwardOpaque" ) );
    StringBuilder<constant::buffer::kMax256> unknownPassBuilder;
    unknownPassBuilder.appendFormat( "_type=\"ForwardOpaqe\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( unknownPassBuilder.view(), "_shadingModel=\"Forward\"" ) ) );
}

namespace
{
    struct ComputePassTestUtil
    {
        static constexpr const utf8* kNoState = "_cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\"";

        /** @brief 컴퓨트 패스 하나의 파이프라인 XML 입니다. */
        static string makeXML( string_view attributes, string_view inputs, string_view outputs )
        {
            string xml = "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                         "<RenderPassAttachment _name=\"A\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                         "<RenderPassAttachment _name=\"B\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                         "<RenderPassAttachment _name=\"D\" _role=\"SceneDepthCopy\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                         "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" _type=\"Compute\" ";
            xml.append( attributes );
            xml += "><_listInput>";
            xml.append( inputs );
            xml += "</_listInput><_listOutput>";
            xml.append( outputs );
            xml += "</_listOutput></RenderGraphPassDesc></_listPass></RenderPipelineDesc>";
            return xml;
        }

        static string withShader( string_view extra = "" )
        {
            string attributes = "_shaderPath=\"dev/engine/shaders/custom/compute_channel_swap.hlsl\" ";
            attributes.append( kNoState );
            attributes += " ";
            attributes.append( extra );
            return attributes;
        }
    };

    struct VelocityTestUtil
    {
        /** @brief 패스 하나가 @p outputs 를 컬러 · 깊이 출력으로 쓰는 파이프라인입니다. 속도 첨부의 포맷은 @p velocityFormat 입니다. */
        static string makeXML( string_view passType, string_view outputs, string_view velocityFormat = "R16G16_FLOAT", string_view passState = RenderPipelineTestUtil::kOpaqueState )
        {
            string xml = "<RenderPipelineDesc _name=\"Velocity\"><_listAttachment>"
                         "<RenderPassAttachment _name=\"SceneColor\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                         "<RenderPassAttachment _name=\"SceneVelocity\" _role=\"Velocity\" _format=\"";
            xml.append( velocityFormat );
            xml += "\" _clearColor=\"0,0,0,0\" _loadOp=\"Clear\"/>"
                   "<RenderPassAttachment _name=\"SceneReactive\" _role=\"Reactive\" _format=\"R8_UNORM\" _clearColor=\"0,0,0,0\" _loadOp=\"Clear\"/>"
                   "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                   "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" _type=\"";
            xml.append( passType );
            xml += "\" _depthAttachment=\"SceneDepth\" ";
            xml.append( passState );
            xml += "><_listOutput>";
            xml.append( outputs );
            xml += "</_listOutput></RenderGraphPassDesc></_listPass></RenderPipelineDesc>";
            return xml;
        }
    };

    struct InputRoleTestUtil
    {
        /** @brief 첫 다운 단계(Scene → Bright) · 둘째 다운 단계(Bright → Mip2, 입력 역할 덮기 @p inputRoles) · 합성(Scene + Bright → Out)의 파이프라인 XML 입니다. */
        static string makeXML( string_view inputRoles )
        {
            static constexpr const utf8*              kState = "_vertexEntryPoint=\"VSMain\" _pixelEntryPoint=\"PSMain\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\"";
            StringBuilder<constant::buffer::kMax4096> xml;
            xml.append( "<RenderPipelineDesc _name=\"InputRole\"><_listAttachment>"
                        "<RenderPassAttachment _name=\"Scene\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                        "<RenderPassAttachment _name=\"Bright\" _role=\"BloomBright\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\" _resolutionDivisor=\"2\"/>"
                        "<RenderPassAttachment _name=\"Mip2\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\" _resolutionDivisor=\"4\"/>"
                        "<RenderPassAttachment _name=\"Out\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                        "</_listAttachment><_listPass>" );
            xml.appendFormat( "<RenderGraphPassDesc _name=\"Down1\" _type=\"BloomDownsample\" %#><_listInput><item>Scene</item></_listInput><_listOutput><item>Bright</item></_listOutput></RenderGraphPassDesc>", kState );
            xml.appendFormat( "<RenderGraphPassDesc _name=\"Down2\" _type=\"BloomDownsample\" %#><_listInput><item>Bright</item></_listInput><_listInputRole>%#</_listInputRole>"
                              "<_listOutput><item>Mip2</item></_listOutput><_listPermutation><item>SW_BLOOM_PYRAMID_DOWN=1</item></_listPermutation></RenderGraphPassDesc>",
                              kState, inputRoles );
            xml.appendFormat( "<RenderGraphPassDesc _name=\"Composite\" _type=\"Bloom\" %#><_listInput><item>Scene</item><item>Bright</item></_listInput><_listOutput><item>Out</item></_listOutput></RenderGraphPassDesc>",
                              kState );
            xml.append( "</_listPass></RenderPipelineDesc>" );
            return xml.toString();
        }

        /** @brief 이름이 @p passName 인 패스의 입력 @p inputName 이 해석된 역할입니다. 없으면 Invalid 입니다. */
        static EngineTextureRole findInputRole( const RenderPipelineAsset& asset, string_view passName, string_view inputName )
        {
            const RenderGraphPassDesc* pPass = VectorUtil::findIf( asset.getDesc()._listPass, [passName]( const RenderGraphPassDesc& pass )
            { return pass._name == hashed_string( passName ); } );
            if ( pPass == nullptr )
                return EngineTextureRole::Invalid;
            const RenderGraphPassDesc::ResolvedAttachment* pInput = VectorUtil::findIf( pPass->_listResolvedInput, [inputName]( const RenderGraphPassDesc::ResolvedAttachment& input )
            { return input._attachment.view() == inputName; } );
            return pInput != nullptr ? pInput->_role : EngineTextureRole::Invalid;
        }
    };

    struct OrderIndependentTestUtil
    {
        /** @brief 가중 누적 패스와 정렬 반투명 패스가 있는 파이프라인 XML 입니다. @p outputs 는 누적 패스의 출력, @p transparentAttributes 는 정렬 반투명 패스에 더할 칸입니다. */
        static string makeXML( string_view outputs, string_view transparentAttributes )
        {
            static constexpr const utf8*              kState = "_depthAttachment=\"SceneDepth\" _vertexEntryPoint=\"VSMain\" _pixelEntryPoint=\"PSMain\" _cullMode=\"Back\" _bEnableDepthTest=\"true\" _bEnableDepthWrite=\"false\"";
            StringBuilder<constant::buffer::kMax4096> xml;
            xml.append( "<RenderPipelineDesc _name=\"OrderIndependent\"><_listAttachment>"
                        "<RenderPassAttachment _name=\"SceneColor\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                        "<RenderPassAttachment _name=\"Accumulation\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                        "<RenderPassAttachment _name=\"Weight\" _role=\"SourceColor\" _format=\"R16G16_FLOAT\" _clearColor=\"0,0,0,0\" _loadOp=\"Clear\"/>"
                        "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                        "</_listAttachment><_listPass>" );
            xml.appendFormat( "<RenderGraphPassDesc _name=\"Accumulate\" _type=\"WeightedTransparent\" %# _blendPreset=\"Additive\"><_listInput><item>SceneDepth</item></_listInput>"
                              "<_listOutput>%#</_listOutput></RenderGraphPassDesc>",
                              kState, outputs );
            xml.appendFormat( "<RenderGraphPassDesc _name=\"Transparent\" _type=\"Transparent\" %# _blendPreset=\"Transparent\" %#><_listInput><item>SceneColor</item><item>SceneDepth</item></_listInput>"
                              "<_listOutput><item>SceneColor</item></_listOutput></RenderGraphPassDesc>",
                              kState, transparentAttributes );
            xml.append( "</_listPass></RenderPipelineDesc>" );
            return xml.toString();
        }
    };

    struct MultisampleTestUtil
    {
        /**
         * @brief 멀티샘플 색 · 깊이에 그리고 단일 샘플 색에 푸는 파이프라인 XML 입니다.
         * @param depthSampleCount 깊이 첨부의 샘플 수입니다(색은 4).
         * @param resolvedFormat 푸는 대상의 형식입니다.
         * @param readInput 뒤의 전체 화면 패스가 읽는 첨부입니다.
         */
        static string makeXML( uint32 depthSampleCount, string_view resolvedFormat, string_view readInput )
        {
            StringBuilder<constant::buffer::kMax4096> xml;
            xml.append( "<RenderPipelineDesc _name=\"Multisample\"><_listAttachment>"
                        "<RenderPassAttachment _name=\"ColorMultisample\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\" _sampleCount=\"4\"/>" );
            xml.appendFormat( "<RenderPassAttachment _name=\"DepthMultisample\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\" _sampleCount=\"%#\"/>"
                              "<RenderPassAttachment _name=\"SceneColor\" _role=\"SourceColor\" _format=\"%#\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>",
                              depthSampleCount, resolvedFormat );
            xml.append( "<RenderPassAttachment _name=\"Output\" _role=\"SourceColor\" _format=\"R8G8B8A8_UNORM\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                        "</_listAttachment><_listPass>"
                        "<RenderGraphPassDesc _name=\"Opaque\" _type=\"ForwardOpaque\" _depthAttachment=\"DepthMultisample\" _vertexEntryPoint=\"VSMain\" _pixelEntryPoint=\"PSMain\""
                        " _cullMode=\"Back\" _bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\"><_listInput />"
                        "<_listOutput><item>ColorMultisample</item><item>DepthMultisample</item></_listOutput></RenderGraphPassDesc>"
                        "<RenderGraphPassDesc _name=\"Resolve\" _type=\"SceneColorCopy\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\">"
                        "<_listInput><item>ColorMultisample</item></_listInput><_listOutput><item>SceneColor</item></_listOutput></RenderGraphPassDesc>" );
            xml.appendFormat( "<RenderGraphPassDesc _name=\"Read\" _type=\"Fullscreen\" _inputBinding=\"Name\" _shaderPath=\"dev/engine/shaders/custom/fullscreen_trail.hlsl\" %#><_listInput><item>%#</item></_listInput><_listOutput><item>Output</item></_listOutput></RenderGraphPassDesc>"
                              "</_listPass></RenderPipelineDesc>",
                              ComputePassTestUtil::kNoState, readInput );
            return xml.toString();
        }
    };

    struct PostMaterialTestUtil
    {
        /** @brief HDR 원본 → 톤맵 → 후처리 머티리얼 패스 @p passes 를 가진 파이프라인 XML 입니다(패스는 목록 안에 그대로 넣는다). */
        static string makeXML( string_view passes )
        {
            string xml = "<RenderPipelineDesc _name=\"PostMaterial\"><_listAttachment>"
                         "<RenderPassAttachment _name=\"HDR\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                         "<RenderPassAttachment _name=\"HDRPost\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                         "<RenderPassAttachment _name=\"HDRAgain\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                         "<RenderPassAttachment _name=\"LDR\" _role=\"SourceColor\" _format=\"R8G8B8A8_UNORM\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                         "</_listAttachment><_listPass>";
            xml.append( passes );
            xml.append( "</_listPass></RenderPipelineDesc>" );
            return xml;
        }

        /** @brief 패스 하나입니다. @p extra 는 패스 칸(자리 · 셰이더)이다. */
        static string makePass( string_view name, string_view type, string_view extra, string_view input, string_view output )
        {
            string pass = "<RenderGraphPassDesc _name=\"";
            pass.append( name ).append( "\" _type=\"" ).append( type ).append( "\" " ).append( extra );
            pass.append( " _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\"><_listInput><item>" ).append( input );
            pass.append( "</item></_listInput><_listOutput><item>" ).append( output ).append( "</item></_listOutput></RenderGraphPassDesc>" );
            return pass;
        }
    };

    struct FrameGraphTestUtil
    {
        /** @brief 메시 패스 하나에 프레임 자원 · 프레임 패스를 더한 파이프라인 XML 입니다. @p resources · @p framePasses 는 목록 안에 그대로 넣습니다. */
        static string makeXML( string_view resources, string_view framePasses )
        {
            string extra = "<_listResource>";
            extra.append( resources );
            extra += "</_listResource><_listFramePass>";
            extra.append( framePasses );
            extra += "</_listFramePass>";
            StringBuilder<constant::buffer::kMax256> passAttributes;
            passAttributes.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
            return RenderPipelineTestUtil::makeXML( passAttributes.view(), "", extra );
        }

        static constexpr const utf8* kResources = "<RenderGraphResourceDesc _name=\"InstanceBuffer\" _type=\"External\"/>"
                                                  "<RenderGraphResourceDesc _name=\"CullResults\" _type=\"External\"/>"
                                                  "<RenderGraphResourceDesc _name=\"HZB\" _type=\"Persistent\"/>";
        static constexpr const utf8* kCullPass  = "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listInput><item>InstanceBuffer</item><item>HZB</item></_listInput>"
                                                  "<_listOutput><item>CullResults</item></_listOutput></RenderGraphPassDesc>";
    };

    /** @brief 입력 하나(`g_SceneColorIndex`)와 값 하나(`g_Strength`)를 이름으로 채우는 풀스크린 패스입니다(로드가 채우는 해석 칸만 손으로 둔다). */
    RenderGraphPassDesc makeNamedFullscreenPass()
    {
        RenderGraphPassDesc pass{};
        pass._name = "Trail";
        pass._type = "Fullscreen";
        RenderGraphPassDesc::ResolvedAttachment input{};
        input._indexConstant = hashed_string( "g_SceneColorIndex" );
        pass._listResolvedInput.push_back( input );
        RenderPassValue value{};
        value._resolvedConstant = hashed_string( "g_Strength" );
        pass._listValue.push_back( value );
        return pass;
    }

    /** @brief 엔진 칸 하나 · 표지 · 덧붙인 칸 @p users 를 차례로 둔 PassCB 멤버입니다. */
    vector<ShaderVariableInfo> makePassCbMembers( const vector<string>& listUser )
    {
        vector<ShaderVariableInfo> listMember;
        listMember.push_back( ShaderVariableInfo{ "g_ViewProj", 0, 64, ShaderVariableUsage::Unknown, ShaderScalarType::Float, 4, 4 } );
        listMember.push_back( ShaderVariableInfo{ shaderslot::kPassUserParamsBegin, 64, 4, ShaderVariableUsage::Unknown, ShaderScalarType::Uint } );
        uint32 offset = 68;
        for ( const string& name : listUser )
        {
            listMember.push_back( ShaderVariableInfo{ name, offset, 4, ShaderVariableUsage::Unknown, ShaderScalarType::Uint } );
            offset += 4;
        }
        return listMember;
    }
} // namespace

/**
 * @brief [RenderPipelineAssetTest] 그래프 순환은 로드 오류다 — 첫 패스가 둘째 패스의 출력을 읽고 둘째가 첫째의 출력을 읽는다. 한 방향으로 이으면 읽힌다
 * @details 변이: 로드의 시험 컴파일(`validateGraphsCompile`)을 지우면 순환 파이프라인이 읽혀 마지막 단언이 진다(그때까지 순환은 첫 프레임의 그래프 묶기에서 로그로만 나왔다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, GraphCycleIsALoadError )
{
    const auto makeTwoComputeXML = []( string_view secondInput )
    {
        StringBuilder<constant::buffer::kMax2048> xml;
        xml.append( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                    "<RenderPassAttachment _name=\"A\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "<RenderPassAttachment _name=\"B\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "<RenderPassAttachment _name=\"C\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "</_listAttachment><_listPass>" );
        xml.appendFormat( "<RenderGraphPassDesc _name=\"First\" _type=\"Compute\" %#><_listInput><item>A</item></_listInput><_listOutput><item>B</item></_listOutput></RenderGraphPassDesc>",
                          ComputePassTestUtil::withShader() );
        xml.appendFormat( "<RenderGraphPassDesc _name=\"Second\" _type=\"Compute\" %#><_listInput><item>%#</item></_listInput><_listOutput><item>A</item></_listOutput></RenderGraphPassDesc>",
                          ComputePassTestUtil::withShader(), secondInput );
        xml.append( "</_listPass></RenderPipelineDesc>" );
        return xml.toString();
    };
    RenderPipelineAsset chain; // 둘째는 C 를 읽는다 — 첫째가 둘째의 출력(A)을 읽는 간선 하나라 순서가 선다(둘째 → 첫째)
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( chain, makeTwoComputeXML( "C" ) ) );

    SW_EXPECT_LOG( "Renderer.GraphCycle" );
    SW_EXPECT_LOG( "RenderPipelineAsset.ViewGraphDoesNotCompile" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset cycle; // 둘째가 첫째의 출력(B)을 읽고, 첫째는 앞서 쓰는 패스가 없는 A 를 둘째의 쓰기에서 읽는다
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( cycle, makeTwoComputeXML( "B" ) ) );
}

/** @brief [RenderPipelineAssetTest] 컴퓨트 패스: 셰이더 · 입력 · 출력 하나면 읽힌다. 진입점은 적은 값이다 */
SW_TEST_CASE( RenderPipelineAssetTest, ComputePassLoads )
{
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, ComputePassTestUtil::makeXML( ComputePassTestUtil::withShader( "_computeEntryPoint=\"MyCS\"" ), "<item>A</item>", "<item>B</item>" ) ) );
    const RenderGraphPassDesc& pass = asset.getDesc()._listPass[0];
    SW_EXPECT_TRUE( pass._type == "Compute" );
    SW_EXPECT_EQUAL( string( "MyCS" ), pass._computeEntryPoint );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Compute" ).isPipelineComputePass() );
}

/**
 * @brief [RenderPipelineAssetTest] 첨부 참조의 대소문자는 실행(`hashed_string`)과 같은 규칙으로 본다 — `a` 입력은 선언한 첨부 `A` 다
 * @details 변이: 검증의 첨부 찾기를 대소문자 구분으로 되돌리면 없는 첨부로 거절되어 첫 단언이 진다(실행은 같은 첨부를 집는다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, AttachmentReferenceIgnoresCaseLikeExecution )
{
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, ComputePassTestUtil::makeXML( ComputePassTestUtil::withShader(), "<item>a</item>", "<item>B</item>" ) ) );
    SW_EXPECT_TRUE( asset.getDesc()._listPass[0]._listResolvedInput[0]._attachment == hashed_string( "A" ) );
}

/**
 * @brief [RenderPipelineAssetTest] 패스 입력 · 출력 이름끼리도 실행과 같은 규칙으로 견준다 — `b` 를 읽고 `B` 에 쓰는 컴퓨트 패스는 같은 첨부를 읽고 쓴다
 * @details 변이: 입출력 칸을 `string` 으로 되돌리면 출력 목록 검사가 대소문자를 구분해 이 선언이 읽혀 단언이 진다(실행은 한 첨부를 읽고 쓴다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, PassInputOutputNamesIgnoreCaseLikeExecution )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeInputIsOutput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset asset;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, ComputePassTestUtil::makeXML( ComputePassTestUtil::withShader(), "<item>b</item>", "<item>B</item>" ) ) );
}

/** @brief [RenderPipelineAssetTest] 컴퓨트 패스: 실행이 받아 줄 수 없는 선언은 읽기 오류다. 진입점 칸은 컴퓨트 패스만 쓴다 */
SW_TEST_CASE( RenderPipelineAssetTest, ComputePassRejectsBadDeclarations )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeNeedsShader" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeOneOutput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeTooManyInputs" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeDepthInput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeInputIsOutput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeBlend" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeEntryOnCompute" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    SW_EXPECT_LOG( "Renderer.PassNoColorOutput" );
    using Util = ComputePassTestUtil;
    RenderPipelineAsset asset;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kNoState, "", "<item>B</item>" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::withShader(), "", "" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::withShader(), "<item>A</item><item>A</item><item>A</item>", "<item>B</item>" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::withShader(), "<item>D</item>", "<item>B</item>" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::withShader(), "<item>B</item>", "<item>B</item>" ) ) );
    const string blended = "_shaderPath=\"dev/engine/shaders/custom/compute_channel_swap.hlsl\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\" _blendPreset=\"Transparent\"";
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( blended, "", "<item>B</item>" ) ) );
    StringBuilder<constant::buffer::kMax256> passAttributes;
    passAttributes.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _computeEntryPoint=\"CSMain\" %#", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes.view() ) ) );
}

/** @brief [RenderPipelineAssetTest] 선택 스테이지: 패스 칸의 진입점을 그대로 가진다. 헐은 도메인과 함께 적고, 머티리얼 셰이더로 그리는 패스 · 컴퓨트 패스에는 쓸 수 없다 */
SW_TEST_CASE( RenderPipelineAssetTest, OptionalStagesFollowTheRules )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassHullNeedsDomain" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassOptionalStageNotAllowed" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassCapabilityNotDeclared" ); // 아래 거절 셋은 스테이지 능력도 밝히지 않았다
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset stages;
    SW_REQUIRE_TRUE( stages.load( AssetID{ string_view( "dev/engine/pipelines/tessellation_stage_pipeline.xml" ) }, SerializeFormat::XML ) );
    bool bFoundHull = false;
    for ( const RenderGraphPassDesc& pass : stages.getDesc()._listPass )
    {
        if ( pass._hullEntryPoint.empty() == false )
        {
            bFoundHull = true;
            SW_EXPECT_EQUAL( string( "HSMain" ), pass._hullEntryPoint );
            SW_EXPECT_EQUAL( string( "DSMain" ), pass._domainEntryPoint );
        }
    }
    SW_EXPECT_TRUE( bFoundHull );

    RenderPipelineAsset                      asset;
    StringBuilder<constant::buffer::kMax256> hullPass;
    hullPass.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %# _hullEntryPoint=\"HSMain\"", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( hullPass.view() ) ) ); // 도메인이 없고 머티리얼 패스다
    StringBuilder<constant::buffer::kMax256> geometryPass;
    geometryPass.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %# _geometryEntryPoint=\"GSMain\"", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( geometryPass.view() ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, ComputePassTestUtil::makeXML( ComputePassTestUtil::withShader( "_geometryEntryPoint=\"GSMain\"" ), "", "<item>B</item>" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 파이프라인이 밝힌 장치 능력을 백엔드 정적 능력 표마다 대조한다. 그 능력이 없는 백엔드만 거절하고, 밝히지 않았거나 남긴 능력은 로드 오류다
 * @details 변이: `computeRequiredCapabilities` 가 지오메트리 진입점을 보지 않으면 마지막 묶음의 밝히지 않은 패스가 읽힌다. 대조가 지오메트리 칸을 빠뜨리면 WebGPU 줄이 진다.
 *          엔진 파이프라인과 이름 바인딩 파이프라인(풀스크린 · 컴퓨트 — 에뮬은 머티리얼 칸 띠를 빌린다) 줄은 모든 백엔드에서 돌아야 한다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, RequiredCapabilitiesMatchBackendTables )
{
    struct BackendCase
    {
        RHIBackend           _backend;
        RenderPassCapability _geometry;     ///< 지오메트리 스테이지 파이프라인에서 빠진 능력
        RenderPassCapability _tessellation; ///< 헐 · 도메인 스테이지 파이프라인에서 빠진 능력
    };
    constexpr RenderPassCapability kNone      = RenderPassCapability::None;
    constexpr BackendCase          kArrCase[] = {
        {RHIBackend::DirectX11,                               kNone,                                    kNone},
        {RHIBackend::DirectX12,                               kNone,                                    kNone},
        {   RHIBackend::Vulkan,                               kNone,                                    kNone}, // 정적 표는 후보다 — dzn 처럼 테셀레이션이 없는 장치는 장치 값으로 거절한다
        {   RHIBackend::OpenGL,                               kNone,                                    kNone},
        {   RHIBackend::WebGPU, RenderPassCapability::GeometryStage, RenderPassCapability::TessellationStages},
    };
    static_assert( SW_COUNT_OF( kArrCase ) == SW_COUNT_OF( RHIBackendInfoTable::kArrInfo ), "one row per backend" );
    RenderPipelineAsset geometry;
    RenderPipelineAsset tessellation;
    SW_REQUIRE_TRUE( geometry.load( AssetID{ string_view( "dev/engine/pipelines/geometry_stage_pipeline.xml" ) }, SerializeFormat::XML ) );
    SW_REQUIRE_TRUE( tessellation.load( AssetID{ string_view( "dev/engine/pipelines/tessellation_stage_pipeline.xml" ) }, SerializeFormat::XML ) );
    for ( const BackendCase& row : kArrCase )
    {
        const RHICapabilities caps  = RHIAvailability::getStaticCapabilities( row._backend );
        const utf8* const     pName = RHIBackendInfoTable::find( row._backend )->_pName;
        SW_EXPECT_TRUE_MSG( geometry.findUnsupportedCapabilities( caps ) == row._geometry, pName );
        SW_EXPECT_TRUE_MSG( tessellation.findUnsupportedCapabilities( caps ) == row._tessellation, pName );
    }
    vector<string> listEveryBackendPipeline = RenderPipelineTestUtil::collectPipelineIDs( false );
    listEveryBackendPipeline.push_back( "dev/engine/pipelines/fullscreen_pass_pipeline.xml" ); // 이름 바인딩 파이프라인도 에뮬 백엔드에서 돈다(머티리얼 칸 띠)
    for ( const string& id : listEveryBackendPipeline )
    {
        RenderPipelineAsset shipped;
        SW_REQUIRE_TRUE_MSG( shipped.load( AssetID{ string_view( id ) }, SerializeFormat::XML ), id.c_str() );
        for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
        {
            SW_EXPECT_TRUE_MSG( shipped.findUnsupportedCapabilities( info._capabilities ) == kNone, id.c_str() );
        }
    }

    SW_EXPECT_LOG( "RenderPipelineAsset.PassCapabilityNotDeclared" );
    SW_EXPECT_LOG( "RenderPipelineAsset.CapabilityDeclaredButUnused" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    using Util                   = ComputePassTestUtil;
    const string_view   kRootEnd = "><_listAttachment>";
    RenderPipelineAsset asset;
    const string        named = Util::makeXML( Util::withShader( "_inputBinding=\"Name\"" ), "<item>A</item>", "<item>B</item>" );
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( asset, named ) ); // 이름 바인딩 컴퓨트는 능력을 요구하지 않는다
    // geometry_stage_pipeline.xml 에서 능력 선언만 뺐다 — 지오메트리 스테이지를 쓰는 패스가 밝히지 않았다
    const string undeclared = "<RenderPipelineDesc _base=\"guid:c755b53333008817343dd6bd2fea1ed9\" _name=\"Test\"><_listPass>"
                              "<RenderGraphPassDesc _name=\"Tonemap\" _vertexEntryPoint=\"\" _geometryEntryPoint=\"GSMain\" _hullEntryPoint=\"\" _domainEntryPoint=\"\" />"
                              "</_listPass></RenderPipelineDesc>";
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, undeclared ) );
    string role = Util::makeXML( Util::withShader(), "<item>A</item>", "<item>B</item>" );
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::insertBefore( role, kRootEnd, " _requiredCapabilities=\"GeometryStage\"" ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, role ) ); // 지오메트리 스테이지를 쓰는 패스가 없다
}

/**
 * @brief [RenderPipelineAssetTest] 백버퍼 클리어 색은 파이프라인 칸이다 — 적지 않으면 기본값, 적으면 그 값이고, 어느 첨부 이름에도 기대지 않는다
 * @details 결함: 렌더러가 `SceneColor` 이름의 첨부 클리어 색을 빌려, 그 이름이 없는 파이프라인(디퍼드)은 앞에 고른 파이프라인의 색을 그대로 들었다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, BackBufferClearColorIsAPipelineField )
{
    using Util                   = ComputePassTestUtil;
    const string_view   kRootEnd = "><_listAttachment>";
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::withShader(), "<item>A</item>", "<item>B</item>" ) ) );
    SW_EXPECT_NEAR( asset.getDesc()._backBufferClearColor._x, 0.12f, 0.0f );
    string written = Util::makeXML( Util::withShader(), "<item>A</item>", "<item>B</item>" );
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::insertBefore( written, kRootEnd, " _backBufferClearColor=\"0.5,0.25,0,1\"" ) );
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, written ) );
    SW_EXPECT_NEAR( asset.getDesc()._backBufferClearColor._x, 0.5f, 0.0f );
    SW_EXPECT_NEAR( asset.getDesc()._backBufferClearColor._y, 0.25f, 0.0f );
}

/** @brief [RenderPipelineAssetTest] 엔진 파이프라인이 모두 렌더 패스를 합쳐 검증을 통과한다. 디퍼드 반투명은 섞는다 */
SW_TEST_CASE( RenderPipelineAssetTest, ShippedPipelinesLoad )
{
    for ( const string& id : RenderPipelineTestUtil::collectPipelineIDs( true ) )
    {
        RenderPipelineAsset asset;
        SW_EXPECT_TRUE_MSG( asset.load( AssetID{ string_view( id ) }, SerializeFormat::XML ), id.c_str() );
    }
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ) }, SerializeFormat::XML ) );
    for ( const RenderGraphPassDesc& pass : deferred.getDesc()._listPass )
    {
        if ( pass._type == "Transparent" )
            SW_EXPECT_TRUE( pass._resolvedRenderState.isAnyBlendEnabled() );
        // 디퍼드 조명은 G버퍼 패스가 장면 색에 먼저 적은 자체 발광 위에 더한다(G버퍼 명세 판 3).
        if ( pass._type == "Lighting" )
            SW_EXPECT_TRUE( pass._resolvedRenderState.isAnyBlendEnabled() );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 렌더 패스 묶음은 다음 오프너가 같은 첨부 집합을 텍스처로 읽지 않고 열 때만 켠다(포워드: 외곽선 둘 · 하늘, 안개 · 왜곡 적용, 강조 · 플레어, Present · Canvas).
 *        변이: 집합 비교 · 읽기 검사 · 읽기만 하는 패스 건너뛰기 중 하나를 빼면 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, RenderPassGroupsFollowTheNextOpener )
{
    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( forward.load( AssetID{ string_view( "engine/pipelines/forward/forward_pipeline.xml" ) }, SerializeFormat::XML ) );
    const auto isSuspendSet = [&forward]( string_view passName )
    {
        for ( const RenderGraphPassDesc& pass : forward.getDesc()._listPass )
        {
            if ( pass._name == hashed_string( passName ) )
                return pass._bSuspendRenderPass != SW_FALSE;
        }
        SW_EXPECT_TRUE_MSG( false, string( passName ).c_str() ); // 기준 파이프라인의 패스 이름이 바뀌었다
        return false;
    };
    SW_EXPECT_FALSE( isSuspendSet( "ForwardOpaque" ) );   // 속도 컬러가 더 있다 — 다음 오프너(외곽선)와 첨부 집합이 다르다
    SW_EXPECT_TRUE( isSuspendSet( "MeshOutline" ) );      // 장면 색 · 깊이 입력은 자기가 여는 첨부라 읽기가 아니다
    SW_EXPECT_TRUE( isSuspendSet( "HighlightOutline" ) ); // 볼륨 구름은 장면 깊이를 읽기만 해 건너뛰고 하늘이 잇는다
    SW_EXPECT_FALSE( isSuspendSet( "Sky" ) );             // 다음 오프너(안개)는 깊이를 붙이지 않는다
    SW_EXPECT_TRUE( isSuspendSet( "Fog" ) );              // 장면 색 사본은 읽기만 해 건너뛰고 왜곡 적용이 잇는다(사본이 도는 프레임은 읽기 전이가 닫는다)
    SW_EXPECT_FALSE( isSuspendSet( "DistortionApply" ) ); // 다음 오프너(반투명)는 깊이 · 속도 · 반응 마스크를 더 붙인다
    SW_EXPECT_FALSE( isSuspendSet( "Transparent" ) );     // 다음 오프너(감각 외곽선)는 깊이를 붙이지 않는다
    SW_EXPECT_TRUE( isSuspendSet( "HighlightSense" ) );
    SW_EXPECT_FALSE( isSuspendSet( "LensFlare" ) ); // 장면 색을 다시 여는 패스가 없다
    SW_EXPECT_TRUE( isSuspendSet( "Present" ) );
    SW_EXPECT_FALSE( isSuspendSet( "Canvas" ) );
    SW_EXPECT_FALSE( isSuspendSet( "Shadow" ) ); // 다음 오프너가 없다(그림자 맵은 읽기만 한다)
}

/**
 * @brief [RenderPipelineAssetTest] 읽는 쪽이 없는 첨부는 마지막으로 여는 패스가 버리고(DontCare) 한 렌더 패스 묶음 안에서만 사는 첨부로 적힌다. 장면 깊이는 엔진이 다음 프레임에 읽어 버리지 않는다.
 *        기준 파이프라인(포워드 · 디퍼드)의 첨부는 모두 XML 이 읽어 버리는 것이 없다 — 그림이 그대로다.
 *        변이: 엔진 읽기 역할 · 텍스처 입력 검사 중 하나를 빼면 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, UnreadAttachmentIsDiscardedAfterItsLastOpener )
{
    RenderPipelineAsset single;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::loadMeshState( single, RenderPipelineTestUtil::kOpaqueState ) );
    const RenderGraphPassDesc&          pass           = single.getDesc()._listPass[0];
    const vector<RenderPassAttachment>& listAttachment = single.getDesc()._listAttachment;
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listAttachment.size() ) );
    SW_EXPECT_TRUE( pass.canDiscardAttachment( hashed_string( "SceneColor" ) ) );  // 이 패스가 유일한 오프너이고 읽는 패스가 없다
    SW_EXPECT_FALSE( pass.canDiscardAttachment( hashed_string( "SceneDepth" ) ) ); // 장면 깊이 역할은 엔진 읽기(깊이 기록 · HZB)다
    SW_EXPECT_FALSE( pass.canDiscardAttachment( hashed_string{} ) );
    SW_EXPECT_TRUE( listAttachment[0].isMemoryless( true ) ); // 지연 할당 메모리가 있는 장치(타일 GPU)만 메모리 없는 텍스처다
    SW_EXPECT_FALSE( listAttachment[0].isMemoryless( false ) );
    SW_EXPECT_FALSE( listAttachment[1].isMemoryless( true ) );

    for ( const utf8* pPath : { "engine/pipelines/forward/forward_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline.xml" } )
    {
        RenderPipelineAsset shipped;
        SW_REQUIRE_TRUE_MSG( shipped.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        for ( const RenderGraphPassDesc& shippedPass : shipped.getDesc()._listPass )
        {
            for ( const hashed_string& name : shippedPass._listDiscardedAttachment )
            {
                SW_EXPECT_TRUE_MSG( false, name.c_str() ); // 읽는 쪽이 없어진 첨부다 — 의도한 것이면 골든으로 그림이 같은지 본다
            }
        }
        for ( const RenderPassAttachment& attachment : shipped.getDesc()._listAttachment )
        {
            SW_EXPECT_TRUE_MSG( attachment._bRenderPassLocal == SW_FALSE, attachment._name.c_str() );
        }
    }
}

/** @brief [RenderPipelineAssetTest] 부모를 가리키는 파이프라인은 부모 패스 위에 차이만 얹어 읽힌다(forwardtoon 은 forward 에서 피사계 심도를 지우고 톤맵 자리의 블룸 · 외곽선 · 톤맵 define 을 화면 부호화 하나로 바꾼다) */
SW_TEST_CASE( RenderPipelineAssetTest, ChildPipelineMergesItsBase )
{
    RenderPipelineAsset toon;
    SW_REQUIRE_TRUE( toon.load( AssetID{ "engine/pipelines/forward/forward_toon_pipeline.xml" }, SerializeFormat::XML ) );
    SW_EXPECT_EQUAL( string( "ForwardToonPipeline" ), toon.getDesc()._name );
    const vector<RenderGraphPassDesc>& listPass = toon.getDesc()._listPass;
    SW_EXPECT_FALSE( ContainerUtil::containsIf( listPass, []( const RenderGraphPassDesc& pass )
    { return pass._name == hashed_string( "DepthOfField" ); } ) );
    const RenderGraphPassDesc* pTonemap = VectorUtil::findIf( listPass, []( const RenderGraphPassDesc& pass )
    { return pass._name == hashed_string( "Tonemap" ); } );
    SW_REQUIRE_TRUE( pTonemap != nullptr );
    // 부모가 나중에 더한 define(FXAA 등)은 물려받으니 개수가 아니라 지운 것 · 더한 것만 본다.
    for ( const utf8* pRemoved : { "SW_POST_BLOOM=1", "SW_POST_OUTLINE=1", "SW_POST_TONEMAP=1" } )
    {
        SW_EXPECT_FALSE_MSG( VectorUtil::contains( pTonemap->_listPermutation, string( pRemoved ) ), pRemoved );
    }
    SW_EXPECT_TRUE( VectorUtil::contains( pTonemap->_listPermutation, string( "SW_POST_DISPLAY_ENCODE=1" ) ) );
    SW_EXPECT_EQUAL( string( "engine/shaders/post/post_chain.hlsl" ), pTonemap->_shaderPath.path() ); // 적지 않은 칸은 부모 것
}

/**
 * @brief [RenderPipelineAssetTest] 퍼뮤테이션 · 렌더 패스 참조는 글이 열쇠인 목록이다 — 자식은 하나씩 더하고 지우며, 부모의 나머지 원소를 물려받는다
 * @details 규칙 표(쿠킹)와 리플렉션(개발 실행)이 같은 규칙을 낸다. 열쇠가 없으면 자식이 적은 목록이 부모 목록을 통째로 바꿔 `B=1` · `b.xml` 이 사라진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, TextListsMergeItemByItem )
{
    const DataInheritanceSchema  schema = DataInheritanceSchema::makeFromType( *RenderPipelineDesc::StaticType() );
    const DataInheritanceSchema* pPass  = schema.findField( "_listPass" );
    SW_REQUIRE_TRUE( pPass != nullptr );
    const DataInheritanceSchema* pPermutation = pPass->findField( "_listPermutation" );
    SW_REQUIRE_TRUE( pPermutation != nullptr );
    SW_EXPECT_EQUAL( string( DataInheritanceSchema::kTextKey ), pPermutation->_keyAttribute );
    SW_EXPECT_EQUAL( string( "_name" ), pPass->_keyAttribute ); // 글 목록의 열쇠가 패스의 열쇠를 가리지 않는다
    const DataInheritanceSchema* pRef = schema.findField( "_listRenderFeatureRef" );
    SW_REQUIRE_TRUE( pRef != nullptr );
    SW_EXPECT_EQUAL( string( DataInheritanceSchema::kTextKey ), pRef->_keyAttribute );

    test::MapDataInheritanceSource source;
    source.add( "parent.xml", "<RenderPipelineDesc _name=\"P\"><_listPass><RenderGraphPassDesc _name=\"Pass\"><_listPermutation><item>A=1</item><item>B=1</item></_listPermutation>"
                              "</RenderGraphPassDesc></_listPass><_listRenderFeatureRef><item>a.xml</item><item>b.xml</item></_listRenderFeatureRef></RenderPipelineDesc>" );
    const string child = "<RenderPipelineDesc _base=\"parent.xml\" _name=\"C\"><_listPass><RenderGraphPassDesc _name=\"Pass\"><_listPermutation><item _op=\"Remove\">A=1</item><item>C=1</item>"
                         "</_listPermutation></RenderGraphPassDesc></_listPass><_listRenderFeatureRef><item _op=\"Remove\">a.xml</item></_listRenderFeatureRef></RenderPipelineDesc>";
    string       flatText;
    bool         bComposed = false;
    SW_REQUIRE_TRUE( AssetComposer::forPackCook( source ).compose( child, "child.xml", flatText, bComposed ) );
    SW_EXPECT_TRUE( bComposed );
    SW_EXPECT_TRUE( flatText.find( "A=1" ) == string::npos );
    SW_EXPECT_TRUE( flatText.find( "B=1" ) != string::npos );
    SW_EXPECT_TRUE( flatText.find( "C=1" ) != string::npos );
    SW_EXPECT_TRUE( flatText.find( "a.xml" ) == string::npos );
    SW_EXPECT_TRUE( flatText.find( "b.xml" ) != string::npos );

    // 엔진 자식 파이프라인: 2D 는 프레임 패스 묶음만 가져오고 톤맵 자리의 후처리 define 을 지운 뒤 화면 부호화 하나만 켠다
    RenderPipelineAsset forward2D;
    SW_REQUIRE_TRUE( forward2D.load( AssetID{ "engine/pipelines/forward/forward_2d_pipeline.xml" }, SerializeFormat::XML ) );
    SW_EXPECT_EQUAL( size_t( 1 ), forward2D.getDesc()._listRenderFeatureRef.size() );
    const RenderGraphPassDesc* pTonemap = VectorUtil::findIf( forward2D.getDesc()._listPass, []( const RenderGraphPassDesc& pass )
    { return pass._name == hashed_string( "Tonemap" ); } );
    SW_REQUIRE_TRUE( pTonemap != nullptr );
    SW_REQUIRE_EQUAL( size_t( 1 ), pTonemap->_listPermutation.size() );
    SW_EXPECT_TRUE( pTonemap->_listPermutation[0] == "SW_POST_DISPLAY_ENCODE=1" );
}

/** @brief [RenderPipelineAssetTest] 퍼뮤테이션 한 이름을 두 번(두 값으로) 적으면 로드 오류다 — 글 목록 합치기에서 옛 값을 지우지 않고 새 값을 더한 자식이 이 모양이다 */
SW_TEST_CASE( RenderPipelineAssetTest, PermutationNameIsDefinedOnce )
{
    StringBuilder<constant::buffer::kMax256> passAttributes;
    passAttributes.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    const string_view   depth = "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>";
    RenderPipelineAsset asset;
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes.view(), "", "", depth, "<item>X=1</item><item>Y</item>" ) ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassPermutationDefinedTwice" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( passAttributes.view(), "", "", depth, "<item>X=1</item><item>X=2</item>" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 같은 종류의 뷰 패스는 한 번이다 — 표가 여러 번 둘 수 있다고 적은 종류(그림자 · Compute · 후처리 머티리얼)만 빼고. 패스 이름은 읽을 때 `hashed_string` 칸에 든다
 * @details 변이: 검사를 지우면 둘째 ForwardOpaque 가 읽혀 마지막 단언이 진다. 그림자가 `RenderPassTypeInfo::isRepeatableViewPass` 이 아니면 엔진 포워드 파이프라인(방향광 · 점광 그림자 둘)이 읽히지 않아 첫 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, ViewPassTypeIsDeclaredOnce )
{
    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( forward.load( AssetID{ "engine/pipelines/forward/forward_pipeline.xml" }, SerializeFormat::XML ) );
    uint32 shadowCount = 0;
    for ( const RenderGraphPassDesc& pass : forward.getDesc()._listPass )
    {
        shadowCount += pass._type == "Shadow" ? 1u : 0u;
        SW_EXPECT_FALSE( pass._name.empty() );
    }
    SW_EXPECT_EQUAL( 2u, shadowCount );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassTypeDuplicated" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    StringBuilder<constant::buffer::kMax2048> xml;
    xml.append( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                "<RenderPassAttachment _name=\"SceneColor\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/></_listAttachment><_listPass>" );
    for ( const utf8* pName : { "First", "Second" } )
    {
        xml.appendFormat( "<RenderGraphPassDesc _name=\"%#\" _type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#><_listOutput><item>SceneColor</item></_listOutput></RenderGraphPassDesc>", pName,
                          RenderPipelineTestUtil::kOpaqueState );
    }
    xml.append( "</_listPass></RenderPipelineDesc>" );
    RenderPipelineAsset opaque;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( opaque, xml.toString() ) );
}

/**
 * @brief [RenderPipelineAssetTest] froxel 패스의 출력이 셰이더 격자(SW_FOG_VOLUME_DIM_*) 크기가 아니면 로드 오류다. 격자 크기로 둔 엔진 파이프라인은 읽힌다
 * @details 변이: 로드 검증을 빼면 화면 크기 첨부에 쓰는 froxel 패스가 읽혀 마지막 단언이 진다(실행은 크기를 다시 보지 않는다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, FogVolumeOutputsMatchTheFroxelGrid )
{
    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( forward.load( AssetID{ "engine/pipelines/forward/forward_pipeline.xml" }, SerializeFormat::XML ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassFogVolumeExtent" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    // 크기만 틀린 froxel 패스다. 다른 칸은 엔진 파이프라인의 VolumetricFog 패스와 같게 둔다(풀스크린 상태, 기록 첨부). 다른 검증 오류가 섞이면 크기 검증을 빼도 로드가 진다.
    const string_view   screenSizedXML = "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                                         "<RenderPassAttachment _name=\"Froxels\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,0\" _loadOp=\"DontCare\" _history=\"FixedWeight\"/>"
                                         "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" _type=\"VolumetricFog\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\">"
                                         "<_listInput/><_listOutput><item>Froxels</item></_listOutput><_listPermutation/></RenderGraphPassDesc></_listPass></RenderPipelineDesc>";
    RenderPipelineAsset screenSized;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( screenSized, string( screenSizedXML ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 패스가 그릴 머티리얼(필수 · 제외 define)은 패스 서술이 덮고, 비운 칸은 표의 기본값이다 — 유니티 Pass Tag LightMode 자리
 * @details 변이: 서술 칸을 풀지 않으면(표만 보면) 포워드 패스의 필수 define 이 비어 첫 묶음이 진다. 씬 메시 패스가 아닌 패스의 거르기를 받으면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, PassDescriptionOverridesTheMaterialFilter )
{
    StringBuilder<constant::buffer::kMax256> passAttributes;
    passAttributes.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _requiredMaterialDefine=\"MATERIAL_DISTORTION\" %#", RenderPipelineTestUtil::kOpaqueState );
    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( forward, RenderPipelineTestUtil::makeXML( passAttributes.view() ) ) );
    const MaterialPassFilter& filter = forward.getDesc()._listPass[0]._resolvedMaterialFilter;
    SW_EXPECT_EQUAL( string( kMaterialDistortionDefine ), filter._requiredDefine );
    SW_EXPECT_TRUE( filter._excludedDefine.empty() );
    const vector<string> listDistortion{ string( kMaterialDistortionDefine ) };
    const vector<string> listPlain{ string( "MATERIAL_PLAIN" ) };
    SW_EXPECT_TRUE( filter.shouldDraw( &listDistortion ) );
    SW_EXPECT_FALSE( filter.shouldDraw( &listPlain ) );
    SW_EXPECT_FALSE( filter.shouldDraw( nullptr ) );                                                    // 머티리얼 없는 배치는 필수 define 이 없다
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "ForwardOpaque" ).getDefaultMaterialFilter().isEmpty() ); // 표는 그대로다

    // 비운 칸은 표의 기본값 — 디퍼드 G버퍼는 포워드 전용 머티리얼을 뺀다
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ) }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* pGBuffer = VectorUtil::findIf( deferred.getDesc()._listPass, []( const RenderGraphPassDesc& pass )
    { return pass._type == "GBuffer"; } );
    SW_REQUIRE_TRUE( pGBuffer != nullptr );
    SW_EXPECT_EQUAL( string( kMaterialForwardOnlyDefine ), pGBuffer->_resolvedMaterialFilter._excludedDefine );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassMaterialFilterNotMeshPass" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassMaterialFilterEmpty" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    StringBuilder<constant::buffer::kMax256> invalidFilter;
    invalidFilter.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _requiredMaterialDefine=\"MATERIAL_X\" _excludedMaterialDefine=\"MATERIAL_X\" %#", RenderPipelineTestUtil::kOpaqueState );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, RenderPipelineTestUtil::makeXML( invalidFilter.view() ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, ComputePassTestUtil::makeXML( ComputePassTestUtil::withShader( "_requiredMaterialDefine=\"MATERIAL_X\"" ), "<item>A</item>", "<item>B</item>" ) ) );

    // 표지의 옛 이름은 어느 머티리얼도 내지 않아 그 패스가 아무것도 거르지 않는다(머티리얼 읽기도 거절한다).
    SW_EXPECT_LOG( "RenderPipelineAsset.PassMaterialFilterRenamedTag" );
    StringBuilder<constant::buffer::kMax256> oldTag;
    oldTag.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _excludedMaterialDefine=\"MATERIAL_SHADOW_CAST_OFF\" %#", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, RenderPipelineTestUtil::makeXML( oldTag.view() ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 종류 하나의 패스 조회는 여러 번 두는 종류를 거절한다 — 그림자는 깊이 역할로, 나머지는 종류로 하나를 찾는다
 * @details 변이: 실행 중 조회가 여러 번 두는 종류를 받으면 첫 그림자 패스가 나와 첫 단언이 진다. 역할 조회가 종류만 보면 점광 그림자와 겹쳐 nullptr 이 되어 둘째 묶음이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, UniquePassLookupRejectsRepeatableTypes )
{
    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( forward.load( AssetID{ "engine/pipelines/forward/forward_pipeline.xml" }, SerializeFormat::XML ) );
    SW_EXPECT_LOG( "RenderPipelineAsset.UniquePassRepeatableType" );
    SW_EXPECT_TRUE( forward.findUniquePass( "Shadow" ) == nullptr );
    SW_EXPECT_TRUE( forward.hasPass( "Shadow" ) );

    const RenderGraphPassDesc* pCascade = forward.findShadowPassByDepthRole( EngineTextureRole::ShadowMap );
    const RenderGraphPassDesc* pLocal   = forward.findShadowPassByDepthRole( EngineTextureRole::LocalShadowMap );
    SW_REQUIRE_TRUE( pCascade != nullptr && pLocal != nullptr );
    SW_EXPECT_EQUAL( hashed_string( "Shadow" ), pCascade->_name );
    SW_EXPECT_EQUAL( hashed_string( "LocalShadow" ), pLocal->_name );

    const RenderGraphPassDesc* pTonemap = forward.findTonemapPass();
    SW_REQUIRE_TRUE( pTonemap != nullptr );
    SW_EXPECT_TRUE( pTonemap->_type == "Tonemap" ); // 톤맵 자리의 후처리 체인이 톤맵한다
    SW_EXPECT_TRUE( forward.findUniquePass( "Transparent" ) != nullptr );
    SW_EXPECT_TRUE( forward.findUniquePass( "Lighting" ) == nullptr ); // 포워드에는 없다
}

/**
 * @brief [RenderPipelineAssetTest] 파이프라인은 계열(플랫폼 · 품질 단계) 가운데 팩이 요구한 기능을 받는 첫 파일이다. 포워드 스위치는 계열에서 포워드 파일만 보고, 명령줄은 요구를 보지 않고 그 파일 그대로다
 * @details 데스크톱 계열 = 데칼 요구와 상관없이 디퍼드, 포워드 스위치를 켜면 포워드 · 데칼 요구가 있으면 프리패스 포워드. 모바일 계열 + DBuffer 데칼 = 모바일 프리패스(스위치와 무관).
 *          변이: 스위치가 셰이딩 방식을 보지 않으면 디퍼드가 나와 스위치 단언이 지고, 요구를 보지 않으면 프리패스 단언이 진다. 명령줄이 요구 · 스위치를 보면 2D · 디퍼드 파일 단언이 진다. 파이프라인 폴더의 XML 이 공유 캐시 종류가 아니면 마지막 묶음이 진다(핫 리로드가 다시 읽을 캐시가 없다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, PipelineChoiceTakesTheFirstFamilyFileWithTheFeatures )
{
    const RenderPipelineFeature arrDecal[] = { RenderPipelineFeature::DBufferDecal };

    RenderPipelineRequest::Choice choice{};
    choice._listFamilyPath = { "engine/pipelines/deferred/deferred_pipeline.xml", "engine/pipelines/forward/forward_pipeline.xml", "engine/pipelines/forward/forward_prepass_pipeline.xml" };
    SW_EXPECT_EQUAL( string( "engine/pipelines/deferred/deferred_pipeline.xml" ), RenderPipelineRequest::choose( choice )._path );
    choice._bForward = true;
    SW_EXPECT_EQUAL( string( "engine/pipelines/forward/forward_pipeline.xml" ), RenderPipelineRequest::choose( choice )._path );
    choice._listRequiredFeature = arrDecal;
    SW_EXPECT_EQUAL( string( "engine/pipelines/forward/forward_prepass_pipeline.xml" ), RenderPipelineRequest::choose( choice )._path );
    choice._bForward = false;
    SW_EXPECT_EQUAL( string( "engine/pipelines/deferred/deferred_pipeline.xml" ), RenderPipelineRequest::choose( choice )._path ); // 디퍼드는 데칼을 받는다
    choice._listFamilyPath             = { "engine/pipelines/forward/forward_mobile_pipeline.xml", "engine/pipelines/forward/forward_mobile_prepass_pipeline.xml" };
    const RenderPipelineRequest mobile = RenderPipelineRequest::choose( choice );
    SW_EXPECT_EQUAL( string( "engine/pipelines/forward/forward_mobile_prepass_pipeline.xml" ), mobile._path );
    SW_REQUIRE_TRUE( mobile._asset != nullptr );
    SW_EXPECT_TRUE( mobile._asset->supportsFeature( RenderPipelineFeature::DepthPrepass ) );
    SW_EXPECT_FALSE( mobile._asset->hasPass( "VolumetricClouds" ) ); // 모바일 계열의 뺀 패스를 물려받는다
    SW_EXPECT_FALSE( mobile._asset->supportsFeature( RenderPipelineFeature::VolumetricClouds ) );
    SW_EXPECT_FALSE( mobile._asset->supportsFeature( RenderPipelineFeature::VolumetricFog ) ); // 모바일 설정 층이 두 기능을 끈다(씬 쿠킹 `SceneRenderFeatureTest`)
    SW_EXPECT_FALSE( mobile._asset->supportsFeature( RenderPipelineFeature::DepthOfField ) );  // 피사계 심도 · 모션 블러도 모바일 층이 끈다
    SW_EXPECT_FALSE( mobile._asset->supportsFeature( RenderPipelineFeature::MotionBlur ) );

    choice._bForward = true;
    SW_EXPECT_EQUAL( mobile._path, RenderPipelineRequest::choose( choice )._path ); // 포워드뿐인 계열은 스위치와 무관하다
    choice._commandLinePath = "engine/pipelines/deferred/deferred_pipeline.xml";
    SW_EXPECT_EQUAL( string( "engine/pipelines/deferred/deferred_pipeline.xml" ), RenderPipelineRequest::choose( choice )._path ); // 명령줄이 포워드 스위치를 이긴다
    choice._commandLinePath               = "engine/pipelines/forward/forward_2d_pipeline.xml";
    const RenderPipelineRequest commandLine = RenderPipelineRequest::choose( choice );
    SW_EXPECT_EQUAL( string( "engine/pipelines/forward/forward_2d_pipeline.xml" ), commandLine._path );
    SW_EXPECT_TRUE( commandLine._asset != nullptr );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._listRenderPipeline.empty() );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._defaultRenderPipeline.isSet() );

    vector<const AssetTypeDesc*> listType;
    AssetTypeRegistryTestAccess::collectPathMatches( "engine/pipelines/forward/forward_pipeline.xml", listType );
    SW_REQUIRE_EQUAL( size_t( 1 ), listType.size() );
    SW_EXPECT_EQUAL( RenderPipelineAsset::kAssetType._name, listType[0]->_name );
    const shared_ptr<const RenderPipelineAsset> pCached = SharedAssetCache<RenderPipelineAsset>::load( "engine/pipelines/forward/forward_pipeline.xml" ).snapshot();
    SW_REQUIRE_TRUE( pCached != nullptr );
    SW_EXPECT_EQUAL( string( "ForwardPipeline" ), pCached->getDesc()._name );
}

/**
 * @brief [RenderPipelineAssetTest] 계열의 어느 파일도 요구 기능을 받지 못하거나 계열이 비면 빈 판이다(기능을 빼고 그리지 않는다 — 렌더러가 서지 않는다)
 * @details 변이: 받는 파일이 없을 때 계열의 첫 파일을 돌려주면 2D 계열의 판이 차서 첫 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, PipelineChoiceWithoutTheFeaturesIsAnError )
{
    SW_EXPECT_LOG( "FrameRenderer.NoPipelineSupportsFeatures" );
    const RenderPipelineFeature   arrDecal[] = { RenderPipelineFeature::DBufferDecal };
    RenderPipelineRequest::Choice choice{};
    choice._listFamilyPath              = { "engine/pipelines/forward/forward_2d_pipeline.xml" };
    choice._listRequiredFeature         = arrDecal;
    const RenderPipelineRequest missing = RenderPipelineRequest::choose( choice );
    SW_EXPECT_TRUE( missing._asset == nullptr );
    SW_EXPECT_EQUAL( string( "engine/pipelines/forward/forward_2d_pipeline.xml" ), missing._path );

    choice._listFamilyPath = {};
    SW_EXPECT_TRUE( RenderPipelineRequest::choose( choice )._asset == nullptr );

    choice._listFamilyPath = { "engine/pipelines/deferred/deferred_pipeline.xml" };
    choice._bForward       = true; // 포워드가 없는 계열
    SW_EXPECT_TRUE( RenderPipelineRequest::choose( choice )._asset == nullptr );
}

/** @brief [RenderPipelineAssetTest] 파이프라인이 받는 기능은 그 패스 구성이 답한다 — 프리패스 없는 포워드 · 모바일은 DBuffer 데칼을 받지 못하고, 프리패스 변형과 디퍼드는 받는다 */
SW_TEST_CASE( RenderPipelineAssetTest, ShippedPipelinesSupportTheirFeatures )
{
    struct FeatureCase
    {
        const utf8* _pPath;
        bool        _bDecal;
    };
    for ( const FeatureCase& expectation : {
              FeatureCase{               "engine/pipelines/forward/forward_pipeline.xml", false},
              FeatureCase{       "engine/pipelines/forward/forward_prepass_pipeline.xml",  true},
              FeatureCase{        "engine/pipelines/forward/forward_mobile_pipeline.xml", false},
              FeatureCase{"engine/pipelines/forward/forward_mobile_prepass_pipeline.xml",  true},
              FeatureCase{             "engine/pipelines/deferred/deferred_pipeline.xml",  true},
              FeatureCase{            "engine/pipelines/forward/forward_2d_pipeline.xml", false}
    } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( expectation._pPath ) }, SerializeFormat::XML ), expectation._pPath );
        SW_EXPECT_TRUE_MSG( asset.supportsFeature( RenderPipelineFeature::DBufferDecal ) == expectation._bDecal, expectation._pPath );
        SW_EXPECT_TRUE_MSG( asset.supportsFeature( RenderPipelineFeature::DepthPrepass ) == expectation._bDecal, expectation._pPath ); // 데칼을 받는 파일은 모두 프리패스가 있다
    }
}

/** @brief [RenderPipelineAssetTest] 패스가 있는 기능을 뺐다고 적은 파일은 로드 오류다. 변이: 그 검증을 지우면 낡은 선언이 읽힌다 */
SW_TEST_CASE( RenderPipelineAssetTest, DeclaredUnsupportedFeatureMustHaveNoPass )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.UnsupportedFeatureHasPass" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    string drawn;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ "engine/pipelines/forward/forward_pipeline.xml" }, drawn ) );
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::insertBefore( drawn, "</_listUnsupportedFeature>", "<item>MotionBlur</item>" ) ); // 포워드는 모션 블러 패스가 있다
    RenderPipelineAsset stale;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( stale, drawn ) );
}

/**
 * @brief [RenderPipelineAssetTest] SSAO 패스의 노멀은 G버퍼 입력이거나 깊이 복원 퍼뮤테이션이고, 둘 중 하나만이다. 깊이 프리패스 포워드는 깊이에서 복원한 AO 를 포워드 불투명이 읽는다
 * @details 변이: 노멀 출처 검사를 지우면 노멀 없는 SSAO 를 지운 프리패스 사본이 읽혀 둘째 단언이 진다. 포워드 불투명 계약에서 AO 를 빼면 프리패스 판 로드가 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, AmbientOcclusionNormalComesFromOneSource )
{
    RenderPipelineAsset prepass;
    SW_REQUIRE_TRUE( prepass.load( AssetID{ string_view( "engine/pipelines/forward/forward_prepass_pipeline.xml" ) }, SerializeFormat::XML ) );
    SW_EXPECT_TRUE( prepass.supportsFeature( RenderPipelineFeature::AmbientOcclusion ) );
    const RenderGraphPassDesc* pOpaque = prepass.findUniquePass( "ForwardOpaque" );
    SW_REQUIRE_TRUE( pOpaque != nullptr );
    SW_EXPECT_TRUE( ContainerUtil::containsIf( pOpaque->_listResolvedInput, []( const RenderGraphPassDesc::ResolvedAttachment& input )
    { return input._role == EngineTextureRole::AmbientOcclusion; } ) );
    // 실행은 여는 첨부가 아닌 선언 입력을 모두 건다(FrameGraphExecutor::registerDeclaredInputs) — AO 는 걸리고 그리는 색 · 깊이는 걸리지 않는다.
    SW_EXPECT_FALSE( pOpaque->usesAttachmentAsTarget( hashed_string{ "AOColor" } ) );
    SW_EXPECT_TRUE( pOpaque->usesAttachmentAsTarget( hashed_string{ "SceneColor" } ) );
    SW_EXPECT_TRUE( pOpaque->usesAttachmentAsTarget( hashed_string{ "SceneDepth" } ) );
    SW_EXPECT_FALSE( pOpaque->usesAttachmentAsTarget( hashed_string{} ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassAONormalSource" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    string prepassText;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ "engine/pipelines/forward/forward_prepass_pipeline.xml" }, prepassText ) );
    const string noNormalText = StringUtil::replace( prepassText, kAmbientOcclusionNormalFromDepthDefine, "SW_GTAO_UNUSED=1" );
    SW_REQUIRE_TRUE( noNormalText != prepassText );
    RenderPipelineAsset noNormal;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( noNormal, noNormalText ) );
}

/**
 * @brief [RenderPipelineAssetTest] 첨부의 고정 크기는 가로 · 세로를 함께 적고 배율 규칙과 섞지 않는다. 기록(`_history`)은 어느 패스의 출력에도 칸 하나로 붙고, 쓰는 패스는 하나다
 * @details 변이: 고정 크기 검사를 지우면 한 변만 적은 첨부가 읽혀 둘째 묶음이 진다. 기록 자원 이름을 풀지 않으면 컴퓨트 출력의 기록 이름 단언이 진다. 쓰는 패스 검사를 지우면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, AttachmentSizeAndHistoryFollowTheRules )
{
    const auto makeXML = []( string_view outputAttributes )
    {
        StringBuilder<constant::buffer::kMax1024> xml;
        xml.append( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                    "<RenderPassAttachment _name=\"A\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>" );
        xml.appendFormat( "<RenderPassAttachment _name=\"Lut\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\" %#/>", outputAttributes );
        xml.appendFormat( "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" _type=\"Compute\" %#><_listInput><item>A</item></_listInput><_listOutput><item>Lut</item></_listOutput>"
                          "</RenderGraphPassDesc></_listPass></RenderPipelineDesc>",
                          ComputePassTestUtil::withShader() );
        return xml.toString();
    };
    RenderPipelineAsset fixed;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( fixed, makeXML( "_width=\"32\" _height=\"16\"" ) ) );
    const RenderPassAttachment& lut = fixed.getDesc()._listAttachment[1];
    SW_EXPECT_TRUE( lut.isFixedSize() );
    SW_EXPECT_EQUAL( 32u, lut._width );
    SW_EXPECT_EQUAL( 16u, lut._height );

    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ "engine/pipelines/deferred/deferred_pipeline.xml" }, SerializeFormat::XML ) );
    const RenderPassAttachment* pTAA = VectorUtil::findIf( deferred.getDesc()._listAttachment, []( const RenderPassAttachment& attachment )
    { return attachment._name == hashed_string( "TAAColor" ); } );
    SW_REQUIRE_TRUE( pTAA != nullptr );
    SW_EXPECT_TRUE( pTAA->_history == RenderHistoryBlend::Adaptive );

    // 사용자 컴퓨트 패스의 출력도 칸 하나로 기록이 붙는다(코드가 종류를 보지 않는다). 고른 섞는 방식이 해석한 출력에 실린다
    RenderPipelineAsset history;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( history, makeXML( "_history=\"FixedWeight\"" ) ) );
    SW_EXPECT_TRUE( history.getDesc()._listPass[0]._listResolvedColorOutput[0]._historyResource == hashed_string( "LutHistory" ) );
    SW_EXPECT_TRUE( history.getDesc()._listPass[0]._listResolvedColorOutput[0]._historyBlend == RenderHistoryBlend::FixedWeight );

    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentFixedSizeInvalid" );
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentHistoryTwoWriters" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_width=\"32\"" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_width=\"32\" _height=\"32\" _resolutionDivisor=\"2\"" ) ) );
    const string      twoWritersSource = makeXML( "_history=\"FixedWeight\"" );
    const string      secondPass       = "<RenderGraphPassDesc _name=\"Second\" _type=\"Compute\" _shaderPath=\"dev/engine/shaders/custom/compute_channel_swap.hlsl\" _cullMode=\"None\" _bEnableDepthTest=\"false\" "
                                         "_bEnableDepthWrite=\"false\"><_listInput><item>A</item></_listInput><_listOutput><item>Lut</item></_listOutput></RenderGraphPassDesc>";
    const string_view whole            = twoWritersSource;
    const size_t      listEnd          = whole.find( "</_listPass>" );
    SW_REQUIRE_TRUE( listEnd != string_view::npos );
    StringBuilder<constant::buffer::kMax2048> twoWriters;
    twoWriters.append( whole.substr( 0, listEnd ) );
    twoWriters.append( string_view( secondPass ) );
    twoWriters.append( whole.substr( listEnd ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, twoWriters.toString() ) );
}

/**
 * @brief [RenderPipelineAssetTest] 기록 첨부는 섞는 방식을 골라야 읽힌다. 옛 꼴(참 · 거짓)은 모르는 열거 값이고, Adaptive 는 지터 패스(TAA)만 쓴다
 * @details 사진 앞 정착이 방식마다 다른 조건으로 기록을 기다린다(`RenderHistoryBlend`). 방식 없이 기록만 두는 꼴이 없으니 새 기록이 정착에서 말없이 빠지지 않는다.
 *          변이: Adaptive 검사를 지우면 지터 없는 컴퓨트 패스의 Adaptive 기록이 읽혀 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, AttachmentHistoryChoosesItsBlend )
{
    const auto makeXML = []( string_view historyAttribute )
    {
        StringBuilder<constant::buffer::kMax1024> xml;
        xml.append( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                    "<RenderPassAttachment _name=\"A\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>" );
        xml.appendFormat( "<RenderPassAttachment _name=\"Out\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\" %#/>", historyAttribute );
        xml.appendFormat( "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" _type=\"Compute\" %#><_listInput><item>A</item></_listInput><_listOutput><item>Out</item></_listOutput>"
                          "</RenderGraphPassDesc></_listPass></RenderPipelineDesc>",
                          ComputePassTestUtil::withShader() );
        return xml.toString();
    };
    RenderPipelineAsset feedback;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( feedback, makeXML( "_history=\"Feedback\"" ) ) );
    SW_EXPECT_TRUE( feedback.getDesc()._listPass[0]._listResolvedColorOutput[0]._historyBlend == RenderHistoryBlend::Feedback );
    RenderPipelineAsset none;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( none, makeXML( "" ) ) );
    SW_EXPECT_TRUE( none.getDesc()._listPass[0]._listResolvedColorOutput[0]._historyResource.empty() ); // 고르지 않으면 기록이 없다

    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentHistoryAdaptiveWithoutJitter" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_history=\"true\"" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_history=\"Adaptive\"" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 이름 바인딩 컴퓨트 패스는 입력 둘 · 깊이 형식 제한이 없고 값(`_listValue`)을 루트 상수로 받는다 — 칸 수는 루트 상수가 정한다
 * @details 변이: 이름 바인딩에도 입력 상한을 걸면 셋째 입력에서 첫 단언이 진다. 칸 수 검사를 지우면 값 열넷인 패스가 읽혀 마지막 단언이 진다(루트 상수 밖에 쓴다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, NamedComputeBindingTakesValues )
{
    const auto makeXML = []( string_view binding, string_view inputs, uint32 valueCount, string_view type )
    {
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.append( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>" );
        xml.append( "<RenderPassAttachment _name=\"A\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "<RenderPassAttachment _name=\"B\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "<RenderPassAttachment _name=\"C\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "<RenderPassAttachment _name=\"D\" _role=\"SceneDepthCopy\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                    "<RenderPassAttachment _name=\"Out\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "</_listAttachment><_listPass>" );
        xml.appendFormat( "<RenderGraphPassDesc _name=\"Pass\" _type=\"%#\" _inputBinding=\"%#\" %#><_listInput>%#</_listInput><_listOutput><item>Out</item></_listOutput><_listValue>", type, binding,
                          ComputePassTestUtil::withShader(), inputs );
        for ( uint32 index = 0; index < valueCount; ++index )
        {
            xml.appendFormat( "<RenderPassValue _name=\"g_Value%#\" _value=\"0.5\"/>", index );
        }
        xml.append( "</_listValue></RenderGraphPassDesc></_listPass></RenderPipelineDesc>" );
        return xml.toString();
    };
    const string_view   threeInputs = "<item>A</item><item>B</item><item>D</item>";
    RenderPipelineAsset named;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( named, makeXML( "Name", threeInputs, 2, "Compute" ) ) );
    const RenderGraphPassDesc& pass = named.getDesc()._listPass[0];
    SW_EXPECT_TRUE( pass._inputBinding == RenderPassInputBinding::Name );
    SW_REQUIRE_EQUAL( size_t( 2 ), pass._listValue.size() );
    SW_EXPECT_EQUAL( 0.5f, pass._listValue[1]._value );
    SW_EXPECT_EQUAL( 8u, pass.countNamedRootConstants() ); // 크기 둘 + 출력 + 입력 셋 + 값 둘

    SW_EXPECT_LOG( "RenderPipelineAsset.PassValueNeedsNamedBinding" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassNamedRootConstantsFull" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeTooManyInputs" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassComputeDepthInput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "Role", "<item>A</item>", 1, "Compute" ) ) );                                    // 값은 이름 바인딩만
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "Role", threeInputs, 0, "Compute" ) ) );                                         // RW 칸 바인딩은 입력 둘 · 깊이 없음
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "Name", "<item>A</item>", shaderslot::kRootConstantDwords - 3u, "Compute" ) ) ); // 크기 둘 + 출력 + 입력 하나 + 값이 블록보다 한 칸 많다
}

/**
 * @brief [RenderPipelineAssetTest] 풀스크린 패스: 이름 바인딩으로 입력 · 출력 기록 · 값을 PassCB 칸 이름으로 받는다. 역할 바인딩 · 셰이더 없음 · 제 출력 읽기 · 칸 넘침은 읽기 오류다
 * @details 변이: 값의 칸 이름 해석(`resolvePass` 의 `_resolvedConstant`)을 지우면 첫 단언 묶음이 지고, 풀스크린 검증 묶음을 지우면 거절 넷이 읽힌다.
 *          컴퓨트의 루트 상수 상한(`PassNamedRootConstantsFull`)을 풀스크린에도 걸면 마지막 거절에서 기대하지 않은 오류 로그로 진다(PassCB 칸은 루트 상수가 아니다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, FullscreenPassBindsByName )
{
    const auto makeXML = []( string_view binding, string_view shader, string_view inputs, uint32 valueCount )
    {
        StringBuilder<constant::buffer::kMax4096> xml;
        xml.append( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                    "<RenderPassAttachment _name=\"A\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                    "<RenderPassAttachment _name=\"D\" _role=\"SceneDepthCopy\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                    "<RenderPassAttachment _name=\"Out\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Load\" _history=\"Feedback\"/>"
                    "</_listAttachment><_listPass>" );
        xml.appendFormat( "<RenderGraphPassDesc _name=\"Pass\" _type=\"Fullscreen\" _inputBinding=\"%#\" %# %#><_listInput>%#</_listInput><_listOutput><item>Out</item></_listOutput><_listValue>",
                          binding, shader, ComputePassTestUtil::kNoState, inputs );
        for ( uint32 index = 0; index < valueCount; ++index )
        {
            xml.appendFormat( "<RenderPassValue _name=\"Value%#\" _value=\"0.25\" _space=\"%#\"/>", index, index == 1 ? "SRGB" : "Linear" ); // 둘째 값은 적는 색 채널
        }
        xml.append( "</_listValue></RenderGraphPassDesc></_listPass></RenderPipelineDesc>" );
        return xml.toString();
    };
    const string_view kShader = "_shaderPath=\"dev/engine/shaders/custom/fullscreen_trail.hlsl\"";
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Fullscreen" ).isViewPass() );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Fullscreen" ).isRepeatableViewPass() );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "Fullscreen" ).isGenericFullscreen() ); // 역할 계약이 없다

    RenderPipelineAsset named;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( named, makeXML( "Name", kShader, "<item>A</item><item>D</item>", 2 ) ) );
    const RenderGraphPassDesc& pass = named.getDesc()._listPass[0];
    SW_EXPECT_EQUAL( 5u, pass.countNamedParams() ); // 출력 기록 + 입력 둘(깊이도 읽는다) + 값 둘
    SW_REQUIRE_EQUAL( size_t( 2 ), pass._listValue.size() );
    SW_EXPECT_TRUE( pass._listValue[1]._resolvedConstant == hashed_string( "g_Value1" ) );
    SW_EXPECT_EQUAL( 0.25f, pass._listValue[0]._resolvedValue );                                               // 선형은 그대로
    SW_EXPECT_EQUAL( Color::decodeSRGB( 0.25f ), pass._listValue[1]._resolvedValue );                          // sRGB 채널은 로드가 푼다
    SW_EXPECT_TRUE( pass._listResolvedColorOutput[0]._historyResource == hashed_string( "OutHistory" ) );      // 기록의 그래프 자원
    SW_EXPECT_TRUE( pass._listResolvedColorOutput[0]._indexConstant == hashed_string( "g_OutHistoryIndex" ) ); // 실행이 번호를 적는 PassCB 칸
    SW_EXPECT_TRUE( pass._listResolvedInput[1]._indexConstant == hashed_string( "g_DIndex" ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassFullscreenNeedsNamedBinding" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassFullscreenNeedsShader" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassFullscreenInputIsOutput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassFullscreenParamsFull" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "Role", kShader, "<item>A</item>", 0 ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "Name", "", "<item>A</item>", 0 ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "Name", kShader, "<item>Out</item>", 0 ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "Name", kShader, "<item>A</item>", 15 ) ) ); // 기록 + 입력 + 값 열다섯 = 17 칸
}

/**
 * @brief [RenderPipelineAssetTest] 그림자 패스의 깊이 첨부는 그림자 역할(ShadowMap · LocalShadowMap)을 적어야 한다 — 역할이 그릴 타일을 고른다. 장면 깊이 역할을 적은 깊이는 읽기 오류다
 * @details 변이: `validateShadowDepthRoles` 를 지우면 그림자 역할이 아닌 그림자 패스가 읽혀 마지막 단언이 진다(실행은 방향광 캐스케이드로 짐작해 그렸다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, ShadowPassNeedsShadowDepthRole )
{
    const auto makeXML = []( string_view role )
    {
        StringBuilder<constant::buffer::kMax1024> xml;
        xml.appendFormat( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                          "<RenderPassAttachment _name=\"CasterDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\" _role=\"%#\"/>"
                          "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Shadow\" _type=\"Shadow\" _depthAttachment=\"CasterDepth\" %#>"
                          "<_listInput/><_listOutput><item>CasterDepth</item></_listOutput></RenderGraphPassDesc></_listPass></RenderPipelineDesc>",
                          role, RenderPipelineTestUtil::kOpaqueState );
        return xml.toString();
    };
    RenderPipelineAsset cascade;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( cascade, makeXML( "ShadowMap" ) ) );
    SW_EXPECT_TRUE( cascade.findShadowPassByDepthRole( EngineTextureRole::ShadowMap ) != nullptr );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassShadowDepthRole" );
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentEngineNameRole" ); // SceneDepth 역할은 이름도 SceneDepth 여야 한다
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset sceneDepthRole;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( sceneDepthRole, makeXML( "SceneDepth" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 첨부는 모두 `_role` 을 적는다. 빠지면 읽기 오류이고, 모르는 글도 오류다. 역할은 이름이 아니라 선언에서 온다
 * @details 변이: 역할을 이름 · 포맷으로 짐작하던 규칙(고정 이름 표, 깊이는 SceneDepth)을 되살리면 `SceneVelocity` 라는 이름의 SourceColor 첨부가 Velocity 로 걸려 첫 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, AttachmentRoleIsDeclaredNotGuessedFromName )
{
    const auto makeXML = []( string_view velocityRole )
    {
        StringBuilder<constant::buffer::kMax1024> attachments;
        attachments.appendFormat( "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                                  "<RenderPassAttachment _name=\"SceneVelocity\" %# _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>",
                                  velocityRole );
        return RenderPipelineTestUtil::makeXML( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Back\"", "", "",
                                                attachments.view() );
    };
    RenderPipelineAsset declared;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( declared, makeXML( "_role=\"SourceColor\"" ) ) );
    for ( const RenderPassAttachment& attachment : declared.getDesc()._listAttachment )
    {
        const EngineTextureRole expected = attachment._name == hashed_string( "SceneDepth" ) ? EngineTextureRole::SceneDepth : EngineTextureRole::SourceColor;
        SW_EXPECT_TRUE( attachment._resolvedRole == expected );
    }

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    RenderPipelineAsset missing;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( missing, makeXML( "" ) ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentUnknownRoleMust" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset unknown;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( unknown, makeXML( "_role=\"Velocityy\"" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 프레임이 이름으로 찾는 장면 깊이는 이름과 역할이 함께 간다 — 역할만 SceneDepth 인 다른 이름, 이름만 SceneDepth 인 다른 역할은 읽기 오류다
 * @details 변이: `validateEngineNamedAttachment` 를 지우면 둘 다 읽혀(깊이 기록 · HZB 가 그 파이프라인에서 오류 없이 빠진다) 두 거절 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, EngineNamedAttachmentKeepsNameAndRoleTogether )
{
    const auto makeXML = []( string_view depthName, string_view extraAttachment )
    {
        StringBuilder<constant::buffer::kMax512> attachments;
        attachments.appendFormat( "<RenderPassAttachment _name=\"%#\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>%#", depthName, extraAttachment );
        StringBuilder<constant::buffer::kMax256> pass;
        pass.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"%#\" %#", depthName, RenderPipelineTestUtil::kOpaqueState );
        return RenderPipelineTestUtil::makeXML( pass.view(), "", "", attachments.view() );
    };
    RenderPipelineAsset engineNamed;
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( engineNamed, makeXML( "SceneDepth", "" ) ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentEngineNameRole" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset renamed;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( renamed, makeXML( "MainDepth", "" ) ) );
    RenderPipelineAsset otherRole; // G버퍼 알베도 이름에 다른 역할
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load(
        otherRole, makeXML( "SceneDepth", "<RenderPassAttachment _name=\"GBufferAlbedo\" _role=\"SourceColor\" _format=\"R8G8B8A8_UNORM\" _clearColor=\"0,0,0,0\" _loadOp=\"Clear\"/>" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 시간 누적은 패스 서술 칸으로 붙는다. 어느 종류의 패스든 `_historyRole` 이면 기록을 그 칸으로 받고(읽기 계약에도 든다), `_bTemporalJitter` 면 지터의 기준이 된다
 * @details 변이: `resolvePass` 의 기록 칸 해석을 지우면 첫 묶음의 역할 단언이 지고, 계약 마스크가 서술의 기록 칸을 보지 않으면 그 다음 단언이 진다.
 *          지터 조회가 종류(TAA)로 찾으면 접촉 그림자 지터 패스 단언이 진다. 검증 다섯(모르는 역할 · 입력과 겹침 · 기록 없는 출력 · TAA 지터 빠짐 · 지터 둘) 가운데 하나를 지우면 그 거절이 읽힌다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, TemporalPassBindsHistoryAndJitterByDescription )
{
    const auto makeXML = []( string_view passAttributes, string_view outputAttributes )
    {
        StringBuilder<constant::buffer::kMax1024> xml;
        xml.appendFormat( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                          "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                          "<RenderPassAttachment _name=\"Out\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Load\" %#/>"
                          "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" _type=\"ContactShadow\" %# %#>"
                          "<_listInput><item>SceneDepth</item></_listInput><_listOutput><item>Out</item></_listOutput></RenderGraphPassDesc></_listPass></RenderPipelineDesc>",
                          outputAttributes, ComputePassTestUtil::kNoState, passAttributes );
        return xml.toString();
    };
    const auto hasRole = []( uint64 mask, EngineTextureRole role )
    { return ( ( mask >> static_cast<uint32>( role ) ) & 1u ) != 0; };
    const string_view kHistory = "_history=\"FixedWeight\"";

    // XML 에만 더한 시간 누적 패스(코드에 종류 분기가 없는 접촉 그림자)가 기록 칸 · 지터를 받는다
    RenderPipelineAsset temporal;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( temporal, makeXML( "_historyRole=\"GBufferAlbedo\" _bTemporalJitter=\"true\"", kHistory ) ) );
    const RenderGraphPassDesc& pass = temporal.getDesc()._listPass[0];
    SW_EXPECT_TRUE( pass._resolvedHistoryRole == EngineTextureRole::GBufferAlbedo );
    SW_EXPECT_TRUE( hasRole( RenderPassTypeInfo::find( pass._type ).getReadableRoleMask( pass ), EngineTextureRole::GBufferAlbedo ) );
    SW_EXPECT_FALSE( hasRole( RenderPassTypeInfo::find( pass._type ).getReadableRoleMask(), EngineTextureRole::GBufferAlbedo ) ); // 표만으로는 기록 칸이 없다
    SW_EXPECT_TRUE( temporal.findTemporalJitterPass() == &pass );

    // 엔진 디퍼드: TAA 가 지터의 기준이고, 볼륨 구름은 표의 기본 기록 칸을 받는다
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ "engine/pipelines/deferred/deferred_pipeline.xml" }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* pJitterPass = deferred.findTemporalJitterPass();
    SW_REQUIRE_TRUE( pJitterPass != nullptr );
    SW_EXPECT_TRUE( pJitterPass->_type == "TAA" );
    const RenderGraphPassDesc* pCloudPass = deferred.findUniquePass( "VolumetricClouds" );
    SW_REQUIRE_TRUE( pCloudPass != nullptr );
    SW_EXPECT_TRUE( pCloudPass->_resolvedHistoryRole == EngineTextureRole::GBufferAlbedo );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassHistoryRoleUnknown" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassHistoryRoleIsInput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentHistoryMissing" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassTemporalJitterMissing" );
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentHistoryAdaptiveWithoutJitter" ); // 지터를 지운 TAA 의 Adaptive 기록
    SW_EXPECT_LOG( "RenderPipelineAsset.PassTemporalJitterTwice" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_historyRole=\"Plasma\"", kHistory ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_historyRole=\"SceneDepth\"", kHistory ) ) ); // 기록이 깊이 입력을 덮는다
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_historyRole=\"GBufferAlbedo\"", "" ) ) );    // 첫 출력에 기록이 없다
    string deferredText;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ "engine/pipelines/deferred/deferred_pipeline.xml" }, deferredText ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, StringUtil::replace( deferredText, "_bTemporalJitter=\"true\"", "" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, StringUtil::replace( deferredText, "_type=\"VolumetricClouds\"", "_type=\"VolumetricClouds\" _bTemporalJitter=\"true\"" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] XML 이 셰이더를 고르는 Compute 패스의 기록 역할(`_historyRole`)은 로드 오류다 — RW 칸 바인딩 컴퓨트는 역할 칸으로 기록을 읽지 않는다
 * @details 변이: 기록 역할 검사가 컴퓨트 여부를 표의 실행 종류(`isComputePass`) 대신 엔진 컴퓨트만으로 보면 Compute 종류를 그래픽스 패스로 보고 이 파이프라인을 읽어 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, PipelineComputeHistoryRoleIsRejected )
{
    const auto makeXML = []( string_view passAttributes )
    {
        StringBuilder<constant::buffer::kMax1024> xml;
        xml.appendFormat( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                          "<RenderPassAttachment _name=\"A\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"DontCare\"/>"
                          "<RenderPassAttachment _name=\"B\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Load\" _history=\"FixedWeight\"/>"
                          "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" _type=\"Compute\" %# %#>"
                          "<_listInput><item>A</item></_listInput><_listOutput><item>B</item></_listOutput></RenderGraphPassDesc></_listPass></RenderPipelineDesc>",
                          ComputePassTestUtil::withShader(), passAttributes );
        return xml.toString();
    };
    RenderPipelineAsset accepted; // 기록 첨부를 쓰는 컴퓨트 패스 자체는 맞다
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( accepted, makeXML( "" ) ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassHistoryRoleNotBound" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, makeXML( "_historyRole=\"GBufferAlbedo\"" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 패스 종류가 쓰는 엔진 자원은 표 칸이 고르고, 종류가 같아도 서술이 고르는 자원만 서술을 본다
 * @details 변이: 그림자 캐시 층의 깊이 역할 조건을 지우면 방향광 그림자 패스도 캐시 층을 쥐어 둘째 단언이 진다. 후처리 자리 조건을 지우면 톤맵 앞 패스가 뒤 자리 사본도 쥔다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, EngineResourcesComeFromTheTypeTable )
{
    using Resource = RenderPassEngineResource;
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Present" ).usesEngineResource( Resource::UpscaleIntermediate ) ); // FSR 중간 RT 는 Present 가 쓴다
    // 장면 깊이 쓰기는 2 단계 가림의 뒤 단계만 선언한다
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "LateOcclusion" ).usesEngineResource( Resource::SceneDepthAttachment ) );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "ScreenSpaceReflection" ).usesEngineResource( Resource::SceneDepthAttachment ) );

    RenderGraphPassDesc shadow;
    shadow._type              = "Shadow";
    shadow._resolvedDepthRole = EngineTextureRole::LocalShadowMap;
    SW_EXPECT_TRUE( shadow.usesEngineResource( Resource::ShadowCacheLayer ) );
    shadow._resolvedDepthRole = EngineTextureRole::ShadowMap;
    SW_EXPECT_FALSE( shadow.usesEngineResource( Resource::ShadowCacheLayer ) ); // 방향광 그림자는 캐시 층이 없다

    RenderGraphPassDesc postMaterial;
    postMaterial._type              = "PostProcessMaterial";
    postMaterial._blendableLocation = PostProcessBlendableLocation::BeforeTonemap;
    SW_EXPECT_TRUE( postMaterial.usesEngineResource( Resource::PostProcessChainBeforeTonemap ) );
    SW_EXPECT_FALSE( postMaterial.usesEngineResource( Resource::PostProcessChainAfterTonemap ) );
}

/**
 * @brief [RenderPipelineAssetTest] 패스의 컴퓨트 여부 · 범위는 표의 칸 하나가 답한다 — 그래프 접근과 첨부 RW 생성이 같은 판정을 본다
 * @details 변이: 첨부 RW 판정(`RenderGraphPassDesc::isUnorderedAccessAttachment`)이 Compute 종류만 보면 컴퓨트 구현으로 도는 블룸 다운샘플 출력을 RW 로 만들지 않아 첫 묶음의 단언이 진다.
 *          이름 바인딩 컴퓨트의 입력까지 RW 로 보면 마지막 묶음이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, ComputeExecutionComesFromTheTypeTable )
{
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Compute" ).isComputePass() );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "GPUCull" ).isComputePass() );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "GPUCull" ).isPipelineComputePass() );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "BloomDownsample" ).isComputePass() );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Fullscreen" ).isViewPass() && RenderPassTypeInfo::find( "Shadow" ).isRepeatableViewPass() ); // 범위는 표의 줄이 적는다
    // 컬링 안의 정렬 디스패치는 파이프라인 XML 에 적지 않는다
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "GPUCull" ).isFramePass() );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "InstanceSort" ).isPipelinePass() );
    // Present 는 출력 패스이고 씬 메시를 그리지 않는다
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Present" ).isOutputPass() );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "Present" ).shouldDrawSceneMeshes() );

    vector<RenderGraphPassDesc> listPass( 1 );
    RenderGraphPassDesc&        pass = listPass[0];
    pass._type                       = "BloomDownsample";
    pass._implementation             = RenderPassExecutionMode::Compute;
    pass._listInput                  = { "Source" };
    pass._listOutput                 = { "Bright" };
    SW_EXPECT_TRUE( RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, "Bright", true ) );
    SW_EXPECT_FALSE( RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, "Bright", false ) ); // 에뮬 백엔드는 픽셀 구현이 돈다
    SW_EXPECT_FALSE( RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, "Source", true ) );

    pass._type           = "Compute";
    pass._implementation = RenderPassExecutionMode::Pixel;
    SW_EXPECT_TRUE( RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, "Source", false ) ); // RW 칸 바인딩은 입력도 RW 로 읽는다
    pass._inputBinding = RenderPassInputBinding::Name;
    SW_EXPECT_FALSE( RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, "Source", false ) ); // 이름 바인딩은 셰이더 읽기 번호로 읽는다
    SW_EXPECT_TRUE( RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, "Bright", false ) );
}

/**
 * @brief [RenderPipelineAssetTest] 패스의 셰이더 스테이지 목록은 함수 하나가 정한다 — 런타임 PSO 와 쿠커가 같은 목록으로 돈다
 * @details 변이: 픽셀 스테이지 판정이 컬러 RT 수를 보지 않으면 그림자 줄에 PS 가 생겨 첫 단언이 진다. 컴퓨트 구현을 빠뜨리면 블룸 다운샘플 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, PassShaderStagesComeFromOneFunction )
{
    const auto hasStage = []( const RenderPassTypeInfo::ShaderStages& stages, ShaderStage stage )
    { return VectorUtil::containsBy<&RenderPassTypeInfo::ShaderStages::Stage::_stage>( stages._listStage, stage ); };
    const EngineDefaultAssets&             assets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    const RenderPassTypeInfo::ShaderStages shadow = RenderPassTypeInfo::enumerateShaderStages( "Shadow", nullptr, {}, assets );
    SW_EXPECT_TRUE( hasStage( shadow, ShaderStage::Vertex ) && hasStage( shadow, ShaderStage::Pixel ) == false ); // 컬러 출력이 없다
    const RenderPassTypeInfo::ShaderStages cull = RenderPassTypeInfo::enumerateShaderStages( "GPUCull", nullptr, {}, assets );
    SW_REQUIRE_EQUAL( size_t{ 1 }, cull._listStage.size() );
    SW_EXPECT_TRUE( cull._listStage[0]._stage == ShaderStage::Compute );
    SW_EXPECT_EQUAL( string( "CSMain" ), cull._listStage[0]._entryPoint );

    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ "engine/pipelines/deferred/deferred_pipeline.xml" }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* pLighting = deferred.findUniquePass( "Lighting" );
    SW_REQUIRE_TRUE( pLighting != nullptr );
    const RenderPassTypeInfo::ShaderStages lighting = RenderPassTypeInfo::enumerateShaderStages( "Lighting", pLighting, deferred.getDesc()._listAttachment, assets );
    SW_EXPECT_TRUE( hasStage( lighting, ShaderStage::Vertex ) && hasStage( lighting, ShaderStage::Pixel ) );
    SW_EXPECT_FALSE( lighting._computeImplementation.has_value() );

    RenderGraphPassDesc downsample;
    downsample._type                             = "BloomDownsample";
    downsample._implementation                   = RenderPassExecutionMode::Compute;
    const RenderPassTypeInfo::ShaderStages bloom = RenderPassTypeInfo::enumerateShaderStages( "BloomDownsample", &downsample, {}, assets );
    SW_REQUIRE_TRUE( bloom._computeImplementation.has_value() );
    SW_EXPECT_TRUE( VectorUtil::contains( bloom._computeImplementation->_listDefine, string( kPassComputeImplementationDefine ) ) );
    SW_EXPECT_TRUE( hasStage( bloom, ShaderStage::Pixel ) ); // 에뮬 백엔드가 쓰는 픽셀 구현도 함께 나온다(출력 선언이 없으면 표의 RT 수)
}

/**
 * @brief [RenderPipelineAssetTest] 웨이브 연산을 쓰는 컬링만 웨이브 없는 장치에서 `SW_NO_WAVE_OPS` 변형을 고른다
 * @details 변이: 판정이 장치 능력을 보지 않으면 웨이브 있는 장치 줄이, 패스 깃발을 보지 않으면 되돌리기 커널 줄이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, WaveOperationVariantFollowsDeviceCapability )
{
    const string   noWave{ shaderslot::kNoWaveOperationsMacro };
    vector<string> listDefine;
    RenderPassTypeInfo::appendWaveOperationDefine( "GPUCull", true, listDefine );
    SW_EXPECT_TRUE( listDefine.empty() );
    RenderPassTypeInfo::appendWaveOperationDefine( "GPUCull", false, listDefine );
    SW_EXPECT_TRUE( VectorUtil::contains( listDefine, noWave ) );
    RenderPassTypeInfo::appendWaveOperationDefine( "GPUCull", false, listDefine );
    SW_EXPECT_EQUAL( size_t{ 1 }, listDefine.size() ); // 두 번 붙이지 않는다

    vector<string> listResetDefine;
    RenderPassTypeInfo::appendWaveOperationDefine( "IndirectArgsReset", false, listResetDefine ); // 같은 파일이지만 웨이브를 쓰지 않는 커널
    SW_EXPECT_TRUE( listResetDefine.empty() );
}

/** @brief [RenderPipelineAssetTest] 쿠킹이 펼친 글은 원본을 합쳐 읽은 것과 같은 값이고, 부모를 가리키지 않는다(팩 쿠커의 펼치기와 같은 함수) */
SW_TEST_CASE( RenderPipelineAssetTest, CookedFlatTextReadsLikeTheSource )
{
    const AbsolutePath& contentRoot    = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath();
    const TypeInfo&     typeInfo       = *RenderPipelineDesc::StaticType();
    uint32              inheritedCount = 0;
    for ( const string& id : RenderPipelineTestUtil::collectPipelineIDs( true ) )
    {
        const utf8* const pID = id.c_str();
        string            sourceText;
        SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ pID }, sourceText ) );
        if ( DataInheritance::findBasePath( sourceText ).empty() )
            continue; // 부모가 없는 파이프라인(포워드 · 디퍼드 기준)은 펼칠 것이 없다
        ++inheritedCount;

        DataInheritanceDiskSource source{ contentRoot, build::kPlatformID, 8u }; // 설정(`EngineConfig.json`)과 같은 깊이 상한
        string                    flatText;
        bool                      bComposed = false;
        SW_REQUIRE_TRUE( AssetComposer::forPackCook( source ).compose( sourceText, pID, flatText, bComposed ) );
        SW_EXPECT_TRUE( bComposed );
        SW_EXPECT_TRUE( DataInheritance::findBasePath( flatText ).empty() );

        RenderPipelineAsset cooked;
        RenderPipelineAsset merged;
        const AbsolutePath  flatPath = test::TestRunner::makeScratchPath( "flat.xml" );
        SW_REQUIRE_TRUE( FileUtil::writeFile( flatPath, flatText ).has_value() );
        SW_REQUIRE_TRUE( cooked.loadFromFile( flatPath ) );
        SW_REQUIRE_TRUE( merged.load( AssetID{ pID }, SerializeFormat::XML ) );
        SW_EXPECT_EQUAL( XMLSerializer::serialize( &merged.getDesc(), typeInfo ), XMLSerializer::serialize( &cooked.getDesc(), typeInfo ) );
    }
    SW_EXPECT_TRUE( inheritedCount > 0 ); // 상속한 파이프라인이 하나도 없으면 이 테스트는 아무것도 보지 않는다
}

/** @brief [RenderPipelineAssetTest] 자식으로 저장한 파일은 부모와 다른 칸만 적고, 다시 읽으면 같은 값이다. 기본값을 생략한 저장도 왕복한다 */
SW_TEST_CASE( RenderPipelineAssetTest, SavedChildRoundTrips )
{
    const TypeInfo&    typeInfo = *RenderPipelineDesc::StaticType();
    RenderPipelineDesc source;
    SW_REQUIRE_TRUE( ReflectedXMLFile::loadDesc( AssetID{ "engine/pipelines/forward/forward_toon_pipeline.xml" }, source ) );
    source._listPass[0]._cullMode = CullMode::Front;

    const AbsolutePath           childPath = test::TestRunner::makeScratchPath( "child.xml" );
    const optional<AbsolutePath> childFile = AbsolutePath::tryMake( childPath.str() );
    SW_REQUIRE_TRUE( childFile.has_value() );
    SW_REQUIRE_TRUE( ReflectedXMLFile::saveDescAsChild( *childFile, source, AssetID{ "engine/pipelines/forward/forward_pipeline.xml" } ) );
    string childText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( childPath, childText ).has_value() );
    SW_EXPECT_EQUAL( string( "engine/pipelines/forward/forward_pipeline.xml" ), DataInheritance::findBasePath( childText ) );
    SW_EXPECT_TRUE( childText.find( "Canvas" ) == string::npos ); // 같은 패스는 적지 않는다

    RenderPipelineDesc rereadChild;
    SW_REQUIRE_TRUE( ReflectedXMLFile::loadDescFromDiskFile( childPath, rereadChild ) );
    SW_EXPECT_EQUAL( XMLSerializer::serialize( &source, typeInfo ), XMLSerializer::serialize( &rereadChild, typeInfo ) );

    const AbsolutePath           fullPath = test::TestRunner::makeScratchPath( "full.xml" );
    const optional<AbsolutePath> fullFile = AbsolutePath::tryMake( fullPath.str() );
    SW_REQUIRE_TRUE( fullFile.has_value() );
    SW_REQUIRE_TRUE( ReflectedXMLFile::saveDesc( *fullFile, source ) );
    RenderPipelineDesc rereadFull;
    SW_REQUIRE_TRUE( ReflectedXMLFile::loadDescFromDiskFile( fullPath, rereadFull ) );
    SW_EXPECT_EQUAL( XMLSerializer::serialize( &source, typeInfo ), XMLSerializer::serialize( &rereadFull, typeInfo ) );
}

/** @brief [RenderPipelineAssetTest] 문자열이던 칸은 enum 이다 — 오타는 읽기 오류이고 받는 철자는 enum 하나에서 나온다. 패스 종류(`_type`)는 종류 표의 이름이라 검증 첫 규칙이 거절한다 */
SW_TEST_CASE( RenderPipelineAssetTest, MistypedEnumsAreLoadErrors )
{
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassTypeUnknown" ); // `_type` 오타는 열거 읽기가 아니라 `validatePassTypesKnown` 이 거절한다
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset                      asset;
    StringBuilder<constant::buffer::kMax256> unknownTypePass;
    unknownTypePass.appendFormat( "_type=\"ForwardOpaqe\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( unknownTypePass.view() ) ) );
    StringBuilder<constant::buffer::kMax256> opaquePass;
    opaquePass.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( opaquePass.view(), "", "",
                                                                                           "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM\"/>" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Back\" _depthCompare=\"Lesser\"" ) );
}

/** @brief [RenderPipelineAssetTest] 블렌드 칸: 프리셋 · 타깃별 값이 PSO 값이 되고, 없는 프리셋 · 함께 적기 · 수가 맞지 않는 타깃 · 알파 자리의 색 계수는 읽기 오류다 */
SW_TEST_CASE( RenderPipelineAssetTest, BlendDeclarationsFollowTheRules )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassBlendPresetUnknown" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassBlendPresetAndTargets" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassBlendTargetCount" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassBlendTargetInvalid" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthWrite=\"false\" _blendPreset=\"Additive\"" ) );
    const BlendTargetState& additive = asset.getDesc()._listPass[0]._resolvedRenderState._arrBlendTarget[3];
    SW_EXPECT_TRUE( additive._destinationColor == BlendFactor::One );
    SW_EXPECT_TRUE( additive._bEnableBlend == SW_TRUE );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_blendPreset=\"Plasma\"" ) );

    const auto makeWithTargets = []( string_view passExtra, string_view targets )
    {
        StringBuilder<constant::buffer::kMax256> passAttributes;
        passAttributes.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", passExtra );
        string                                   xml = RenderPipelineTestUtil::makeXML( passAttributes.view() );
        StringBuilder<constant::buffer::kMax512> blendTargets;
        blendTargets.appendFormat( "<_listBlendTarget>%#</_listBlendTarget>", targets );
        // 패스 서술 안, 퍼뮤테이션 목록 앞이다(`makeXML` 이 여는 태그 · 닫는 태그로 적는다).
        if ( RenderPipelineTestUtil::insertBefore( xml, "<_listPermutation>", blendTargets.view() ) == false )
            xml.clear();
        return xml;
    };
    constexpr string_view kTarget = "<BlendTargetState _bEnableBlend=\"true\" _sourceColor=\"One\" _destinationColor=\"One\" _colorWriteMask=\"RGB\"/>";
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, makeWithTargets( "", kTarget ) ) );
    SW_EXPECT_TRUE( asset.getDesc()._listPass[0]._resolvedRenderState._arrBlendTarget[2]._colorWriteMask == ColorWriteMask::RGB ); // 하나면 모든 타깃이다
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, makeWithTargets( "_blendPreset=\"Opaque\"", kTarget ) ) );
    StringBuilder<constant::buffer::kMax256> twoTargets;
    twoTargets.appendFormat( "%#%#", kTarget, kTarget );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, makeWithTargets( "", twoTargets.view() ) ) ); // 컬러 출력은 하나다
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, makeWithTargets( "", "<BlendTargetState _bEnableBlend=\"true\" _sourceAlpha=\"SrcColor\"/>" ) ) );
}

/** @brief [RenderPipelineAssetTest] 스텐실은 깊이 첨부가 있어야 하고, 스텐실 칸은 PSO 값까지 간다 */
SW_TEST_CASE( RenderPipelineAssetTest, StencilNeedsTheDepthAttachment )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassRenderStateInvalid" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableStencil=\"true\" _stencilRef=\"7\" _stencilFrontCompare=\"Equal\" _stencilFrontPass=\"Replace\"" ) );
    RHIPipelineStateDesc desc{};
    FramePSOManagerTestAccess::applyPassRenderState( desc, "ForwardOpaque", &asset.getDesc()._listPass[0] );
    SW_EXPECT_EQUAL( 7, static_cast<int32>( desc._renderState._stencilRef ) );
    SW_EXPECT_TRUE( desc._renderState._stencilFrontCompare == CompareOp::Equal );
    SW_EXPECT_TRUE( desc._renderState._stencilFrontPass == StencilOp::Replace );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::loadMeshState( asset, "_bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\" _bEnableStencil=\"true\"", "ForwardOpaque", false ) );
}

/** @brief [RenderPipelineAssetTest] 첨부의 로드 · 저장 동작 · 초기값을 읽고, 저장하지 않는 첨부를 뒤 패스가 쓰면 읽기 오류다 */
SW_TEST_CASE( RenderPipelineAssetTest, DiscardedAttachmentCannotBeRead )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentDiscardedButUsed" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    using Util = RenderPipelineTestUtil;
    StringBuilder<constant::buffer::kMax256> passAttributesBuilder;
    passAttributesBuilder.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#", Util::kOpaqueState );
    const string_view   passAttributes = passAttributesBuilder.view();
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( Util::load( asset, Util::makeXML( passAttributes, "", "", "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"0.5\" _clearStencil=\"3\" _storeOp=\"DontCare\"/>" ) ) );
    const RHIAttachmentOps ops = asset.getDesc()._listAttachment[1].getOps();
    SW_EXPECT_NEAR( 0.5f, ops._clearDepth, 1e-6f );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( ops._clearStencil ) );
    SW_EXPECT_TRUE( ops._storeOp == RHIRenderPassStoreOp::DontCare );

    // 같은 첨부를 여는 패스가 둘이면 뒤 패스가 정의되지 않은 값을 읽는다. 뒤 패스는 다른 종류다 — 같은 종류를 두 번 두면 그 규칙(`PassTypeDuplicated`)이 먼저 난다.
    string                                   xml = Util::makeXML( passAttributes, "", "", "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _storeOp=\"DontCare\"/>" );
    StringBuilder<constant::buffer::kMax512> secondPass;
    secondPass.appendFormat( "<RenderGraphPassDesc _name=\"Second\" _type=\"ForwardOnlyOpaque\" _depthAttachment=\"SceneDepth\" %#><_listOutput><item>SceneColor</item></_listOutput></RenderGraphPassDesc>",
                             Util::kOpaqueState );
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::insertBefore( xml, "</_listPass>", secondPass.view() ) );
    SW_EXPECT_FALSE( Util::load( asset, xml ) );
}

/** @brief [RenderPipelineAssetTest] 화면 속도 출력은 데이터가 정한다 — 선언한 패스만 속도 define 을 받고, 대신 그리는 슬롯은 그 패스의 서술로 같은 define 을 받는다 */
SW_TEST_CASE( RenderPipelineAssetTest, VelocityOutputIsDeclaredByThePipeline )
{
    const string        kVelocityDefine{ kPassVelocityDefine };
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, VelocityTestUtil::makeXML( "ForwardOpaque", "<item>SceneColor</item><item>SceneVelocity</item><item>SceneDepth</item>" ) ) );
    const RenderGraphPassDesc& pass = asset.getDesc()._listPass[0];
    SW_EXPECT_TRUE( RenderPassTypeInfoTestAccess::writesVelocityTo( "ForwardOpaque", &pass ) );
    SW_EXPECT_TRUE( RenderPassTypeInfoTestAccess::writesVelocityTo( "ForwardOpaqueNoDepthWrite", &pass ) ); // 대신 그리는 슬롯은 ForwardOpaque 의 서술을 받는다
    SW_EXPECT_FALSE( RenderPassTypeInfoTestAccess::writesVelocityTo( "MeshOutline", &pass ) );              // 외곽선 껍질은 속도를 쓰지 않는다
    SW_EXPECT_FALSE( RenderPassTypeInfoTestAccess::writesVelocityTo( "ForwardOpaque", nullptr ) );
    const EngineDefaultAssets& assets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    SW_EXPECT_TRUE( VectorUtil::contains( RenderPassTypeInfo::selectShader( "ForwardOpaque", &pass, assets )._listDefine, kVelocityDefine ) );
    SW_EXPECT_TRUE( VectorUtil::contains( RenderPassTypeInfo::selectShader( "ForwardOpaqueNoDepthWrite", &pass, assets )._listDefine, kVelocityDefine ) );
    SW_EXPECT_FALSE( VectorUtil::contains( RenderPassTypeInfo::selectShader( "ForwardOpaqueNoDepthWrite", nullptr, assets )._listDefine, kVelocityDefine ) );

    // 속도를 선언하지 않은 파이프라인은 첨부도 define 도 없다.
    RenderPipelineAsset withoutVelocity;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( withoutVelocity, VelocityTestUtil::makeXML( "ForwardOpaque", "<item>SceneColor</item><item>SceneDepth</item>" ) ) );
    SW_EXPECT_FALSE( RenderPassTypeInfoTestAccess::writesVelocityTo( "ForwardOpaque", &withoutVelocity.getDesc()._listPass[0] ) );
}

/**
 * @brief [RenderPipelineAssetTest] G버퍼 패스는 속도를 쓰지만 속도 define 은 받지 않는다 — 명세가 속도 칸을 늘 가져 셰이더가 `SW_PASS_GBUFFER` 만으로 쓴다(binding_output.hlsli)
 * @details 붙이면 그림은 같고 G버퍼로 그리는 머티리얼 변형마다 요청 · 바이너리 · PSO 가 한 벌 더 있다(표만으로 만든 G버퍼 PSO 의 변형과 글이 같다 — 형식마다 248 요청).
 *          변이: `RenderPassTypeInfo::selectShader` 가 G버퍼에도 속도 define 을 붙이면 끝 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, GBufferWritesVelocityWithoutTheVelocityDefine )
{
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( asset.load( AssetID{ string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ) }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* const pPass = asset.findUniquePass( "GBuffer" );
    SW_REQUIRE_NOT_NULL( pPass );
    SW_EXPECT_TRUE( RenderPassTypeInfoTestAccess::writesVelocityTo( "GBuffer", pPass ) );
    const vector<string> listDefine = RenderPassTypeInfo::selectShader( "GBuffer", pPass, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>() )._listDefine;
    SW_EXPECT_TRUE( VectorUtil::contains( listDefine, RenderPassTypeInfoTestAccess::getPassDefine( RenderPassTypeInfo::find( "GBuffer" ) ) ) );
    SW_EXPECT_FALSE( VectorUtil::contains( listDefine, string( kPassVelocityDefine ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 화면 속도 출력은 불투명 패스의 둘째 컬러 출력이거나 반투명 패스의 [색, 속도, 반응 마스크] 이고 명세의 포맷이다 — 어기면 읽기 오류다
 * @details 반투명 성공 경우의 반응 마스크 첨부는 `VelocityTestUtil::makeXML` 의 SceneReactive 다. 반응 마스크를 셋째 타깃이 아닌 곳에 두면 셰이더(SV_TARGET2)와 어긋난다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, VelocityOutputFollowsTheRules )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.VelocityWriterType" );
    SW_EXPECT_LOG( "RenderPipelineAsset.VelocityFormat" );
    SW_EXPECT_LOG( "RenderPipelineAsset.VelocityOutputSlot" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset asset;
    constexpr const utf8* kBlendState = "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"false\" _cullMode=\"Back\" _blendPreset=\"Transparent\"";
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( asset, VelocityTestUtil::makeXML( "Transparent", "<item>SceneColor</item><item>SceneVelocity</item><item>SceneReactive</item>",
                                                                                    "R16G16_FLOAT", kBlendState ) ) );
    // 반투명의 속도는 반응 마스크와 함께다 — 혼자면 TAA 가 덮임을 모른다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, VelocityTestUtil::makeXML( "Transparent", "<item>SceneColor</item><item>SceneVelocity</item>", "R16G16_FLOAT", kBlendState ) ) );
    // 외곽선 껍질은 속도를 쓰지 않는다(WritesVelocity 가 없다).
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, VelocityTestUtil::makeXML( "MeshOutline", "<item>SceneColor</item><item>SceneVelocity</item><item>SceneDepth</item>", "R16G16_FLOAT",
                                                                                     "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Front\"" ) ) );
    // 포맷이 명세(R16G16 실수)와 다르다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, VelocityTestUtil::makeXML( "ForwardOpaque", "<item>SceneColor</item><item>SceneVelocity</item><item>SceneDepth</item>", "R16G16B16A16_FLOAT" ) ) );
    // 셰이더는 속도를 SV_TARGET1 에 쓴다 — 첫 출력이면 안 된다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, VelocityTestUtil::makeXML( "ForwardOpaque", "<item>SceneVelocity</item><item>SceneColor</item><item>SceneDepth</item>" ) ) );
}

/** @brief [RenderPipelineAssetTest] 엔진 파이프라인의 불투명 패스는 화면 속도를 쓰고 TAA · 모션 블러가 그것을 읽는다(2D 는 모션 블러가 없어 쓰지 않는다) */
SW_TEST_CASE( RenderPipelineAssetTest, ShippedPipelinesWireVelocity )
{
    struct PipelineCase
    {
        const utf8* _pPath;
        bool        _bWritesVelocity;
    };
    for ( const PipelineCase& expectation : {
              PipelineCase{             "engine/pipelines/deferred/deferred_pipeline.xml",  true},
              PipelineCase{               "engine/pipelines/forward/forward_pipeline.xml",  true},
              PipelineCase{          "engine/pipelines/forward/forward_toon_pipeline.xml",  true},
              PipelineCase{            "engine/pipelines/forward/forward_2d_pipeline.xml", false},
              PipelineCase{        "engine/pipelines/forward/forward_mobile_pipeline.xml", false},
              PipelineCase{"engine/pipelines/forward/forward_mobile_prepass_pipeline.xml", false}
    } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( expectation._pPath ) }, SerializeFormat::XML ), expectation._pPath );
        bool bAnyWriter = false;
        for ( const RenderGraphPassDesc& pass : asset.getDesc()._listPass )
        {
            bAnyWriter         = bAnyWriter || RenderPassTypeInfoTestAccess::writesVelocityTo( pass._type, &pass );
            // 반투명도 속도를 쓰고(2D · 모바일은 안 쓴다 — 비용 0), TAA 는 그 덮임(반응 마스크)을 읽는다.
            if ( pass._type == "Transparent" )
                SW_EXPECT_TRUE_MSG( RenderPassTypeInfoTestAccess::writesVelocityTo( pass._type, &pass ) == expectation._bWritesVelocity, expectation._pPath );
            if ( pass._type == "TAA" )
            {
                SW_EXPECT_TRUE_MSG( ContainerUtil::containsIf( pass._listResolvedInput, []( const RenderGraphPassDesc::ResolvedAttachment& input )
                                                               { return input._role == EngineTextureRole::Reactive; } ),
                                    expectation._pPath );
            }
            const bool bReader = pass._type == "TAA" || pass._type == "MotionBlur";
            if ( bReader == false )
                continue;
            const bool bReadsVelocity = ContainerUtil::containsIf( pass._listResolvedInput, []( const RenderGraphPassDesc::ResolvedAttachment& input )
            { return input._role == EngineTextureRole::Velocity; } );
            SW_EXPECT_TRUE_MSG( bReadsVelocity, pass._name.c_str() );
        }
        SW_EXPECT_TRUE_MSG( bAnyWriter == expectation._bWritesVelocity, expectation._pPath );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 모바일 파이프라인은 볼륨 · 렌즈 효과 패스가 없고, 톤맵 패스가 1/4 해상도 블룸 밝은 부분을 읽으며 Canvas 가 Present 바로 뒤에 선다
 * @details 장면 색 · 깊이 사본과 왜곡은 남는다. 굴절 · 왜곡 머티리얼이 보이는 프레임에만 돌아 없는 프레임의 비용이 0 이고, 빼면 그 머티리얼이 쿠킹 오류다(`RenderPipelineCoverage::findMissingMaterialPass`).
 */
SW_TEST_CASE( RenderPipelineAssetTest, MobilePipelineDropsFullResolutionRoundTrips )
{
    RenderPipelineAsset mobile;
    SW_REQUIRE_TRUE( mobile.load( AssetID{ "engine/pipelines/forward/forward_mobile_pipeline.xml" }, SerializeFormat::XML ) );
    for ( const hashed_string type : std::initializer_list<hashed_string>{ "VolumetricClouds", "CloudShadow", "CloudFarBake", "VolumetricFog", "VolumetricFogIntegrate",
                                                                           "DepthOfField", "MotionBlur", "DepthPrepass", "TAA" } )
    {
        SW_EXPECT_FALSE( mobile.hasPass( type ) );
    }
    for ( const hashed_string type : std::initializer_list<hashed_string>{ "SceneColorCopy", "SceneDepthCopy", "Distortion", "DistortionApply" } )
    {
        SW_EXPECT_TRUE( mobile.hasPass( type ) );
    }
    const vector<RenderGraphPassDesc>& listPass = mobile.getDesc()._listPass;
    const RenderGraphPassDesc*         pPresent = VectorUtil::findIf( listPass, []( const RenderGraphPassDesc& pass )
    { return pass._type == "Present"; } );
    SW_REQUIRE_TRUE( pPresent != nullptr );
    const size_t presentIndex = static_cast<size_t>( pPresent - listPass.data() );
    SW_REQUIRE_TRUE( presentIndex + 1 < listPass.size() );
    SW_EXPECT_TRUE( listPass[presentIndex + 1]._type == "Canvas" );
    const RenderGraphPassDesc* pTonemap = mobile.findTonemapPass();
    SW_REQUIRE_TRUE( pTonemap != nullptr );
    const bool bReadsBright = ContainerUtil::containsIf( pTonemap->_listResolvedInput, []( const RenderGraphPassDesc::ResolvedAttachment& input )
    { return input._role == EngineTextureRole::BloomBright; } );
    SW_EXPECT_TRUE( bReadsBright );
    const RenderPassAttachment* pBright = VectorUtil::findIf( mobile.getDesc()._listAttachment, []( const RenderPassAttachment& attachment )
    { return attachment._name == hashed_string( "BloomBright" ); } );
    SW_REQUIRE_TRUE( pBright != nullptr );
    SW_EXPECT_EQUAL( 4u, pBright->_resolutionDivisor );
}

/**
 * @brief [RenderPipelineAssetTest] 패스 입력 역할 덮기(`_listInputRole`)는 그 패스에서만 첨부 선언의 역할을 덮는다 — 같은 BloomBright 를 둘째 다운 단계는 원본으로, 합성은 BloomBright 로 읽는다.
 *        모르는 역할 · 그 패스 입력이 아닌 이름은 읽기 오류다. 엔진 파이프라인의 피라미드 둘째 단계도 이 길로 원본을 읽는다.
 * @details 변이: `resolvePass` 가 덮기를 보지 않으면 첫 단언이 지고 다운 단계 계약(원본 필수)에 걸려 읽기도 진다. 덮기 검증을 지우면 모르는 역할이 이름 규칙(SourceColor)으로 조용히 읽힌다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, InputRoleOverridesAttachmentRolePerPass )
{
    using Util = InputRoleTestUtil;
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, Util::makeXML( "<RenderPassInputRoleOverride _input=\"Bright\" _role=\"SourceColor\"/>" ) ) );
    SW_EXPECT_TRUE( Util::findInputRole( asset, "Down2", "Bright" ) == EngineTextureRole::SourceColor );
    SW_EXPECT_TRUE( Util::findInputRole( asset, "Composite", "Bright" ) == EngineTextureRole::BloomBright ); // 덮지 않은 패스는 첨부 선언 그대로
    SW_EXPECT_TRUE( Util::findInputRole( asset, "Composite", "Scene" ) == EngineTextureRole::SourceColor );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassInputRoleUnknown" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassInputRoleNotInput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassInputRoleNot" );      // 덮지 못한 Bright(BloomBright)는 다운 단계가 읽지 않는 역할이다
    SW_EXPECT_LOG( "RenderPipelineAsset.PassRequiredInputRole" ); // 원본이 없다
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, Util::makeXML( "<RenderPassInputRoleOverride _input=\"Bright\" _role=\"Plasma\"/>" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, Util::makeXML( "<RenderPassInputRoleOverride _input=\"Scene\" _role=\"SourceColor\"/>" ) ) );

    for ( const utf8* pPath : { "engine/pipelines/forward/forward_pipeline.xml", "engine/pipelines/forward/forward_mobile_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline.xml" } )
    {
        RenderPipelineAsset engine;
        SW_REQUIRE_TRUE( engine.load( AssetID{ pPath }, SerializeFormat::XML ) );
        SW_EXPECT_TRUE( Util::findInputRole( engine, "BloomDown2", "BloomBright" ) == EngineTextureRole::SourceColor );
    }
}

/** @brief [RenderPipelineAssetTest] 셰이더 메시지 변형은 요청했을 때 모든 패스에, 아니면 어느 패스에도 붙지 않는다. Present 표지는 Present 에만 붙는다(화면 색 메시지를 한 패스만 적는다) */
SW_TEST_CASE( RenderPipelineAssetTest, GPUMessageDefineFollowsTheRequestForEveryPass )
{
    const EngineDefaultAssets& assets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    const string               messages{ kGPUMessagesDefine };
    const string               present{ "SW_PASS_PRESENT=1" }; // 표 XML 의 Present 줄 `_passDefine`
    for ( const RenderPassTypeInfo& info : RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType )
    {
        const hashed_string type{ info.getName() };
        if ( info.hasDefaultShader() == false )
            continue;
        const vector<string> listDefine = RenderPassTypeInfo::selectShader( type, nullptr, assets )._listDefine;
        SW_EXPECT_EQUAL( GPUMessageChannel::isRequested(), VectorUtil::contains( listDefine, messages ) );
        SW_EXPECT_EQUAL( type == "Present", VectorUtil::contains( listDefine, present ) );
    }
}

/** @brief [RenderPipelineAssetTest] 화면 왜곡 누적은 왜곡 머티리얼(MATERIAL_DISTORTION)의 반투명 배치만 왜곡 퍼뮤테이션으로 그리고, 적용은 사본 · 왜곡 · 깊이를 읽는다 */
SW_TEST_CASE( RenderPipelineAssetTest, DistortionPassTypesFollowTheTable )
{
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Distortion" ).isPipelinePass() );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "DistortionApply" ).isPipelinePass() );
    const RenderPassTypeInfo& accumulate = RenderPassTypeInfo::find( "Distortion" );
    SW_EXPECT_TRUE( accumulate.usesTransparentBatch() );
    SW_EXPECT_FALSE( accumulate.writesDepth() );
    const vector<string> listDistortion{ string( kMaterialDistortionDefine ), string( "MATERIAL_BLEND_TRANSLUCENT" ) };
    const vector<string> listPlain{ string( "MATERIAL_BLEND_TRANSLUCENT" ) };
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Distortion" ).getDefaultMaterialFilter().shouldDraw( &listDistortion ) );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "Distortion" ).getDefaultMaterialFilter().shouldDraw( &listPlain ) );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "Distortion" ).getDefaultMaterialFilter().shouldDraw( nullptr ) ); // 머티리얼 없는 배치는 왜곡이 없다
    const EngineDefaultAssets& assets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    SW_EXPECT_TRUE( VectorUtil::contains( RenderPassTypeInfo::selectShader( "Distortion", nullptr, assets )._listDefine, string( "SW_PASS_DISTORTION=1" ) ) );
    const RenderPassInputSignature* pApply = RenderPassInputSignature::find( "DistortionApply" );
    SW_REQUIRE_TRUE( pApply != nullptr );
    SW_EXPECT_TRUE( pApply->hasRole( EngineTextureRole::SceneColorCopy ) );
    SW_EXPECT_TRUE( pApply->hasRole( EngineTextureRole::Distortion ) );
    SW_EXPECT_TRUE( pApply->hasRole( EngineTextureRole::SceneDepth ) );
}

/** @brief [RenderPipelineAssetTest] 엔진 포워드 · 디퍼드 · 모바일은 반투명 앞에서 왜곡을 누적하고 적용한다 — 적용 패스는 누적 패스 뒤, 반투명 앞이고 장면 색에 쓴다 */
SW_TEST_CASE( RenderPipelineAssetTest, ShippedPipelinesWireDistortion )
{
    for ( const utf8* pPath : { "engine/pipelines/forward/forward_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline.xml", "engine/pipelines/forward/forward_mobile_pipeline.xml" } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        const vector<RenderGraphPassDesc>& listPass         = asset.getDesc()._listPass;
        size_t                             accumulateIndex  = listPass.size();
        size_t                             applyIndex       = listPass.size();
        size_t                             transparentIndex = listPass.size();
        for ( size_t index = 0; index < listPass.size(); ++index )
        {
            accumulateIndex  = listPass[index]._type == "Distortion" ? index : accumulateIndex;
            applyIndex       = listPass[index]._type == "DistortionApply" ? index : applyIndex;
            transparentIndex = listPass[index]._type == "Transparent" ? index : transparentIndex;
        }
        SW_REQUIRE_TRUE_MSG( accumulateIndex < applyIndex && applyIndex < transparentIndex, pPath );
        const RenderGraphPassDesc& accumulate = listPass[accumulateIndex];
        SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( accumulate._listResolvedColorOutput.size() ) );
        SW_EXPECT_TRUE( accumulate._listResolvedColorOutput[0]._role == EngineTextureRole::Distortion );
        SW_EXPECT_TRUE( accumulate._resolvedRenderState.isAnyBlendEnabled() ); // 겹친 왜곡이 합쳐진다(가산)
    }
}

/**
 * @brief [RenderPipelineAssetTest] 순서 무관 반투명 파이프라인은 그 머티리얼을 누적 패스 하나만 그리고, 누적 → 합성 → 정렬 반투명 차례다
 * @details 변이: 파생 파이프라인의 Transparent 에서 `_excludedMaterialDefine` 을 지우면 읽기가 오류로 진다. 두 타깃의 블렌드를 가산만으로 바꾸면(알파 InvSourceAlpha 아님) 투과율 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, OrderIndependentPipelinesDrawTheMaterialOnce )
{
    const vector<string> listOrderIndependent{ string( kMaterialTranslucentDefine ), string( kMaterialOrderIndependentDefine ) };
    const vector<string> listGlass{ string( kMaterialTranslucentDefine ) };
    for ( const utf8* pPath : { "engine/pipelines/forward/forward_order_independent_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline_order_independent.xml" } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        const vector<RenderGraphPassDesc>& listPass     = asset.getDesc()._listPass;
        const RenderGraphPassDesc*         pAccumulate  = asset.findUniquePass( "WeightedTransparent" );
        const RenderGraphPassDesc*         pTransparent = asset.findUniquePass( "Transparent" );
        const RenderGraphPassDesc*         pResolve     = VectorUtil::findIf( listPass, []( const RenderGraphPassDesc& pass )
        { return pass._name == hashed_string( "TransparentResolve" ); } );
        SW_REQUIRE_TRUE_MSG( pAccumulate != nullptr && pTransparent != nullptr && pResolve != nullptr, pPath );
        SW_EXPECT_TRUE_MSG( pAccumulate < pResolve && pResolve < pTransparent, pPath );
        SW_EXPECT_TRUE( pAccumulate->_resolvedMaterialFilter.shouldDraw( &listOrderIndependent ) );
        SW_EXPECT_FALSE( pTransparent->_resolvedMaterialFilter.shouldDraw( &listOrderIndependent ) );
        SW_EXPECT_FALSE( pAccumulate->_resolvedMaterialFilter.shouldDraw( &listGlass ) );
        SW_EXPECT_TRUE( pTransparent->_resolvedMaterialFilter.shouldDraw( &listGlass ) );
        SW_REQUIRE_EQUAL( size_t{ 2 }, pAccumulate->_listResolvedColorOutput.size() );
        for ( uint32 targetIndex = 0; targetIndex < 2u; ++targetIndex )
        {
            const BlendTargetState& target = pAccumulate->_resolvedRenderState._arrBlendTarget[targetIndex];
            SW_EXPECT_TRUE( target._sourceColor == BlendFactor::One && target._destinationColor == BlendFactor::One );             // 색 · 무게는 더한다
            SW_EXPECT_TRUE( target._sourceAlpha == BlendFactor::Zero && target._destinationAlpha == BlendFactor::InvSourceAlpha ); // 투과율은 곱한다
        }
        // 합성은 색과 반응 마스크를 쓴다 — 누적 패스는 마스크를 쓰지 못해 합성이 대신 쓰고, 빠지면 TAA 가 순서 무관 반투명의 덮임을 모른다.
        SW_REQUIRE_EQUAL( size_t{ 2 }, pResolve->_listResolvedColorOutput.size() );
        SW_REQUIRE_EQUAL( size_t{ 3 }, pTransparent->_listResolvedColorOutput.size() );
        SW_EXPECT_TRUE( pResolve->_listResolvedColorOutput[0]._attachment == pTransparent->_listResolvedColorOutput[0]._attachment );
        SW_EXPECT_TRUE( pResolve->_listResolvedColorOutput[1]._attachment == pTransparent->_listResolvedColorOutput[2]._attachment );
    }
}

/** @brief [RenderPipelineAssetTest] 가중 누적 패스가 있는데 정렬 반투명이 그 머티리얼을 빼지 않거나, 누적의 출력이 둘이 아니면 읽기 오류다 */
SW_TEST_CASE( RenderPipelineAssetTest, WeightedTransparentNeedsExclusionAndTwoOutputs )
{
    using Util                             = OrderIndependentTestUtil;
    static constexpr const utf8* kOutputs  = "<item>Accumulation</item><item>Weight</item>";
    static constexpr const utf8* kExcludes = "_excludedMaterialDefine=\"MATERIAL_TAG_ORDER_INDEPENDENT\"";
    RenderPipelineAsset          accepted;
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( accepted, Util::makeXML( kOutputs, kExcludes ) ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassOrderIndependentDrawnTwice" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassColorOutputsG" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, Util::makeXML( kOutputs, "" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, Util::makeXML( "<item>Accumulation</item>", kExcludes ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 후처리 시작 자리(모듈 확장 패스의 PrePostProcess)는 장면을 그리는 패스가 모두 끝난 뒤, 톤맵 앞이다
 * @details 변이: `findPostProcessStart` 가 장면 메시 패스를 보지 않으면 깊이 프리패스 포워드 · 디퍼드에서 조명 앞의 접촉 그림자 · SSAO 를 골라 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, PostProcessStartsAfterTheSceneIsDrawn )
{
    for ( const utf8* pPath : { "engine/pipelines/forward/forward_pipeline.xml", "engine/pipelines/forward/forward_prepass_pipeline.xml", "engine/pipelines/forward/forward_mobile_pipeline.xml",
                                "engine/pipelines/forward/forward_multisample_pipeline.xml", "engine/pipelines/deferred/deferred_pipeline.xml", "dev/engine/pipelines/extension_pass_pipeline.xml" } )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        const vector<RenderGraphPassDesc>& listPass     = asset.getDesc()._listPass;
        const size_t                       startIndex   = asset.findPostProcessStart();
        const RenderGraphPassDesc* const   pTransparent = asset.findUniquePass( "Transparent" );
        const RenderGraphPassDesc* const   pTonemap     = asset.findTonemapPass();
        SW_REQUIRE_TRUE_MSG( startIndex < listPass.size() && pTransparent != nullptr && pTonemap != nullptr, pPath );
        SW_EXPECT_TRUE_MSG( &listPass[startIndex] > pTransparent && &listPass[startIndex] <= pTonemap, pPath );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 멀티샘플 파이프라인은 불투명 · 하늘을 멀티샘플에 그리고, 풀고 나서 반투명을 단일 샘플에 그린다. 깊이 프리패스는 단일 샘플 장면 깊이를 쓴다
 * @details 변이: 리졸브 패스를 지우면 SceneColor 를 아무도 채우지 않은 채 반투명이 그린다 — 차례 단언이 진다. 프리패스를 멀티샘플 깊이로 바꾸면 AO · 데칼이 읽지 못해 로드가 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, MultisamplePipelineResolvesBeforeTransparent )
{
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( asset.load( AssetID{ "engine/pipelines/forward/forward_multisample_pipeline.xml" }, SerializeFormat::XML ) );
    const RenderPipelineDesc&  desc         = asset.getDesc();
    const RenderGraphPassDesc* pPrepass     = asset.findUniquePass( "DepthPrepass" );
    const RenderGraphPassDesc* pOpaque      = asset.findUniquePass( "ForwardOpaque" );
    const RenderGraphPassDesc* pSky         = asset.findUniquePass( "Sky" );
    const RenderGraphPassDesc* pTransparent = asset.findUniquePass( "Transparent" );
    const RenderGraphPassDesc* pResolve     = VectorUtil::findIf( desc._listPass, []( const RenderGraphPassDesc& pass )
    { return pass._name == hashed_string( "SceneColorResolve" ); } );
    SW_REQUIRE_TRUE( pPrepass != nullptr && pOpaque != nullptr );
    SW_REQUIRE_TRUE( pSky != nullptr && pTransparent != nullptr && pResolve != nullptr );
    SW_EXPECT_TRUE( pPrepass < pOpaque && pOpaque < pSky );
    SW_EXPECT_TRUE( pSky < pResolve && pResolve < pTransparent );

    for ( const RenderGraphPassDesc* pPass : { pOpaque, pSky } )
    {
        const RenderPassAttachment* pDepth = desc.findAttachment( pPass->_depthAttachment );
        const RenderPassAttachment* pColor = desc.findAttachment( pPass->_listResolvedColorOutput[0]._attachment );
        SW_REQUIRE_TRUE( pDepth != nullptr && pColor != nullptr );
        SW_EXPECT_TRUE( pDepth->isMultisample() && pColor->isMultisample() );
    }
    for ( const RenderGraphPassDesc* pPass : { pPrepass, pTransparent } )
    {
        const RenderPassAttachment* pDepth = desc.findAttachment( pPass->_depthAttachment );
        SW_REQUIRE_TRUE( pDepth != nullptr );
        SW_EXPECT_FALSE( pDepth->isMultisample() );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 멀티샘플 파이프라인은 외곽선 껍질의 깊이를 단일 샘플 장면 깊이에도 쓴다 — 깊이를 읽는 뒤 패스보다 먼저다
 * @details 변이: 외곽선 깊이 패스를 지우면 안개 · 피사계 심도 · 후처리 머티리얼 · 반투명이 외곽선 자리에서 배경의 깊이를 읽는다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, MultisamplePipelineKeepsOutlineDepth )
{
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( asset.load( AssetID{ "engine/pipelines/forward/forward_multisample_pipeline.xml" }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* pOutline      = asset.findUniquePass( "MeshOutline" );
    const RenderGraphPassDesc* pOutlineDepth = asset.findUniquePass( "MeshOutlineDepth" );
    SW_REQUIRE_TRUE( pOutline != nullptr && pOutlineDepth != nullptr );
    SW_EXPECT_TRUE( pOutlineDepth->_depthAttachment == hashed_string( "SceneDepth" ) );
    SW_EXPECT_TRUE( pOutline < pOutlineDepth );
    for ( const utf8* pReader : { "Transparent", "Fog", "DepthOfField", "PostMaterialBeforeTonemap" } )
    {
        const RenderGraphPassDesc* pPass = VectorUtil::findIf( asset.getDesc()._listPass, [pReader]( const RenderGraphPassDesc& pass )
        { return pass._name == hashed_string( pReader ); } );
        SW_REQUIRE_TRUE_MSG( pPass != nullptr, pReader );
        SW_EXPECT_TRUE_MSG( pOutlineDepth < pPass, pReader );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 그릴 것이 없는 프레임에 빼도 되는 패스는 쓰는 첨부를 앞의 늘 도는 패스가 먼저 쓴 패스뿐이다(`_bDrawsOverEarlierPass`)
 * @details 디퍼드의 반투명 · 메시 외곽선은 G버퍼가 쓴 색 · 깊이 위에 그리고, G버퍼는 그 첨부들의 첫 쓰기다. 멀티샘플 포워드의 반투명은 푼 장면 색(리졸브 — 읽는 쪽이 없으면 빠진다)과
 *          단일 샘플 깊이(프리패스 — 와이어프레임에서 빠진다) 위라 첫 쓰기일 수 있다.
 *          변이: 조건으로 꺼지는 패스의 쓰기까지 세면 멀티샘플의 반투명이 올라, 그릴 것이 없는 와이어프레임 프레임에 깊이 지우기가 빠진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, EmptyPassIsDroppableOnlyOverAlwaysWrittenAttachments )
{
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ "engine/pipelines/deferred/deferred_pipeline.xml" }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* pGBuffer     = deferred.findUniquePass( "GBuffer" );
    const RenderGraphPassDesc* pOutline     = deferred.findUniquePass( "MeshOutline" );
    const RenderGraphPassDesc* pTransparent = deferred.findUniquePass( "Transparent" );
    SW_REQUIRE_TRUE( pGBuffer != nullptr && pOutline != nullptr && pTransparent != nullptr );
    SW_EXPECT_TRUE( pGBuffer->_bDrawsOverEarlierPass == SW_FALSE );
    SW_EXPECT_TRUE( pOutline->_bDrawsOverEarlierPass == SW_TRUE );
    SW_EXPECT_TRUE( pTransparent->_bDrawsOverEarlierPass == SW_TRUE );

    RenderPipelineAsset multisample;
    SW_REQUIRE_TRUE( multisample.load( AssetID{ "engine/pipelines/forward/forward_multisample_pipeline.xml" }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* pMultisampleTransparent = multisample.findUniquePass( "Transparent" );
    SW_REQUIRE_NOT_NULL( pMultisampleTransparent );
    SW_EXPECT_TRUE( pMultisampleTransparent->_bDrawsOverEarlierPass == SW_FALSE );
}

/**
 * @brief [RenderPipelineAssetTest] 샘플 수가 2 이거나, 색 · 깊이의 샘플 수가 다르거나, 푸는 대상의 형식이 다르거나, 셰이더가 멀티샘플을 읽으면 읽기 오류다
 * @details 변이: 검증 하나를 지우면 그 묶음이 읽혀 진다(지우기 전에는 프레임마다 RHI 거절 로그만 남고 화면이 빈다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, MultisampleAttachmentsFollowTheRules )
{
    using Util                                = MultisampleTestUtil;
    static constexpr const utf8* kColorFormat = "R16G16B16A16_FLOAT";
    RenderPipelineAsset          accepted;
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( accepted, Util::makeXML( 4, kColorFormat, "SceneColor" ) ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.AttachmentSampleCountInvalid" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassOutputsSampleCount" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassResolveTarget" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassReadsMultisample" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    RenderPipelineAsset rejected;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, Util::makeXML( 2, kColorFormat, "SceneColor" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, Util::makeXML( 4, "R10G10B10A2_UNORM", "SceneColor" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( rejected, Util::makeXML( 4, kColorFormat, "ColorMultisample" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 좁은 색 판은 `_compactFormat` 을 적은 첨부만 바꾸고 복사 출력은 원본의 형식을 따른다. 원래 판은 그대로다.
 * @details 변이: 복사 출력이 원본을 따르지 않으면 포워드의 좁은 판이 복사 형식 검사(PassResolveTarget)에 져 읽히지 않는다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, CompactVariantNarrowsTheDeclaredAttachments )
{
    const auto getFormat = []( const RenderPipelineAsset& asset, string_view name )
    {
        const RenderPassAttachment* pAttachment = asset.getDesc().findAttachment( hashed_string( name ) );
        return pAttachment != nullptr ? pAttachment->_format : RHIFormat::Unknown;
    };

    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( forward.load( AssetID{ "engine/pipelines/forward/forward_pipeline.xml" }, SerializeFormat::XML ) );
    SW_REQUIRE_TRUE( forward.getCompactColorVariant() != nullptr );
    const RenderPipelineAsset& forwardCompact = *forward.getCompactColorVariant();
    SW_EXPECT_TRUE( getFormat( forwardCompact, "SceneColor" ) == RHIFormat::R11G11B10_FLOAT );
    SW_EXPECT_TRUE( getFormat( forwardCompact, "SceneColorCopy" ) == RHIFormat::R11G11B10_FLOAT );
    SW_EXPECT_TRUE( getFormat( forwardCompact, "PostMaterialHDRColor" ) == RHIFormat::R11G11B10_FLOAT );
    SW_EXPECT_TRUE( getFormat( forwardCompact, "TonemapColor" ) == RHIFormat::R10G10B10A2_UNORM );
    SW_EXPECT_TRUE( getFormat( forward, "SceneColor" ) == RHIFormat::R16G16B16A16_FLOAT );

    // 디퍼드의 조명 색은 16F 라 그 사본도 16F 로 남는다.
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ "engine/pipelines/deferred/deferred_pipeline.xml" }, SerializeFormat::XML ) );
    SW_REQUIRE_TRUE( deferred.getCompactColorVariant() != nullptr );
    const RenderPipelineAsset& deferredCompact = *deferred.getCompactColorVariant();
    SW_EXPECT_TRUE( getFormat( deferredCompact, "LitColor" ) == RHIFormat::R16G16B16A16_FLOAT );
    SW_EXPECT_TRUE( getFormat( deferredCompact, "SceneColorCopy" ) == RHIFormat::R16G16B16A16_FLOAT );
    SW_EXPECT_TRUE( getFormat( deferredCompact, "BloomBright" ) == RHIFormat::R11G11B10_FLOAT );
}

/** @brief [RenderPipelineAssetTest] 왜곡 적용이 왜곡 입력을 적지 않으면 읽기 오류다(입력 계약) */
SW_TEST_CASE( RenderPipelineAssetTest, DistortionApplyNeedsItsInputs )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassRequiredInputRole" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    const string        xml = "<RenderPipelineDesc _name=\"DistortionApply\"><_listAttachment>"
                              "<RenderPassAttachment _name=\"SceneColor\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                              "<RenderPassAttachment _name=\"SceneColorCopy\" _role=\"SceneColorCopy\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                              "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                              "</_listAttachment><_listPass>"
                              "<RenderGraphPassDesc _name=\"Apply\" _type=\"DistortionApply\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\">"
                              "<_listInput><item>SceneColorCopy</item><item>SceneDepth</item></_listInput><_listOutput><item>SceneColor</item></_listOutput></RenderGraphPassDesc>"
                              "</_listPass></RenderPipelineDesc>";
    RenderPipelineAsset asset;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, xml ) );
}

/** @brief [RenderPipelineAssetTest] 후처리 머티리얼 패스는 자리를 하나 적고, 자리마다 하나이며, 톤맵 대신 자리는 앞의 패스가 쓴 출력 위에 그린다 — 엔진 디퍼드는 세 자리를 모두 둔다 */
SW_TEST_CASE( RenderPipelineAssetTest, PostProcessMaterialPassesNameOneLocation )
{
    using Util = PostMaterialTestUtil;
    SW_EXPECT_LOG( "RenderPipelineAsset.PassBlendableLocation" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassPostMaterialLocationTwice" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassPostMaterialReplacingBase" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    const string        tonemap = Util::makePass( "Tonemap", "Tonemap", "", "HDRPost", "LDR" );
    RenderPipelineAsset asset;
    // 톤맵 앞 자리 하나 — 읽힌다.
    const string                              before = Util::makePass( "Before", "PostProcessMaterial", "_blendableLocation=\"BeforeTonemap\"", "HDR", "HDRPost" );
    StringBuilder<constant::buffer::kMax1024> passes;
    passes.appendFormat( "%#%#", before, tonemap );
    SW_EXPECT_TRUE( RenderPipelineTestUtil::load( asset, Util::makeXML( passes.view() ) ) );
    // 자리를 적지 않았다.
    passes.clear();
    passes.appendFormat( "%#%#", Util::makePass( "Before", "PostProcessMaterial", "", "HDR", "HDRPost" ), tonemap );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( passes.view() ) ) );
    // 같은 자리 둘.
    passes.clear();
    passes.appendFormat( "%#%#%#", before, tonemap, Util::makePass( "Again", "PostProcessMaterial", "_blendableLocation=\"BeforeTonemap\"", "HDR", "HDRAgain" ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( passes.view() ) ) );
    // 톤맵 대신 자리가 톤맵보다 앞이다 — 덮을 출력이 아직 없다.
    passes.clear();
    passes.appendFormat( "%#%#", Util::makePass( "Replace", "PostProcessMaterial", "_blendableLocation=\"ReplacingTonemap\"", "HDRPost", "LDR" ),
                         Util::makePass( "Tone", "Tonemap", "", "HDR", "HDRPost" ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( passes.view() ) ) );

    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ) }, SerializeFormat::XML ) );
    uint32 locationMask = 0;
    for ( const RenderGraphPassDesc& pass : deferred.getDesc()._listPass )
    {
        if ( pass._type == "PostProcessMaterial" )
            locationMask |= 1u << static_cast<uint32>( pass._blendableLocation );
    }
    const uint32 expected = ( 1u << static_cast<uint32>( PostProcessBlendableLocation::BeforeTonemap ) ) | ( 1u << static_cast<uint32>( PostProcessBlendableLocation::AfterTonemap ) ) |
                            ( 1u << static_cast<uint32>( PostProcessBlendableLocation::ReplacingTonemap ) );
    SW_EXPECT_EQUAL( expected, locationMask );
}

/**
 * @brief [RenderPipelineAssetTest] 후처리 머티리얼을 지원하는 모든 파이프라인은 세 자리(톤맵 앞 · 뒤 · 대신)를 두고, 그 결과를 뒤 패스가 읽는다
 * @details 포워드에 패스가 없어 기본 파이프라인을 쓰는 게임 씬의 후처리 머티리얼이 말없이 빠졌다. 변이: 포워드의 패스를 지우면 첫 단언이, `Present` 가 패스 앞 첨부를 읽으면 마지막 단언이 진다.
 *          원본과 출력의 형식 · 해상도 공간이 다르면 블렌더블이 없는 프레임(원본을 그대로 넘긴다)과 있는 프레임의 그림이 달라진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, EveryPipelineDrawsPostProcessMaterials )
{
    for ( const string& id : RenderPipelineTestUtil::collectPipelineIDs( true ) )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( id ) }, SerializeFormat::XML ), id.c_str() );
        if ( VectorUtil::contains( asset.getDesc()._listUnsupportedFeature, RenderPipelineFeature::PostProcessMaterial ) )
            continue;
        const RenderPipelineDesc& desc = asset.getDesc();
        for ( const PostProcessBlendableLocation location : { PostProcessBlendableLocation::BeforeTonemap, PostProcessBlendableLocation::AfterTonemap } )
        {
            const RenderGraphPassDesc* pPass = asset.findPostProcessMaterialPass( location );
            SW_REQUIRE_TRUE_MSG( pPass != nullptr, id.c_str() );
            SW_REQUIRE_TRUE_MSG( pPass->_listInput.empty() == false && pPass->_listOutput.size() == 1, id.c_str() );

            const RenderPassAttachment* pSource = desc.findAttachment( pPass->_listInput[0] );
            const RenderPassAttachment* pOutput = desc.findAttachment( pPass->_listOutput[0] );
            SW_REQUIRE_TRUE_MSG( pSource != nullptr && pOutput != nullptr, id.c_str() );
            SW_EXPECT_TRUE_MSG( pSource->_format == pOutput->_format, id.c_str() );
            SW_EXPECT_TRUE_MSG( pSource->_resolutionSpace == pOutput->_resolutionSpace, id.c_str() );

            bool bRead = false;
            for ( size_t passIndex = static_cast<size_t>( pPass - desc._listPass.data() ) + 1; passIndex < desc._listPass.size(); ++passIndex )
            {
                bRead = bRead || VectorUtil::contains( desc._listPass[passIndex]._listInput, pPass->_listOutput[0] );
            }
            SW_EXPECT_TRUE_MSG( bRead, id.c_str() );
        }

        // 톤맵 뒤 중간 대상은 톤맵 앞 원본 색의 형식을 따른다 — 8 비트면 HDR 화면 출력의 신호가 뭉개진다.
        const RenderPassAttachment* pBeforeSource = desc.findAttachment( asset.findPostProcessMaterialPass( PostProcessBlendableLocation::BeforeTonemap )->_listInput[0] );
        const RenderPassAttachment* pAfterSource  = desc.findAttachment( asset.findPostProcessMaterialPass( PostProcessBlendableLocation::AfterTonemap )->_listInput[0] );
        SW_EXPECT_TRUE_MSG( pBeforeSource->_format == pAfterSource->_format, id.c_str() );

        // 톤맵 대신 자리는 톤맵 패스 뒤에서 같은 출력에 덮는다. 톤맵 없이 부호화만 하는 파생(2D · 툰)도 이름이 Tonemap 인 자리를 둔다.
        const RenderGraphPassDesc* pReplacing = asset.findPostProcessMaterialPass( PostProcessBlendableLocation::ReplacingTonemap );
        const RenderGraphPassDesc* pTonemap   = VectorUtil::findIf( desc._listPass, []( const RenderGraphPassDesc& pass )
        { return pass._name == hashed_string( "Tonemap" ); } );
        SW_REQUIRE_TRUE_MSG( pReplacing != nullptr && pTonemap != nullptr, id.c_str() );
        SW_EXPECT_TRUE_MSG( pTonemap < pReplacing, id.c_str() );
        SW_EXPECT_TRUE_MSG( pReplacing->_listOutput == pTonemap->_listOutput, id.c_str() );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 그림자 모멘트 맵은 제 역할의 칸에 걸리고, 읽는 패스는 깊이 그림자 맵도 함께 적는다(모멘트 패스가 돌지 않는 뷰가 읽는다). 모바일 · 2D 에는 패스가 없다
 * @details 변이: 모멘트 첨부의 역할을 ShadowMap 으로 되돌리면 깊이와 같은 칸을 덮어쓴다. 깊이를 빼면 필터 0 · 1 의 그림자가 사라진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, ShadowMomentHasItsOwnRoleBesideTheDepth )
{
    uint32 readerCount{ 0 };
    for ( const string& id : RenderPipelineTestUtil::collectPipelineIDs( true ) )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( id ) }, SerializeFormat::XML ), id.c_str() );
        uint32 momentPassCount{ 0 };
        for ( const RenderGraphPassDesc& pass : asset.getDesc()._listPass )
        {
            const bool bMomentPass = pass._type == "ShadowMoment";
            momentPassCount += bMomentPass ? 1u : 0u;
            bool bReadsMoment{ false };
            bool bReadsDepth{ false };
            for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
            {
                if ( input._attachment == hashed_string( "ShadowMoment" ) )
                    SW_EXPECT_TRUE_MSG( input._role == EngineTextureRole::ShadowMoment, id.c_str() );
                bReadsMoment = bReadsMoment || input._role == EngineTextureRole::ShadowMoment;
                bReadsDepth  = bReadsDepth || input._role == EngineTextureRole::ShadowMap;
            }
            if ( bMomentPass )
            {
                SW_EXPECT_TRUE_MSG( bReadsMoment != bReadsDepth, id.c_str() ); // 첫 패스는 깊이만, 둘째는 첫 패스의 모멘트만
                continue;
            }
            if ( bReadsMoment == false )
                continue;
            ++readerCount;
            SW_EXPECT_TRUE_MSG( bReadsDepth, id.c_str() );
        }
        const bool bNoMoment = id.find( "mobile" ) != string::npos || id.find( "2d" ) != string::npos;
        SW_EXPECT_TRUE_MSG( bNoMoment == false || momentPassCount == 0, id.c_str() );
    }
    SW_EXPECT_TRUE( readerCount >= 4u ); // 포워드 · 프리패스 포워드 · 디퍼드의 조명과 포워드 전용
}

/**
 * @brief [RenderPipelineAssetTest] 모멘트 패스는 그림자 깊이나 앞 패스의 모멘트 하나만 읽는다. 입력이 없거나 둘 다 적으면 읽기 오류다
 * @details 변이: `validateShadowMomentInputs` 를 지우면 두 거절 단언이 진다(계약 표의 두 역할은 모두 고를 수 있는 입력이라 빈 목록도 지난다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, ShadowMomentPassReadsExactlyOneSource )
{
    const auto makeXML = []( string_view verticalInput )
    {
        StringBuilder<constant::buffer::kMax2048> xml;
        xml.appendFormat( "<RenderPipelineDesc _name=\"Test\"><_listAttachment>"
                          "<RenderPassAttachment _name=\"CasterDepth\" _role=\"ShadowMap\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                          "<RenderPassAttachment _name=\"MomentH\" _role=\"ShadowMoment\" _format=\"R32G32_FLOAT\" _clearColor=\"0,0,0,0\" _loadOp=\"Clear\"/>"
                          "<RenderPassAttachment _name=\"MomentV\" _role=\"ShadowMoment\" _format=\"R32G32_FLOAT\" _clearColor=\"0,0,0,0\" _loadOp=\"Clear\"/>"
                          "</_listAttachment><_listPass>"
                          "<RenderGraphPassDesc _name=\"Shadow\" _type=\"Shadow\" _depthAttachment=\"CasterDepth\" %#>"
                          "<_listInput/><_listOutput><item>CasterDepth</item></_listOutput></RenderGraphPassDesc>"
                          "<RenderGraphPassDesc _name=\"Horizontal\" _type=\"ShadowMoment\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\">"
                          "<_listInput><item>CasterDepth</item></_listInput><_listOutput><item>MomentH</item></_listOutput></RenderGraphPassDesc>"
                          "<RenderGraphPassDesc _name=\"Vertical\" _type=\"ShadowMoment\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\">"
                          "<_listInput>%#</_listInput><_listOutput><item>MomentV</item></_listOutput></RenderGraphPassDesc>"
                          "</_listPass></RenderPipelineDesc>",
                          RenderPipelineTestUtil::kOpaqueState, verticalInput );
        return xml.toString();
    };
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, makeXML( "<item>MomentH</item>" ) ) );

    SW_EXPECT_LOG( "RenderPipelineAsset.PassShadowMomentInput" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, makeXML( "" ) ) );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, makeXML( "<item>CasterDepth</item><item>MomentH</item>" ) ) );
}

/** @brief [RenderPipelineAssetTest] 데칼 패스는 DBufferA · B · C 에만 쓴다(차례 그대로) — 엔진 디퍼드 · 포워드 프리패스 · 모바일 프리패스는 깊이 프리패스 뒤 · 베이스 패스 앞에 두고 베이스 패스가 셋을 읽는다 */
SW_TEST_CASE( RenderPipelineAssetTest, DecalPassWritesTheDBuffer )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassBlendOff" ); // 틀린 파이프라인은 블렌드도 꺼 두었다 — 경고가 함께 난다
    SW_EXPECT_LOG( "RenderPipelineAsset.PassDecalOutputs" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    const string        xml = "<RenderPipelineDesc _name=\"Decal\"><_listAttachment>"
                              "<RenderPassAttachment _name=\"SceneColor\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>"
                              "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>"
                              "</_listAttachment><_listPass>"
                              "<RenderGraphPassDesc _name=\"Decal\" _type=\"Decal\" _cullMode=\"Front\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\">"
                              "<_listInput><item>SceneDepth</item></_listInput><_listOutput><item>SceneColor</item></_listOutput></RenderGraphPassDesc>"
                              "</_listPass></RenderPipelineDesc>";
    RenderPipelineAsset asset;
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, xml ) );

    const hashed_string arrBasePass[] = { "GBuffer", "ForwardOpaque", "ForwardOpaque" };
    const string_view   arrPath[]     = { "engine/pipelines/deferred/deferred_pipeline.xml", "engine/pipelines/forward/forward_prepass_pipeline.xml", "engine/pipelines/forward/forward_mobile_prepass_pipeline.xml" };
    for ( size_t pipelineIndex = 0; pipelineIndex < SW_COUNT_OF( arrPath ); ++pipelineIndex )
    {
        RenderPipelineAsset engine;
        SW_REQUIRE_TRUE( engine.load( AssetID{ arrPath[pipelineIndex] }, SerializeFormat::XML ) );
        const vector<RenderGraphPassDesc>& listPass     = engine.getDesc()._listPass;
        size_t                             prepassIndex = listPass.size();
        size_t                             decalIndex   = listPass.size();
        size_t                             baseIndex    = listPass.size();
        for ( size_t index = 0; index < listPass.size(); ++index )
        {
            prepassIndex = listPass[index]._type == "DepthPrepass" ? index : prepassIndex;
            decalIndex   = listPass[index]._type == "Decal" ? index : decalIndex;
            baseIndex    = listPass[index]._type == arrBasePass[pipelineIndex] ? index : baseIndex;
        }
        SW_REQUIRE_TRUE( prepassIndex < decalIndex && decalIndex < baseIndex && baseIndex < listPass.size() );
        SW_EXPECT_TRUE( listPass[decalIndex]._resolvedRenderState.isAnyBlendEnabled() );
        size_t dbufferReadCount = 0;
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : listPass[baseIndex]._listResolvedInput )
        {
            dbufferReadCount += ( EngineTextureRole::DBufferA <= input._role && input._role <= EngineTextureRole::DBufferC ) ? 1u : 0u;
        }
        SW_EXPECT_EQUAL( size_t( 3 ), dbufferReadCount );
    }
}

/** @brief [RenderPipelineAssetTest] 볼륨 구름은 하늘 앞에서 저해상도 첨부에 걷고 스카이 패스가 그것을 선택 입력으로 읽는다 — 하늘이 없는 2D 파이프라인에는 없다 */
SW_TEST_CASE( RenderPipelineAssetTest, VolumetricCloudsFeedTheSkyPass )
{
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "VolumetricClouds" ).isViewPass() );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "VolumetricClouds" ).shouldCullWhenUnconsumed() ); // 구름이 없는 뷰는 출력이 없다
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Sky" ).getInputContract().hasRole( EngineTextureRole::SkyClouds ) );
    for ( const string_view path : { string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ), string_view( "engine/pipelines/forward/forward_pipeline.xml" ), string_view( "engine/pipelines/forward/forward_prepass_pipeline.xml" ) } )
    {
        RenderPipelineAsset engine;
        SW_REQUIRE_TRUE( engine.load( AssetID{ path }, SerializeFormat::XML ) );
        const vector<RenderGraphPassDesc>& listPass   = engine.getDesc()._listPass;
        size_t                             cloudIndex = listPass.size();
        size_t                             skyIndex   = listPass.size();
        for ( size_t index = 0; index < listPass.size(); ++index )
        {
            cloudIndex = listPass[index]._type == "VolumetricClouds" ? index : cloudIndex;
            skyIndex   = listPass[index]._type == "Sky" ? index : skyIndex;
        }
        SW_REQUIRE_TRUE( cloudIndex < skyIndex && skyIndex < listPass.size() );
        SW_REQUIRE_EQUAL( size_t( 1 ), listPass[cloudIndex]._listResolvedColorOutput.size() );
        const hashed_string& output    = listPass[cloudIndex]._listResolvedColorOutput[0]._attachment;
        bool                 bSkyReads = false;
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : listPass[skyIndex]._listResolvedInput )
        {
            bSkyReads = bSkyReads || ( input._attachment == output && input._role == EngineTextureRole::SkyClouds );
        }
        SW_EXPECT_TRUE( bSkyReads );
    }
    RenderPipelineAsset flat;
    SW_REQUIRE_TRUE( flat.load( AssetID{ "engine/pipelines/forward/forward_2d_pipeline.xml" }, SerializeFormat::XML ) );
    for ( const RenderGraphPassDesc& pass : flat.getDesc()._listPass )
    {
        SW_EXPECT_TRUE( pass._type != "VolumetricClouds" );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 대기 LUT 넷은 하늘 · 안개 앞에서 고정 크기 첨부에 쓰고, 전달률 · 다중 산란 첨부 크기는 CPU 거울(`SkyAtmosphereTables`)의 상수와 같다
 * @details 변이: XML 의 LUT 크기를 바꾸면 크기 단언이, LUT 패스를 하늘 뒤로 옮기면 차례 단언이, 안개 패스의 공중 원근 입력을 지우면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, SkyAtmosphereLutsFeedSkyAndFog )
{
    for ( const string_view path : { string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ), string_view( "engine/pipelines/forward/forward_pipeline.xml" ) } )
    {
        RenderPipelineAsset engine;
        SW_REQUIRE_TRUE( engine.load( AssetID{ path }, SerializeFormat::XML ) );
        const auto findSize = [&engine]( const hashed_string& name ) -> const RenderPassAttachment*
        { return VectorUtil::findIf( engine.getDesc()._listAttachment, [&name]( const RenderPassAttachment& attachment )
          { return attachment._name == name; } ); };
        const RenderPassAttachment* pTransmittance = findSize( "SkyTransmittanceLUT" );
        const RenderPassAttachment* pMultiple      = findSize( "SkyMultiScatteringLUT" );
        SW_REQUIRE_TRUE( pTransmittance != nullptr && pMultiple != nullptr );
        SW_EXPECT_EQUAL( SkyAtmosphereTables::kTransmittanceWidth, pTransmittance->_width );
        SW_EXPECT_EQUAL( SkyAtmosphereTables::kTransmittanceHeight, pTransmittance->_height );
        SW_EXPECT_EQUAL( SkyAtmosphereTables::kMultiScatteringSize, pMultiple->_width );
        SW_EXPECT_EQUAL( SkyAtmosphereTables::kMultiScatteringSize, pMultiple->_height );

        const vector<RenderGraphPassDesc>& listPass    = engine.getDesc()._listPass;
        size_t                             viewIndex   = listPass.size();
        size_t                             aerialIndex = listPass.size();
        size_t                             skyIndex    = listPass.size();
        size_t                             fogIndex    = listPass.size();
        for ( size_t index = 0; index < listPass.size(); ++index )
        {
            viewIndex   = listPass[index]._type == "SkyViewLUT" ? index : viewIndex;
            aerialIndex = listPass[index]._type == "SkyAerialPerspective" ? index : aerialIndex;
            skyIndex    = listPass[index]._type == "Sky" ? index : skyIndex;
            fogIndex    = listPass[index]._type == "Fog" ? index : fogIndex;
        }
        SW_REQUIRE_TRUE( viewIndex < skyIndex && aerialIndex < fogIndex && fogIndex < listPass.size() );
        bool bSkyReadsView = false;
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : listPass[skyIndex]._listResolvedInput )
        {
            bSkyReadsView = bSkyReadsView || input._role == EngineTextureRole::SkyView;
        }
        SW_EXPECT_TRUE( bSkyReadsView );
        bool bFogReadsAerial = false;
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : listPass[fogIndex]._listResolvedInput )
        {
            bFogReadsAerial = bFogReadsAerial || input._role == EngineTextureRole::SkyAerialPerspective;
        }
        SW_EXPECT_TRUE( bFogReadsAerial );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 2 단계 가림의 뒤 단계(`LateOcclusion`)는 엔진 디퍼드 · 포워드 프리패스에서 깊이 프리패스 뒤 · 베이스 패스 앞의 뷰 패스이고 XML 은 자리만 적는다
 * @details 쓰는 자원(장면 깊이 · 깊이 사본 · HZB · 컬링 버퍼)은 종류가 선언한다(`FrameGraphExecutor::appendEngineResourceAccesses`) — XML 입력 · 출력 · 셰이더가 비어 있어야 한다.
 *          결함이면 뒤 단계가 깊이 프리패스 몸통 안에 숨어 선언 없이 컬링 버퍼를 옮기던 모양으로 돌아가거나, 베이스 패스 뒤에 와 더한 인스턴스가 그 프레임에 빠진다.
 *          변이: XML 에서 패스를 지우면 찾기 단언이, 베이스 패스 뒤로 옮기면 차례 단언이 진다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, LateOcclusionSitsBetweenDepthPrepassAndBasePass )
{
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "LateOcclusion" ).isViewPass() );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "LateOcclusion" ).isFramePass() );
    const hashed_string arrBasePass[] = { "GBuffer", "ForwardOpaque" };
    const string_view   arrPath[]     = { "engine/pipelines/deferred/deferred_pipeline.xml", "engine/pipelines/forward/forward_prepass_pipeline.xml" };
    for ( size_t pipelineIndex = 0; pipelineIndex < SW_COUNT_OF( arrPath ); ++pipelineIndex )
    {
        RenderPipelineAsset engine;
        SW_REQUIRE_TRUE( engine.load( AssetID{ arrPath[pipelineIndex] }, SerializeFormat::XML ) );
        const vector<RenderGraphPassDesc>& listPass     = engine.getDesc()._listPass;
        size_t                             prepassIndex = listPass.size();
        size_t                             lateIndex    = listPass.size();
        size_t                             baseIndex    = listPass.size();
        for ( size_t index = 0; index < listPass.size(); ++index )
        {
            prepassIndex = listPass[index]._type == "DepthPrepass" ? index : prepassIndex;
            lateIndex    = listPass[index]._type == "LateOcclusion" ? index : lateIndex;
            baseIndex    = listPass[index]._type == arrBasePass[pipelineIndex] ? index : baseIndex;
        }
        SW_REQUIRE_TRUE( prepassIndex < lateIndex && lateIndex < baseIndex && baseIndex < listPass.size() );
        const RenderGraphPassDesc& late = listPass[lateIndex];
        SW_EXPECT_TRUE( late._listInput.empty() && late._listOutput.empty() && late._shaderPath.empty() && late._depthAttachment.empty() );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 프레임 자원 · 프레임 패스를 읽는다 — 종류(Persistent · External)와 입출력이 그대로 오고, 선언한 종류만 "선언함" 이다
 */
SW_TEST_CASE( RenderPipelineAssetTest, FrameGraphDeclarationsLoad )
{
    using Util = FrameGraphTestUtil;
    RenderPipelineAsset asset;
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, Util::kCullPass ) ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), asset.getDesc()._listResource.size() );
    SW_EXPECT_TRUE( asset.getDesc()._listResource[2]._type == RenderGraphResourceType::Persistent );
    SW_REQUIRE_EQUAL( size_t( 1 ), asset.getDesc()._listFramePass.size() );
    SW_EXPECT_TRUE( asset.getDesc()._listFramePass[0]._type == "GPUCull" );
    SW_EXPECT_EQUAL( size_t( 2 ), asset.getDesc()._listFramePass[0]._listInput.size() );
    SW_EXPECT_TRUE( asset.hasFramePass( "GPUCull" ) );
    SW_EXPECT_FALSE( asset.hasFramePass( "LightGrid" ) );
}

/**
 * @brief [RenderPipelineAssetTest] 프레임 그래프가 실행과 맞지 않으면 읽기 오류다 — 뷰 패스 종류 · 첨부 이름 입력 · 셰이더 칸 · 같은 종류 둘 · Transient 자원 · 뷰 목록의 프레임 종류
 */
SW_TEST_CASE( RenderPipelineAssetTest, FrameGraphRejectsWhatTheExecutorCannotRun )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassType" );
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassInputNotResource" );
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassShader" );
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassTypeDuplicated" );
    SW_EXPECT_LOG( "RenderPipelineAsset.FrameResourceTransient" );
    SW_EXPECT_LOG( "RenderPipelineAsset.FrameResourceIsAttachment" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassUnknownTypeNot" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    using Util = FrameGraphTestUtil;
    RenderPipelineAsset asset;
    // 뷰 패스 종류는 프레임 목록에 올 수 없다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"Sky\" _type=\"Sky\"/>" ) ) );
    // 입력은 선언한 자원이어야 한다(첨부 이름 SceneColor 는 자원이 아니다).
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load(
        asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"LightGrid\" _type=\"LightGrid\"><_listInput><item>SceneColor</item></_listInput></RenderGraphPassDesc>" ) ) );
    // 셰이더는 표의 것이다 — 적으면 실행이 읽지 않는 칸이다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"MeshSkin\" _type=\"MeshSkin\" _shaderPath=\"engine/shaders/mesh/mesh_skin.hlsl\"/>" ) ) );
    // 같은 종류를 둘 — 컬링은 한 번에 모든 뷰를 돈다.
    StringBuilder<constant::buffer::kMax512> twoCulls;
    twoCulls.appendFormat( "%#<RenderGraphPassDesc _name=\"GPUCull2\" _type=\"GPUCull\"/>", Util::kCullPass );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, twoCulls.view() ) ) );
    // 자원은 Transient 일 수 없다(첨부의 몫).
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( "<RenderGraphResourceDesc _name=\"Scratch\" _type=\"Transient\"/>", "" ) ) );
    // 자원 이름이 첨부와 겹친다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( "<RenderGraphResourceDesc _name=\"SceneColor\" _type=\"External\"/>", "" ) ) );
    // 프레임 종류는 뷰 목록(_listPass)에 올 수 없다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( "_type=\"LightGrid\" _cullMode=\"None\" _bEnableDepthTest=\"false\" _bEnableDepthWrite=\"false\"" ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] `_queue` — 프레임 컴퓨트 패스는 AsyncCompute 를 받고 읽은 값이 그대로 오며, 드로우 패스(깊이 히스토리)와 뷰 패스는 받지 않는다
 */
SW_TEST_CASE( RenderPipelineAssetTest, QueueAttributeIsForFrameComputePasses )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassAsyncNotCompute" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassAsyncNotFramePass" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    using Util = FrameGraphTestUtil;
    RenderPipelineAsset asset;
    const string        asyncGrid = "<RenderGraphPassDesc _name=\"LightGrid\" _type=\"LightGrid\" _queue=\"AsyncCompute\"><_listOutput><item>CullResults</item></_listOutput></RenderGraphPassDesc>";
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, asyncGrid ) ) );
    SW_EXPECT_TRUE( asset.getDesc()._listFramePass[0]._queue == RHIQueueType::AsyncCompute );
    // 깊이 히스토리는 풀스크린 드로우다 — 컴퓨트 큐는 렌더 타깃을 모른다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"DepthHistory\" _type=\"DepthHistory\" _queue=\"AsyncCompute\"/>" ) ) );
    // 뷰 패스는 뷰마다 다시 돌아 포크 · 조인 자리가 없다.
    StringBuilder<constant::buffer::kMax256> viewAsync;
    viewAsync.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _queue=\"AsyncCompute\" %#", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( viewAsync.view() ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 프레임 패스의 접근은 규칙에서 나온다 — 버퍼 입력 = SRV, 버퍼 출력 = UAV, 텍스처(`_viewable`) 출력 = 렌더 타깃, 규칙 밖은 간접 인자 · 복사 목록
 * @details 결함이면 그래프가 버퍼를 렌더 타깃으로 알거나(레벨 콜백이 버퍼 전이를 내지 않는다) 간접 인자로 읽는 버퍼를 SRV 로 옮긴다(DX12 · Vulkan 에서 지난 인자를 읽는다).
 */
SW_TEST_CASE( RenderPipelineAssetTest, FramePassAccessesFollowTheRules )
{
    RenderPipelineAsset                      asset;
    StringBuilder<constant::buffer::kMax512> resourcesBuilder;
    resourcesBuilder.appendFormat( "%#<RenderGraphResourceDesc _name=\"DepthHistory\" _type=\"Persistent\" _viewable=\"Texture\"/>"
                                   "<RenderGraphResourceDesc _name=\"CullArgs\" _type=\"External\"/>"
                                   "<RenderGraphResourceDesc _name=\"Readback\" _type=\"External\"/>",
                                   FrameGraphTestUtil::kResources );
    const string_view resources = resourcesBuilder.view();
    const string      passes    = "<RenderGraphPassDesc _name=\"DepthHistory\" _type=\"DepthHistory\"><_listOutput><item>DepthHistory</item></_listOutput></RenderGraphPassDesc>"
                                  "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listInput><item>InstanceBuffer</item><item>DepthHistory</item></_listInput>"
                                  "<_listOutput><item>CullResults</item></_listOutput><_listIndirectArgument><item>CullArgs</item></_listIndirectArgument>"
                                  "<_listCopySource><item>HZB</item></_listCopySource><_listCopyDestination><item>Readback</item></_listCopyDestination></RenderGraphPassDesc>";
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, FrameGraphTestUtil::makeXML( resources, passes ) ) );
    SW_EXPECT_TRUE( asset.getDesc()._listResource[0]._viewable == RHIViewableType::Buffer ); // 기본은 버퍼

    const vector<RenderGraphResourceAccess> listHistory = asset.makeFramePassAccesses( asset.getDesc()._listFramePass[0] );
    SW_REQUIRE_EQUAL( size_t( 1 ), listHistory.size() );
    SW_EXPECT_TRUE( listHistory[0]._access == RenderGraphAccess::RenderTarget && listHistory[0]._viewable == RHIViewableType::Texture );

    const vector<RenderGraphResourceAccess> listCull = asset.makeFramePassAccesses( asset.getDesc()._listFramePass[1] );
    SW_REQUIRE_EQUAL( size_t( 6 ), listCull.size() );
    const auto findAccess = [&listCull]( const utf8* pName )
    {
        for ( const RenderGraphResourceAccess& access : listCull )
        {
            if ( access._resource == hashed_string( pName ) )
                return access;
        }
        return RenderGraphResourceAccess{};
    };
    SW_EXPECT_TRUE( findAccess( "InstanceBuffer" )._access == RenderGraphAccess::ShaderRead && findAccess( "InstanceBuffer" )._viewable == RHIViewableType::Buffer );
    // 컴퓨트 종류의 텍스처 입력은 RW 텍스처 읽기(UAV 읽기)다 — 에뮬 백엔드의 컴퓨트는 샘플 텍스처를 읽지 못한다.
    SW_EXPECT_TRUE( findAccess( "DepthHistory" )._access == RenderGraphAccess::UnorderedAccessRead && findAccess( "DepthHistory" )._viewable == RHIViewableType::Texture );
    SW_EXPECT_TRUE( findAccess( "CullResults" )._access == RenderGraphAccess::UnorderedAccess );
    SW_EXPECT_TRUE( findAccess( "CullArgs" )._access == RenderGraphAccess::IndirectArgs );
    SW_EXPECT_TRUE( findAccess( "HZB" )._access == RenderGraphAccess::CopySource );
    SW_EXPECT_TRUE( findAccess( "Readback" )._access == RenderGraphAccess::CopyDestination );
}

/** @brief [RenderPipelineAssetTest] 간접 인자 목록을 옛 이름으로 적은 파일도 읽는다(`PROPERTY( Alias )`) — 별칭이 빠지면 모르는 칸이라 읽기가 진다 */
SW_TEST_CASE( RenderPipelineAssetTest, IndirectArgListReadsItsOldName )
{
    RenderPipelineAsset asset;
    const string        oldName = "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listInput><item>InstanceBuffer</item></_listInput><_listOutput><item>CullResults</item></_listOutput>"
                                  "<_listIndirectArgs><item>HZB</item></_listIndirectArgs></RenderGraphPassDesc>"; // keep-old-name
    SW_REQUIRE_TRUE( RenderPipelineTestUtil::load( asset, FrameGraphTestUtil::makeXML( FrameGraphTestUtil::kResources, oldName ) ) );
    const vector<hashed_string>& listIndirectArgument = asset.getDesc()._listFramePass[0]._listIndirectArgument;
    SW_REQUIRE_EQUAL( size_t( 1 ), listIndirectArgument.size() );
    SW_EXPECT_TRUE( listIndirectArgument[0] == hashed_string( "HZB" ) );
}

/**
 * @brief [RenderPipelineAssetTest] 한 프레임 패스가 같은 이름을 두 접근으로 적으면 읽기 오류다 — 간접 인자는 버퍼이고, 규칙 밖 목록은 프레임 패스만 받는다
 * @details 결함이면 그래프가 그 패스를 버리거나(`Renderer.GraphDuplicateAccess`) 한 자원을 어느 상태로 둘지 정하지 못한다 — 로드에서 먼저 멈춘다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, FramePassRejectsTwoAccessesOfOneName )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassDuplicateAccess" );
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassIndirectArgsNotBuffer" );
    SW_EXPECT_LOG( "RenderPipelineAsset.FramePassAccessNotResource" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PassFrameAccessList" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    using Util = FrameGraphTestUtil;
    RenderPipelineAsset asset;
    // 입력과 출력에 같은 이름 — 읽고 쓰는 버퍼는 출력(UAV) 하나다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load(
        asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listInput><item>HZB</item></_listInput><_listOutput><item>HZB</item></_listOutput></RenderGraphPassDesc>" ) ) );
    // 출력과 복사 원본에 같은 이름.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listOutput><item>CullResults</item></_listOutput>"
                                                                                           "<_listCopySource><item>CullResults</item></_listCopySource></RenderGraphPassDesc>" ) ) );
    // 대소문자만 다른 이름도 같은 자원이다(이름 칸이 그래프 열쇠와 같은 `hashed_string`).
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listOutput><item>CullResults</item></_listOutput>"
                                                                                           "<_listCopySource><item>cullresults</item></_listCopySource></RenderGraphPassDesc>" ) ) );
    // 간접 인자는 버퍼다.
    StringBuilder<constant::buffer::kMax512> textureResource;
    textureResource.appendFormat( "%#<RenderGraphResourceDesc _name=\"DepthHistory\" _type=\"Persistent\" _viewable=\"Texture\"/>", Util::kResources );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load(
        asset, Util::makeXML( textureResource.view(), "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listIndirectArgument><item>DepthHistory</item></_listIndirectArgument></RenderGraphPassDesc>" ) ) );
    // 규칙 밖 목록도 선언한 자원이다.
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load(
        asset, Util::makeXML( Util::kResources, "<RenderGraphPassDesc _name=\"GPUCull\" _type=\"GPUCull\"><_listCopyDestination><item>Nowhere</item></_listCopyDestination></RenderGraphPassDesc>" ) ) );
    // 뷰 패스는 첨부만 읽고 쓴다.
    StringBuilder<constant::buffer::kMax256> viewList;
    viewList.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" %#><_listCopySource><item>SceneColor</item></_listCopySource", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( viewList.view() ) ) );
}

/** @brief [RenderPipelineAssetTest] 엔진 파이프라인은 모두 프레임 패스 한 벌(frame_compute.renderfeature.xml)을 합쳐 컬링 · 그리드 · 스킨을 선언한다 */
SW_TEST_CASE( RenderPipelineAssetTest, ShippedPipelinesDeclareFramePasses )
{
    for ( const string& id : RenderPipelineTestUtil::collectPipelineIDs( false ) )
    {
        const utf8* const   pPath = id.c_str();
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( pPath ) }, SerializeFormat::XML ), pPath );
        for ( const hashed_string type : std::initializer_list<hashed_string>{ "DepthHistory", "HZBBuild", "VFXSimulation", "VFXParticleSort", "VFXMeshInstance",
                                                                               "InstanceAnimation", "MeshMorph", "SkinPalette", "MeshSkin", "GPUCull", "LightGrid",
                                                                               "SceneVoxelize", "ProbeUpdate", "ReflectionFilter", "CanvasMarker" } )
        {
            SW_EXPECT_TRUE_MSG( asset.hasFramePass( type ), pPath );
        }
    }
}

/**
 * @brief [RenderPipelineAssetTest] 컴퓨트 구현 — 표가 가진 종류(블룸 다운샘플 · 피사계 심도)만 고를 수 있고, 셰이더는 같은 파일에 컴퓨트 define 을 더한 것이며, 없는 종류에 적으면 읽기 오류다
 */
SW_TEST_CASE( RenderPipelineAssetTest, ComputeImplementationIsATableChoice )
{
    SW_EXPECT_LOG( "RenderPipelineAsset.PassNoComputeImplementation" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineValidationFoundIssues" );
    SW_EXPECT_LOG( "RenderPipelineAsset.PipelineIssueNotLoaded" );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "BloomDownsample" ).hasComputeImplementation() );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "DepthOfField" ).hasComputeImplementation() );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "Bloom" ).hasComputeImplementation() );

    // 셰이더는 픽셀 구현과 같은 파일 · define 에 컴퓨트 define 하나를 더한다 — 쿠커와 런타임이 같은 함수를 부른다.
    RenderGraphPassDesc downsample{};
    downsample._type                        = "BloomDownsample";
    downsample._implementation              = RenderPassExecutionMode::Compute;
    const EngineDefaultAssets&      assets  = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    const RenderPassShaderSelection pixel   = RenderPassTypeInfo::selectShader( "BloomDownsample", &downsample, assets );
    const RenderPassShaderSelection compute = downsample.selectComputeShader( assets );
    SW_EXPECT_EQUAL( pixel._shaderPath, compute._shaderPath );
    SW_EXPECT_TRUE( VectorUtil::contains( compute._listDefine, string( kPassComputeImplementationDefine ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( compute._listDefine, string( "SW_PASS_BLOOM_DOWNSAMPLE=1" ) ) ); // 표 XML 의 BloomDownsample 줄 `_passDefine`
    SW_EXPECT_FALSE( VectorUtil::contains( pixel._listDefine, string( kPassComputeImplementationDefine ) ) );

    // 컴퓨트 구현이 없는 종류에 적으면 실행이 읽지 않는 칸이다.
    RenderPipelineAsset                      asset;
    StringBuilder<constant::buffer::kMax256> opaqueCompute;
    opaqueCompute.appendFormat( "_type=\"ForwardOpaque\" _depthAttachment=\"SceneDepth\" _implementation=\"Compute\" %#", RenderPipelineTestUtil::kOpaqueState );
    SW_EXPECT_FALSE( RenderPipelineTestUtil::load( asset, RenderPipelineTestUtil::makeXML( opaqueCompute.view() ) ) );
}

/**
 * @brief [RenderPipelineAssetTest] 디퍼드 조명 타일 종류 변형은 조명 패스의 셰이더 · define 에 종류 define 하나를 더한 것이고 종류마다 다르다 — 쿠커와 런타임이 같은 함수를 부른다.
 *        분류 컴퓨트는 네이티브 bindless · 간접 인자 능력에서만 PSO 가 있다(에뮬은 풀스크린 조명).
 */
SW_TEST_CASE( RenderPipelineAssetTest, DeferredTileVariantsAddTheClassDefine )
{
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ) }, SerializeFormat::XML ) );
    const RenderGraphPassDesc* pLighting = VectorUtil::findIf( deferred.getDesc()._listPass, []( const RenderGraphPassDesc& pass )
    { return pass._type == "Lighting"; } );
    SW_REQUIRE_NOT_NULL( pLighting );
    const EngineDefaultAssets&      assets   = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    const RenderPassShaderSelection lighting = RenderPassTypeInfo::selectShader( "Lighting", pLighting, assets );
    const RenderPassShaderSelection complex  = pLighting->selectDeferredTileShader( SW_DEFERRED_TILE_CLASS_COMPLEX, assets );
    const RenderPassShaderSelection simple   = pLighting->selectDeferredTileShader( SW_DEFERRED_TILE_CLASS_SIMPLE, assets );
    SW_EXPECT_EQUAL( lighting._shaderPath, simple._shaderPath );
    SW_EXPECT_EQUAL( lighting._listDefine.size() + 1, simple._listDefine.size() );
    SW_EXPECT_TRUE( VectorUtil::contains( simple._listDefine, string( "SW_DEFERRED_TILE_CLASS=1" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( complex._listDefine, string( "SW_DEFERRED_TILE_CLASS=0" ) ) );
    const RenderPassTypeInfo& classify = RenderPassTypeInfo::find( "DeferredTileClassify" );
    SW_EXPECT_TRUE( classify.isComputePass() && classify.needsGPUCulling() );
}

/**
 * @brief [RenderPipelineAssetTest] 디퍼드의 SSAO 는 조명 패스 앞에서 돌고 조명 패스만 AO 를 읽는다
 * @details AO 를 후처리(블룸)에서 최종 색 전체에 곱하면 직접광 · 자체 발광 · 반투명까지 어두워진다. 언리얼 · 유니티처럼 앰비언트 · 프로브 빛에만 든다(deferred_lighting.hlsl).
 *          블룸의 입력 계약에는 AO 가 없어 후처리에 AOColor 를 선언한 XML 은 로드가 거절한다. 톤맵하는 패스만 예외다. 보기 모드 Ambient Occlusion 이 AO 를
 *          출력 대신 보일 때만 읽고(post_grade.hlsli CameraGrade::applyScreenBuffer) 색에 곱하지 않는다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, AmbientOcclusionFeedsLightingOnly )
{
    RenderPipelineAsset deferred;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ) }, SerializeFormat::XML ) );
    const vector<RenderGraphPassDesc>& listPass     = deferred.getDesc()._listPass;
    size_t                             ssaoIndex    = listPass.size();
    size_t                             lightIndex   = listPass.size();
    bool                               bLightReadAO = false;
    for ( size_t passIndex = 0; passIndex < listPass.size(); ++passIndex )
    {
        const RenderGraphPassDesc& pass = listPass[passIndex];
        if ( pass._type == "SSAO" )
            ssaoIndex = passIndex;
        const bool bReadsAO = ContainerUtil::containsIf( pass._listResolvedInput, []( const RenderGraphPassDesc::ResolvedAttachment& input )
        { return input._attachment == hashed_string( "AOColor" ); } );
        if ( pass._type == "Lighting" )
        {
            lightIndex   = passIndex;
            bLightReadAO = bReadsAO;
            continue;
        }
        if ( pass.usesTonemap() )
            continue;                                        // 보기 모드의 화면 버퍼 보기만 읽는다
        SW_EXPECT_FALSE_MSG( bReadsAO, pass._name.c_str() ); // 조명 밖에서는 AO 를 읽지 않는다
    }
    SW_REQUIRE_TRUE( ssaoIndex < listPass.size() && lightIndex < listPass.size() );
    SW_EXPECT_TRUE( ssaoIndex < lightIndex );
    SW_EXPECT_TRUE( bLightReadAO );
}

/**
 * @brief [RenderPipelineAssetTest] 화면 버퍼 보기 모드는 그 버퍼를 합성하는 패스 · 입력이 있는 파이프라인에서만 고를 수 있다(보기 모드 표의 `_requiredPass` 와 화면 버퍼의 입력 역할)
 * @details 2D · 툰의 Present 는 톤맵 없이 표시 부호화만 해서 노출 False Color 를 보일 수 없고, 가림 입력이 없어 AO 보기는 흰색뿐이다. 그런 모드는 에디터 콤보가 끈다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, ScreenBufferViewModesNeedTheirPassAndInput )
{
    struct Expectation
    {
        const utf8* _pPath;
        bool        _bAmbientOcclusion;
        bool        _bVelocity;
        bool        _bPreTonemap;
        bool        _bExposure;
    };
    const Expectation arrExpectation[] = {
        {   "engine/pipelines/deferred/deferred_pipeline.xml",  true,  true, true,  true},
        {     "engine/pipelines/forward/forward_pipeline.xml", false,  true, true,  true},
        {  "engine/pipelines/forward/forward_2d_pipeline.xml", false, false, true, false},
        {"engine/pipelines/forward/forward_toon_pipeline.xml", false,  true, true, false},
    };
    for ( const Expectation& expectation : arrExpectation )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( expectation._pPath ) }, SerializeFormat::XML ), expectation._pPath );
        SW_EXPECT_TRUE_MSG( asset.supportsViewMode( RenderViewMode::Lit ), expectation._pPath );
        SW_EXPECT_TRUE_MSG( asset.supportsViewMode( RenderViewMode::Wireframe ), expectation._pPath ); // 장치 능력은 렌더러가 따로 본다
        SW_EXPECT_TRUE_MSG( asset.supportsViewMode( RenderViewMode::AmbientOcclusion ) == expectation._bAmbientOcclusion, expectation._pPath );
        SW_EXPECT_TRUE_MSG( asset.supportsViewMode( RenderViewMode::Velocity ) == expectation._bVelocity, expectation._pPath );
        SW_EXPECT_TRUE_MSG( asset.supportsViewMode( RenderViewMode::PreTonemapHDRColor ) == expectation._bPreTonemap, expectation._pPath );
        SW_EXPECT_TRUE_MSG( asset.supportsViewMode( RenderViewMode::ExposureFalseColor ) == expectation._bExposure, expectation._pPath );
    }
}

/**
 * @brief [RenderPipelineAssetTest] 같은 경로를 다시 읽은 판은 다른 파이프라인이다
 * @details 렌더러(`FrameRenderer::selectPipeline`)와 화면 밖 렌더러 표(`OffscreenSceneRenderers`)가 이 판정으로 다시 지을지 정한다. 경로만 보면 핫 리로드한 XML 을 버린다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, ReloadedPipelineIsNotSameRequest )
{
    RenderPipelineRequest current{};
    current._path                  = "engine/pipelines/deferred/deferred_pipeline.xml";
    current._asset                 = make_shared<const RenderPipelineAsset>();
    RenderPipelineRequest reloaded = current;
    SW_EXPECT_TRUE( reloaded.isSameAs( current ) );

    reloaded._asset = make_shared<const RenderPipelineAsset>(); // 같은 경로, 새 판
    SW_EXPECT_FALSE( reloaded.isSameAs( current ) );

    RenderPipelineRequest otherPath = current;
    otherPath._path                 = "engine/pipelines/forward/forward_pipeline.xml";
    SW_EXPECT_FALSE( otherPath.isSameAs( current ) );
}

/**
 * @brief [RenderPipelineAssetTest] 서지 못한 렌더러도 받은 판을 든다 — 화면 밖 렌더러 표가 그 판으로 실패한 항목을 찾아 프레임마다 다시 짓지 않는다
 * @details `OffscreenSceneRenderers::getOrCreate` 는 렌더러가 든 판(`FrameRenderer::getPipeline`)으로 항목을 찾는다. 실패한 렌더러의 판이 비면 같은 (씬, 판)을 못 찾아 새로 짓고 오류를 또 남겼다.
 */
SW_TEST_CASE( RenderPipelineAssetTest, FailedRendererKeepsRequestedPipeline )
{
    SW_EXPECT_LOG( "FrameRenderer.Initialize" );
    RenderPipelineRequest request{};
    request._path  = "engine/pipelines/deferred/deferred_pipeline.xml";
    request._asset = make_shared<const RenderPipelineAsset>();
    FrameRenderer renderer;
    SW_EXPECT_FALSE( renderer.initialize( nullptr, nullptr, RenderFrameSettings{}, request, OcclusionCullingSettings{} ) ); // 장치가 없다
    SW_EXPECT_TRUE( FrameRendererTestAccess::getStatus( renderer ) == FrameRendererStatus::Failed );
    SW_EXPECT_TRUE( renderer.getPipeline().isSameAs( request ) );
}

/** @brief [RenderPipelineAssetTest] 풀스크린 패스의 이름 칸과 셰이더 PassCB 덧붙인 칸이 같은 이름 집합이면 통과한다(차례는 보지 않는다). */
SW_TEST_CASE( RenderPipelineAssetTest, NamedPassCBParamsMatchTheShader )
{
    SW_EXPECT_TRUE( makeNamedFullscreenPass().validateNamedPassCBParams( makePassCbMembers( { "g_Strength", "g_SceneColorIndex" } ) ) );
}

/** @brief [RenderPipelineAssetTest] 패스가 채우는데 셰이더에 없는 이름은 알린다(값이 버려진다). 변이: 첫 고리를 빼면 통과한다. */
SW_TEST_CASE( RenderPipelineAssetTest, NamedPassCBParamMissingInTheShaderIsReported )
{
    SW_EXPECT_LOG( "RenderGraphPassDesc.NamedPassCBParamUndeclared" );
    SW_EXPECT_FALSE( makeNamedFullscreenPass().validateNamedPassCBParams( makePassCbMembers( { "g_SceneColorIndex" } ) ) );
}

/** @brief [RenderPipelineAssetTest] 셰이더가 덧붙였는데 패스가 채우지 않는 칸은 알린다(늘 0 이다). 표지 앞 엔진 칸은 보지 않는다. 변이: 둘째 고리를 빼면 통과한다. */
SW_TEST_CASE( RenderPipelineAssetTest, NamedPassCBParamTheShaderReadsButNobodyFillsIsReported )
{
    SW_EXPECT_LOG( "RenderGraphPassDesc.NamedPassCBParamUnfilled" );
    SW_EXPECT_FALSE( makeNamedFullscreenPass().validateNamedPassCBParams( makePassCbMembers( { "g_SceneColorIndex", "g_Strength", "g_Radius" } ) ) );
}

SW_TEST_FILE_END()
