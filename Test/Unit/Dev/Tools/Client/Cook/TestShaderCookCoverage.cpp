// ShaderCookCoverageTest — 엔진 기본 에셋의 셰이더 칸은 모두 쿠킹 요청에 든다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Client/Cook/ShaderCookRequestCollector.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfoTestAccess.h"

SW_TEST_FILE_BEGIN( TestShaderCookCoverage )

using namespace sw;

namespace
{
    /** @brief 출처 묶음 @p pOrigin 에 머티리얼 에셋이 있으면 true 입니다(머티리얼이 낸 요청). */
    bool isMaterialOrigin( const ShaderCookRequest::OriginAssets& pOrigin )
    {
        for ( const string& assetID : *pOrigin )
        {
            if ( StringUtil::endsWith( assetID, ".material" ) )
                return true;
        }
        return false;
    }
} // namespace

/**
 * @brief [ShaderCookCoverageTest] 엔진 도메인의 쿠킹 요청을 한 번 모아 여섯 가지를 본다. 열거가 케이스 시간의 거의 전부라 케이스를 나누면 같은 열거를 두 번 한다.
 * @details 1) 파이프라인 XML 이 낸 요청은 그 파이프라인의 에셋 id(콘텐츠 루트 기준)를 출처로, 패스 종류 표의 요청은 빈 출처(늘 필요)를 든다.
 *             팩 쿠커는 출처가 닿은 요청만 "버리면 안 되는" 바이너리로 본다(`PackCooker::isRequestedByReachedOrigin`) — 개발용 GI 파이프라인의 GTAO 는 출처가 닿지 않으면 버려도 된다.
 *          2) `EngineDefaultAssets` 의 `_shader*` 칸(DataPath)이 가리키는 셰이더는 모두 쿠킹 요청에 있다. 빠지면 개발 빌드(런타임 컴파일)는 지나가고 Shipping 만
 *             "Precompiled shader binary not found" 로 진다. 기본 VS · PS 원본은 enginedefaultassets.xml 의 참조를 쿠킹 목록(6 단계)이 모으고, define · 컴퓨트 진입점이 붙는
 *             원본만 손 목록에 있다. 칸을 리플렉션으로 훑어 두 길 어디서든 빠짐을 여기서 잡는다.
 *          3) 그림자 · 깊이 프리패스의 표 단계는 컬러 출력이 없어 PS 가 없고, 픽셀에서 버리는 변형만 PS 를 붙인다(`RenderPassTypeInfo::hasMaterialDepthPixelStage` ·
 *             `needsFadeDitherPixelStage`, 런타임 `MaterialPSOVariantManager` 와 같은 판정). 그 PS 요청이 빠지면 Shipping 에서 PSO 를 못 만들어 배치가 사라진다.
 *             변이: 쿠커의 `bHasPixelStage` 계산에서 `needsFadeDitherPixelStage` 를 빼면 3) 이 진다.
 *             (그림자를 끈 머티리얼을 그림자 패스가 빼는지는 표의 거르기가 답한다 — `RenderPassTypeInfoTest.MaterialTagsNeverReachTheShader`. 표지는 요청의 define 에 없어 여기서는 보이지 않는다.)
 *          4) 메시 패스의 머티리얼 변형은 그 패스의 배치 목록에 가는 머티리얼의 것만 있다(`RenderPassTypeInfo::shouldDrawBatchListOf`). 반투명 머티리얼의 G버퍼 · 그림자 변형처럼
 *             런타임이 만들지 않는 곱을 구우면 요청 · 컴파일 · 팩만 늘어난다. 변이: 쿠커의 곱에서 그 판정을 빼면 진다.
 *          5) 품질 define(`MATERIAL_QUALITY`)은 품질을 읽는다고 적은 머티리얼(`kMaterialQualitySwitchDefine`)의 요청에만 있고, 그 머티리얼은 Low 부터 에셋 품질까지 굽는다.
 *             변이: `Material::computeShaderDefines` 가 품질 define 을 늘 얹으면 진다.
 *          6) 패스 자신의 셰이더(shadow_depth.hlsl · highlight_outline.hlsl)로 그리는 요청은 머티리얼 define 을 들지 않는다(`RenderPassTypeInfo::mergeMaterialDefines` — 깊이 패스의 등장 디더만).
 *             얹으면 같은 바이트코드를 머티리얼 변형마다 다른 해시로 굽는다. 변이: `mergeMaterialDefines` 가 머티리얼 define 을 늘 모두 얹으면 진다.
 *          7) 어느 요청도 머티리얼 표지(`MATERIAL_TAG_…` — `MaterialPermutation::isMaterialTag`)를 들지 않는다. 표지는 패스 거르기만 읽어 글을 바꾸지 않는다.
 *             변이: 쿠커의 머티리얼 요청(`appendMaterialVariants`)이나 `mergeMaterialDefines` · `Material::getShaderLayoutDefines` 가 표지를 얹으면 진다.
 *          8) 뷰 패스 종류(그림자 · G버퍼 · 깊이 프리패스 · 외곽선 · 왜곡)의 머티리얼 변형은 그 종류를 선언한 파이프라인이 출처다. 표의 줄과 곱한 변형(머티리얼만 든 출처)은
 *             런타임이 만들지 않고(`RenderPassTypeInfo::hasEngineGraphicsSlot`) 팩에서 버릴 수도 없다. 변이: 표 단계가 모든 메시 패스 종류를 곱하면 진다.
 */
// 엔진 파이프라인 열둘을 모두 읽어 ASan 에서 25 초 안팎이다 — 기본 30 초는 기계가 바쁘면 넘는다.
SW_TEST_CASE( ShaderCookCoverageTest, EngineRequestsCarryOriginsAndCoverEveryShaderField, ._pTags = "slow", ._timeout = Duration::fromSeconds( 120 ) )
{
    const unique_ptr<EngineDefaultAssets> pAssets = EngineDefaultAssets::load();
    SW_REQUIRE_NOT_NULL( pAssets.get() );
    vector<ShaderCookRequest> listRequest;
    // 엔진 도메인만 훑는다(파이프라인 XML 의 전체 화면 패스 기본 셰이더까지 — 전체 콘텐츠의 머티리얼은 느리다)
    const AbsolutePath engineRoot = AssetPaths::joinContentPath( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath(), "engine" );
    SW_REQUIRE_TRUE( ShaderCookRequestCollector::collectAllRequests( engineRoot, listRequest ) );

    bool                 bGTAOFromPipeline     = false;
    bool                 bTableRequest         = false;
    uint32               weightedRequestCount  = 0;
    bool                 bLayerBakeFromReferrer = false; // 손 목록에 없는 원본은 글 에셋의 참조(6 단계)가 모으고, 참조한 에셋이 출처다
    bool                 bParticleHistory       = false; // 입자의 속도 · 반응 마스크 변형(손 목록) — 빠지면 Shipping 의 TAA 파이프라인이 입자를 못 그린다
    const vector<string> listGIPipeline{ "engine/pipelines/deferred/deferred_pipeline_gi.xml" };
    const vector<string> listDefaultAsset{ "engine/definitions/catalogs/engine.defaultassets.xml" };
    const auto           hasOrigin = []( const ShaderCookRequest& request, const vector<string>& listAsset )
    { return ContainerUtil::containsIf( request._listOrigin, [&listAsset]( const ShaderCookRequest::OriginAssets& pOrigin )
      { return *pOrigin == listAsset; } ); };
    for ( const ShaderCookRequest& request : listRequest )
    {
        SW_EXPECT_FALSE( request._listOrigin.empty() );
        // 7) 표지는 컴파일 요청에 없다.
        for ( const string& define : request._listPermutation )
        {
            fixed_string<constant::buffer::kMax512> message;
            formatstring( message, "%# [%#] is cooked with the material tag %# - tags split no shader variant", request._shaderPath, request._entryPoint, define );
            SW_EXPECT_FALSE_MSG( MaterialPermutation::isMaterialTag( define ), message );
        }
        if ( request._shaderPath == "engine/shaders/lighting/gtao.hlsl" )
            bGTAOFromPipeline = bGTAOFromPipeline || hasOrigin( request, listGIPipeline );
        if ( request._shaderPath == "engine/shaders/post/layer_bake.hlsl" )
            bLayerBakeFromReferrer = bLayerBakeFromReferrer || hasOrigin( request, listDefaultAsset );
        if ( request._shaderPath == "engine/shaders/surface/particle.hlsl" )
            bParticleHistory = bParticleHistory || VectorUtil::contains( request._listPermutation, string( kPassReactiveDefine ) );
        bTableRequest = bTableRequest || hasOrigin( request, {} );
        // 가중 누적의 무게 값은 패스 XML 에만 있다 - 값 없이 구우면 컴파일이 실패한다.
        if ( VectorUtil::contains( request._listPermutation, RenderPassTypeInfoTestAccess::getPassDefine( RenderPassTypeInfo::find( "WeightedTransparent" ) ) ) )
        {
            ++weightedRequestCount;
            SW_EXPECT_TRUE( ContainerUtil::containsIf( request._listPermutation, []( const string& define )
                                                       { return string_view( define ).substr( 0, 26 ) == "SW_TRANSPARENT_WEIGHT_MAX="; } ) );
        }
    }
    SW_EXPECT_TRUE( weightedRequestCount > 0u );
    SW_EXPECT_TRUE( bGTAOFromPipeline );
    SW_EXPECT_TRUE( bTableRequest );
    SW_EXPECT_TRUE( bLayerBakeFromReferrer );
    SW_EXPECT_TRUE( bParticleHistory );

    // 3) 그림자 · 깊이 프리패스 변형의 VS 마다, 픽셀에서 버리는 변형(알파 컷오프 · 등장 디더)이면 같은 셰이더 · 퍼뮤테이션의 PS 요청이 짝으로 있다.
    for ( const hashed_string depthType : std::initializer_list<hashed_string>{ "Shadow", "DepthPrepass" } )
    {
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( depthType );
        SW_REQUIRE_TRUE( RenderPassTypeInfoTestAccess::getPassDefine( info ).empty() == false );
        const string& passDefine          = RenderPassTypeInfoTestAccess::getPassDefine( info );
        uint32        discardVariantCount = 0;
        for ( const ShaderCookRequest& request : listRequest )
        {
            if ( request._stage != ShaderStage::Vertex || VectorUtil::contains( request._listPermutation, passDefine ) == false )
                continue;
            const vector<string>& listDefine  = request._listPermutation;
            const bool            bNeedsPixel = info.usesMaterialShaderForDepth( &listDefine ) ? info.hasMaterialDepthPixelStage( &listDefine )
                                                                                               : info.needsFadeDitherPixelStage( &listDefine );
            if ( bNeedsPixel == false )
                continue;
            ++discardVariantCount;
            const bool                              bHasPixel = ContainerUtil::containsIf( listRequest, [&request]( const ShaderCookRequest& other )
                                         { return other._stage == ShaderStage::Pixel && other._permutationHash == request._permutationHash && other._shaderPath == request._shaderPath; } );
            fixed_string<constant::buffer::kMax512> message;
            formatstring( message, "%# depth variant of %# has no pixel shader request", passDefine, request._shaderPath );
            SW_EXPECT_TRUE_MSG( bHasPixel, message );
        }
        SW_EXPECT_TRUE( discardVariantCount > 0u ); // 불투명 머티리얼마다 등장 디더 변형을 굽는다(4 단계)
    }

    // 4) 패스 define 으로 종류를 아는 메시 패스(G버퍼 · 그림자 · 깊이 프리패스 · 외곽선 · 가중 누적 · 왜곡)의 머티리얼 변형은 배치 목록이 맞는 것뿐이다.
    struct MeshPassDefine
    {
        const RenderPassTypeInfo* _pInfo{ nullptr };
        string                    _define;
    };
    vector<MeshPassDefine> listMeshPassDefine;
    vector<string>         listPassShader; // 6) 머티리얼 셰이더를 쓰지 않는 메시 패스의 기본 셰이더(shadow_depth · highlight_outline)
    for ( const RenderPassTypeInfo& info : RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType )
    {
        if ( info.shouldDrawSceneMeshes() && RenderPassTypeInfoTestAccess::getPassDefine( info ).empty() == false )
            listMeshPassDefine.push_back( MeshPassDefine{ &info, RenderPassTypeInfoTestAccess::getPassDefine( info ) } );
        const bool bPassShader = info.shouldDrawSceneMeshes() && info.usesMaterialShader() == false && info.hasDefaultShader();
        if ( bPassShader )
            VectorUtil::addUnique( listPassShader, PathUtil::normalizeSeparators( info.findDefaultShader( *pAssets )->get() ) );
    }
    const string translucentDefine{ kMaterialTranslucentDefine };
    const string passTextureCountDefine = MaterialPermutation::makeTextureCountDefine( 0 ); // 머티리얼 없는 배치의 칸 수(`RenderPassTypeInfo::selectShader`)
    uint32       opaqueListVariantCount  = 0;
    uint32       translucentRequestCount = 0;
    uint32       arrQualityRequestCount[3]{}; // Low · Medium · High
    uint32       passShaderRequestCount  = 0;
    uint32       passShaderDitherCount   = 0;
    uint32       passOnlyVariantCount    = 0;
    for ( const ShaderCookRequest& request : listRequest )
    {
        // 6) 패스 셰이더의 요청은 머티리얼 변형마다 갈리지 않는다 — 머티리얼에서 받는 것은 깊이 패스의 등장 디더뿐이고 칸 수는 패스의 0 이다.
        if ( VectorUtil::contains( listPassShader, request._shaderPath ) )
        {
            ++passShaderRequestCount;
            passShaderDitherCount += VectorUtil::contains( request._listPermutation, kAppearanceDitherDefine ) ? 1u : 0u;
            for ( const string& define : request._listPermutation )
            {
                const bool bMaterialDefine = StringUtil::startsWith( define, "MATERIAL_" ) && define != passTextureCountDefine;
                fixed_string<constant::buffer::kMax512> message;
                formatstring( message, "%# is cooked with the material define %# although the pass shader holds no material code", request._shaderPath, define );
                SW_EXPECT_FALSE_MSG( bMaterialDefine, message );
            }
        }
        if ( ContainerUtil::containsIf( request._listOrigin, isMaterialOrigin ) == false )
            continue;
        translucentRequestCount += VectorUtil::contains( request._listPermutation, translucentDefine ) ? 1u : 0u;
        // 5) 품질 define 은 품질을 읽는다고 적은 머티리얼의 요청에만 있다.
        const bool bQualitySwitch = MaterialPermutation::hasDefineName( request._listPermutation, kMaterialQualitySwitchDefine );
        SW_EXPECT_TRUE_MSG( bQualitySwitch || MaterialPermutation::hasDefineName( request._listPermutation, "MATERIAL_QUALITY" ) == false, request._shaderPath.c_str() );
        for ( uint32 quality = 0; quality < 3u; ++quality )
        {
            fixed_string<constant::buffer::kMax64> define;
            formatstring( define, "MATERIAL_QUALITY=%#", quality );
            arrQualityRequestCount[quality] += VectorUtil::contains( request._listPermutation, define.toString() ) ? 1u : 0u;
        }
        for ( const MeshPassDefine& meshPass : listMeshPassDefine )
        {
            if ( VectorUtil::contains( request._listPermutation, meshPass._define ) == false )
                continue;
            opaqueListVariantCount += meshPass._pInfo->usesTransparentBatch() ? 0u : 1u;
            fixed_string<constant::buffer::kMax512> message;
            formatstring( message, "%# is cooked for the pass define %# although that pass never draws this material's batch list", request._shaderPath, meshPass._define );
            SW_EXPECT_TRUE_MSG( meshPass._pInfo->shouldDrawBatchListOf( &request._listPermutation ), message );
            // 8) 엔진 슬롯이 없는 종류의 변형은 출처 묶음마다 그 패스를 선언한 파이프라인이 있다.
            if ( meshPass._pInfo->hasEngineGraphicsSlot( true ) )
                continue;
            ++passOnlyVariantCount;
            for ( const ShaderCookRequest::OriginAssets& pOrigin : request._listOrigin )
            {
                const bool bFromPipeline = ContainerUtil::containsIf( *pOrigin, []( const string& assetID ) { return StringUtil::endsWith( assetID, ".xml" ); } );
                formatstring( message, "%# with the pass define %# is cooked without a pipeline origin - no pipeline pass draws it", request._shaderPath, meshPass._define );
                SW_EXPECT_TRUE_MSG( bFromPipeline, message );
            }
        }
    }
    SW_EXPECT_TRUE( opaqueListVariantCount > 0u );
    SW_EXPECT_TRUE( translucentRequestCount > 0u ); // 엔진 라이브러리의 유리 · 반투명 갈래 — 없으면 위 단언이 불투명만 본 채 지나간다
    SW_EXPECT_TRUE( passShaderRequestCount > 0u );
    SW_EXPECT_TRUE( passShaderDitherCount > 0u ); // 깊이 패스의 등장 디더 변형은 남는다(3 의 픽셀 스테이지 짝)
    SW_EXPECT_TRUE( passOnlyVariantCount > 0u );  // 디퍼드 파이프라인의 G버퍼 변형 — 없으면 8) 이 아무것도 보지 않았다
    // 품질을 읽는 엔진 머티리얼(물 · 텍스처 PBR, 에셋 품질 High)은 Low 부터 에셋 품질까지 단계마다 굽는다.
    SW_EXPECT_TRUE( arrQualityRequestCount[2] > 0u );
    SW_EXPECT_TRUE( arrQualityRequestCount[0] >= arrQualityRequestCount[1] && arrQualityRequestCount[1] >= arrQualityRequestCount[2] );

    uint32 shaderFieldCount = 0;
    for ( const PropertyInfo& property : EngineDefaultAssets::StaticType()->getProperties() )
    {
        const string_view name = property._name.view();
        if ( property._typeName != hashed_string( "DataPath" ) || name.substr( 0, 7 ) != "_shader" )
            continue;
        ++shaderFieldCount;
        const DataPath* pPath = property.getValuePointer<DataPath>( static_cast<const void*>( pAssets.get() ) );
        SW_REQUIRE_NOT_NULL( pPath );
        const string normPath = PathUtil::normalizeSeparators( pPath->get() );
        bool         bCooked  = false;
        for ( const ShaderCookRequest& request : listRequest )
        {
            bCooked = bCooked || request._shaderPath == normPath;
        }
        fixed_string<constant::buffer::kMax512> message;
        formatstring( message, "%# (%#) is not in the shader cook requests", name, normPath );
        SW_EXPECT_TRUE_MSG( bCooked, message );
    }
    SW_EXPECT_TRUE( shaderFieldCount > 10u );
}

/**
 * @brief [ShaderCookCoverageTest] 변위 머티리얼(`MATERIAL_DISPLACEMENT`)의 테셀레이션 그리기 요청은 VS 까지 머티리얼 테셀레이션이 없는 형식(GL · WebGPU)에 굽지 않는다.
 * @details 런타임은 그 백엔드에서 변위 배치의 PSO 를 만들지 않는다(`FramePSOManager.DisplacementUnsupported`). 변위 VS 는 SV_Position 을 내지 않아 tint 가 거절한다.
 *          쿠커(`findBinarySlot`)는 요청의 칸을 `ShaderCookRequest::canCreatePipeline` 으로 백엔드 능력 표와 대조한다 — 여기서 같은 판정을 본다.
 */
SW_TEST_CASE( ShaderCookCoverageTest, DisplacementRequestsSkipFormatsWithoutMaterialTessellation )
{
    vector<ShaderCookRequest> listRequest;
    const AbsolutePath        displacementRoot = AssetPaths::joinContentPath( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath(), "dev/game/materials/displacement" );
    SW_REQUIRE_TRUE( ShaderCookRequestCollector::collectAllRequests( displacementRoot, listRequest ) );
    uint32         tessellatedVertexCount = 0;
    vector<string> listTessellatedShader;
    for ( const ShaderCookRequest& request : listRequest )
    {
        // 레이아웃 리플렉션 변형(파이프라인 스테이지 없음)의 VS 도 뺀다 — 그 VS 도 Tint 가 옮기지 못한다.
        const bool bLayoutVertex = request._stage == ShaderStage::Vertex && request._pipelineStages == ShaderStageFlag::None;
        if ( bLayoutVertex && MaterialPermutation::hasDefineName( request._listPermutation, kMaterialDisplacementDefine ) )
            SW_EXPECT_TRUE( request._bMaterialTessellation != SW_FALSE );
        if ( request._bMaterialTessellation == SW_FALSE )
            continue;
        SW_EXPECT_TRUE( MaterialPermutation::hasDefineName( request._listPermutation, kMaterialDisplacementDefine ) );
        SW_EXPECT_TRUE( request.canCreatePipeline( RHIBackend::DirectX12 ) );
        SW_EXPECT_FALSE( request.canCreatePipeline( RHIBackend::OpenGL ) );
        SW_EXPECT_FALSE( request.canCreatePipeline( RHIBackend::WebGPU ) );
        if ( request._stage == ShaderStage::Vertex )
            ++tessellatedVertexCount;
        VectorUtil::addUnique( listTessellatedShader, request._shaderPath );
    }
    SW_EXPECT_TRUE( tessellatedVertexCount > 0u );
    // 같은 머티리얼 셰이더의 변위 VS 는 리플렉션용 레이아웃 변형까지 모두 표시를 든다.
    for ( const ShaderCookRequest& request : listRequest )
    {
        const bool bDisplacementVertex = request._stage == ShaderStage::Vertex && MaterialPermutation::hasDefineName( request._listPermutation, kMaterialDisplacementDefine );
        if ( bDisplacementVertex && VectorUtil::contains( listTessellatedShader, request._shaderPath ) )
            SW_EXPECT_TRUE( request._bMaterialTessellation != SW_FALSE );
    }
}

/**
 * @brief [ShaderCookCoverageTest] 머티리얼이 출처인 요청은 모두 텍스처 칸 수(`MATERIAL_TEXTURE_COUNT`)를 든다. 레이아웃 리플렉션 변형도 같다.
 * @details 칸 수가 없는 머티리얼 셰이더는 웹에서 material_shader.hlsli 의 #error 로 진다(`--cook-shaders -wgpu` 가 24 개 셰이더에서 멈췄다).
 *          레이아웃 변형은 런타임 리플렉션(`Material::reflectMaterialSchema`)과 같은 목록(`Material::getShaderLayoutDefines`)이어야 Shipping 이 매니페스트를 찾는다.
 *          변위 머티리얼의 레이아웃 VS 는 그리기 변형처럼 테셀레이션 요청이다 — 아니면 SV_Position 없는 VS 를 웹에 구워 tint 가 거절한다.
 *          변이: 쿠커의 레이아웃 변형을 빈 목록으로 되돌리면 칸 수 · 레이아웃 단언이 함께 지고, VS 요청에서 PSO 모양을 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( ShaderCookCoverageTest, MaterialRequestsCarryTextureCount )
{
    vector<ShaderCookRequest> listRequest;
    const AbsolutePath        displacementRoot = AssetPaths::joinContentPath( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath(), "dev/game/materials/displacement" );
    SW_REQUIRE_TRUE( ShaderCookRequestCollector::collectAllRequests( displacementRoot, listRequest ) );
    uint32 materialRequestCount = 0;
    for ( const ShaderCookRequest& request : listRequest )
    {
        if ( ContainerUtil::containsIf( request._listOrigin, isMaterialOrigin ) == false )
            continue;
        ++materialRequestCount;
        fixed_string<constant::buffer::kMax512> message;
        formatstring( message, "%# [%#] is requested for a material without %#", request._shaderPath, request._entryPoint, kMaterialTextureCountDefine );
        SW_EXPECT_TRUE_MSG( MaterialPermutation::hasDefineName( request._listPermutation, kMaterialTextureCountDefine ), message );
    }
    SW_EXPECT_TRUE( materialRequestCount > 0u );

    vector<AbsolutePath> listMaterialFile;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( displacementRoot, ".material", listMaterialFile, ScanDepth::Recursive ) );
    SW_REQUIRE_TRUE( listMaterialFile.empty() == false );
    uint32 displacementLayoutCount = 0;
    for ( const AbsolutePath& materialFile : listMaterialFile )
    {
        const shared_ptr<Material> material = Material::create();
        SW_REQUIRE_TRUE_MSG( material->loadFromFile( materialFile ), materialFile.str().c_str() );
        if ( material->getShaderPath().empty() )
            continue;
        const vector<string> listLayoutDefine = material->getShaderLayoutDefines();
        const bool           bLayoutCooked    = ContainerUtil::containsIf( listRequest, [&material, &listLayoutDefine]( const ShaderCookRequest& request )
                                                               { return request._shaderPath == material->getShaderPath() && request._stage == ShaderStage::Pixel && request._listPermutation == listLayoutDefine; } );
        SW_EXPECT_TRUE_MSG( bLayoutCooked, materialFile.str().c_str() );
        if ( MaterialPermutation::hasDefineName( listLayoutDefine, kMaterialDisplacementDefine ) == false )
            continue;
        ++displacementLayoutCount;
        const bool bVertexTessellated = ContainerUtil::containsIf( listRequest, [&material, &listLayoutDefine]( const ShaderCookRequest& request )
                                                                   { return request._shaderPath == material->getShaderPath() && request._stage == ShaderStage::Vertex && request._listPermutation == listLayoutDefine && request._bMaterialTessellation == SW_TRUE; } );
        SW_EXPECT_TRUE_MSG( bVertexTessellated, materialFile.str().c_str() );
    }
    SW_EXPECT_TRUE( displacementLayoutCount > 0u );
}

/**
 * @brief [ShaderCookCoverageTest] 개발 실행의 요청은 배포와 같은 열거에서 축만 다르다 — 메시지 변형 · 코드만 아는 셰이더 · 보기 모드가 더 있고, 보기 모드는 엔진 기본 머티리얼이 아니면 곱하지 않는다.
 * @details 실행은 캐시 미스를 컴파일하지 않으므로 이 목록에 없는 변형은 시나리오가 진다(`ShaderCacheSubsystem.ShaderNotBaked`). 캐시를 비운 첫 실행이 메시지 변형 · 편집기 UI · RHI 계약 검사에서 졌다.
 *          배포 요청에는 보기 모드가 없다(쿠킹본 실행은 셰이더를 바꾸는 보기 모드를 받지 않는다 — `FrameRenderer::supportsViewMode`).
 *          변이: 메시지 패스를 더하지 않으면 머티리얼 메시지 단언이, 코드 전용 단계를 빼면 imgui 단언이, 패스의 보기 모드를 끄지 않으면 보기 모드 단언(배포 둘 · 개발의 머티리얼)이 진다.
 */
SW_TEST_CASE( ShaderCookCoverageTest, DevelopmentRequestsAddWhatOnlyDevelopmentRuns )
{
    // 메시 패스를 선언한 파이프라인과, 기본 셰이더(`forward_lit`)를 쓰지만 기본 머티리얼은 아닌 머티리얼이 함께 든 작은 도메인이다(메시 패스는 파이프라인 XML 에서만 온다).
    const AbsolutePath developmentRoot = AssetPaths::joinContentPath( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath(), "dev/engine" );
    struct UseCount
    {
        uint32 _messageMaterial{ 0 };  ///< 머티리얼이 출처인 메시지 변형
        uint32 _viewModeMaterial{ 0 }; ///< 머티리얼이 출처인 보기 모드 변형
        uint32 _viewModeEngine{ 0 };   ///< 머티리얼 없는 보기 모드 변형
        uint32 _editorUI{ 0 };
        uint32 _contractCheck{ 0 };
    };
    const auto countUses = [&]( ShaderRequestUse use )
    {
        vector<ShaderCookRequest> listRequest;
        SW_EXPECT_TRUE( ShaderCookRequestCollector::collectAllRequests( developmentRoot, listRequest, use ) );
        UseCount count;
        for ( const ShaderCookRequest& request : listRequest )
        {
            const bool bMaterial = ContainerUtil::containsIf( request._listOrigin, isMaterialOrigin );
            const bool bViewMode = ContainerUtil::containsIf( request._listPermutation, []( const string& define ) { return StringUtil::startsWith( define, "SW_VIEW_MODE_" ); } );
            count._messageMaterial += bMaterial && MaterialPermutation::hasDefineName( request._listPermutation, kGPUMessagesDefine ) ? 1u : 0u;
            count._viewModeMaterial += bMaterial && bViewMode ? 1u : 0u;
            count._viewModeEngine += bMaterial == false && bViewMode ? 1u : 0u;
            count._editorUI += request._shaderPath == "editor/shaders/imgui.hlsl" ? 1u : 0u;
            count._contractCheck += request._shaderPath == "engine/shaders/common/rhi_contract.hlsl" ? 1u : 0u;
        }
        return count;
    };

    const UseCount shipping = countUses( ShaderRequestUse::Shipping );
    SW_EXPECT_EQUAL( 0u, shipping._messageMaterial );
    SW_EXPECT_EQUAL( 0u, shipping._viewModeMaterial );
    SW_EXPECT_EQUAL( 0u, shipping._viewModeEngine );
    SW_EXPECT_EQUAL( 0u, shipping._editorUI );
    SW_EXPECT_EQUAL( 0u, shipping._contractCheck );

    const UseCount development = countUses( ShaderRequestUse::Development );
    SW_EXPECT_TRUE( development._messageMaterial > 0u );
    SW_EXPECT_EQUAL( 0u, development._viewModeMaterial );
    SW_EXPECT_TRUE( development._viewModeEngine > 0u ); // 머티리얼 없는 배치와 엔진 기본 머티리얼의 보기 모드
    SW_EXPECT_EQUAL( 2u, development._editorUI ); // VS · PS
    SW_EXPECT_EQUAL( 2u, development._contractCheck );
}

SW_TEST_FILE_END()
