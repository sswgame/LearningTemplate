// ShaderCookCoverageTest — 엔진 기본 에셋의 셰이더 칸은 모두 쿠킹 요청에 든다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "DevTools/Client/Cook/ShaderCookRequestCollector.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Material/MaterialPermutation.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Reflection/TypeInfo.h"

using namespace sw;

/**
 * @brief [ShaderCookCoverageTest] 엔진 도메인의 쿠킹 요청을 한 번 모아 두 가지를 본다. 열거가 케이스 시간의 거의 전부라 케이스를 나누면 같은 열거를 두 번 한다.
 * @details 1) 파이프라인 XML 이 낸 요청은 그 파이프라인의 에셋 id(콘텐츠 루트 기준)를 출처로, 패스 종류 표의 요청은 빈 출처(늘 필요)를 든다.
 *             팩 쿠커는 출처가 닿은 요청만 "버리면 안 되는" 바이너리로 본다(`PackCooker::isRequestedByReachedOrigin`) — 개발용 GI 파이프라인의 GTAO 는 출처가 닿지 않으면 버려도 된다.
 *          2) `EngineDefaultAssets` 의 `_shader*` 칸(DataPath)이 가리키는 셰이더는 모두 쿠킹 요청에 있다. 빠지면 개발 빌드(런타임 컴파일)는 지나가고 Shipping 만
 *             "Precompiled shader binary not found" 로 진다. 기본 VS · PS 원본은 enginedefaultassets.xml 의 참조를 쿠킹 목록(6 단계)이 모으고, define · 컴퓨트 진입점이 붙는
 *             원본만 손 목록에 있다. 칸을 리플렉션으로 훑어 두 길 어디서든 빠짐을 여기서 잡는다.
 */
SW_TEST_CASE( ShaderCookCoverageTest, EngineRequestsCarryOriginsAndCoverEveryShaderField )
{
    const unique_ptr<EngineDefaultAssets> pAssets = EngineDefaultAssets::load();
    SW_REQUIRE_NOT_NULL( pAssets.get() );
    vector<ShaderCookRequest> listRequest;
    // 엔진 도메인만 훑는다(파이프라인 XML 의 전체 화면 패스 기본 셰이더까지 — 전체 콘텐츠의 머티리얼은 느리다)
    const AbsolutePath engineRoot = engine::getSubsystem<AssetPaths>().getRootFolderPath().join( "engine" );
    SW_REQUIRE_TRUE( ShaderCookRequestCollector::collectAllRequests( engineRoot, listRequest ) );

    bool                 bGTAOFromPipeline     = false;
    bool                 bTableRequest         = false;
    bool                 bParticleFromReferrer = false; // 손 목록에 없는 원본은 글 에셋의 참조(6 단계)가 모으고, 참조한 에셋이 출처다
    const vector<string> listGIPipeline{ "engine/pipeline/deferredpipeline_gi.xml" };
    const vector<string> listDefaultAssets{ "engine/data/enginedefaultassets.xml" };
    const auto           hasOrigin = []( const ShaderCookRequest& request, const vector<string>& listAsset )
    { return VectorUtil::containsIf( request._listOrigin, [&listAsset]( const ShaderCookRequest::OriginAssets& pOrigin )
      { return *pOrigin == listAsset; } ); };
    for ( const ShaderCookRequest& request : listRequest )
    {
        SW_EXPECT_FALSE( request._listOrigin.empty() );
        if ( request._shaderPath == "engine/shaders/gtao.hlsl" )
            bGTAOFromPipeline = bGTAOFromPipeline || hasOrigin( request, listGIPipeline );
        if ( request._shaderPath == "engine/shaders/particle.hlsl" )
            bParticleFromReferrer = bParticleFromReferrer || hasOrigin( request, listDefaultAssets );
        bTableRequest = bTableRequest || hasOrigin( request, {} );
    }
    SW_EXPECT_TRUE( bGTAOFromPipeline );
    SW_EXPECT_TRUE( bTableRequest );
    SW_EXPECT_TRUE( bParticleFromReferrer );

    uint32 shaderFieldCount = 0;
    for ( const PropertyInfo& property : EngineDefaultAssets::StaticType()->getPropertiesWithBase() )
    {
        const string_view name = property._name.view();
        if ( property._typeName != hashed_string( "DataPath" ) || name.substr( 0, 7 ) != "_shader" )
            continue;
        ++shaderFieldCount;
        const DataPath* pPath = property.getValuePtr<DataPath>( static_cast<const void*>( pAssets.get() ) );
        SW_REQUIRE_NOT_NULL( pPath );
        const string normPath = PathText::normalizeSeparators( pPath->get() );
        bool         bCooked  = false;
        for ( const ShaderCookRequest& request : listRequest )
        {
            bCooked = bCooked || request._shaderPath == normPath;
        }
        fixed_string<constant::buffer::kMax512> message;
        formatstring( message.data(), message.capacity(), "%# (%#) is not in the shader cook requests", name, normPath );
        SW_EXPECT_TRUE_MSG( bCooked, message );
    }
    SW_EXPECT_TRUE( shaderFieldCount > 10u );
}

/**
 * @brief [ShaderCookCoverageTest] 변위 머티리얼(`MATERIAL_DISPLACEMENT`)의 테셀레이션 그리기 요청은 VS 까지 머티리얼 테셀레이션이 없는 형식(GL · WebGPU)에 굽지 않는다.
 * @details 런타임은 그 백엔드에서 변위 배치의 PSO 를 만들지 않는다(`FramePSOManager.DisplacementUnsupported`). 변위 VS 는 SV_Position 을 내지 않아 tint 가 거절한다.
 *          쿠커(`locateBinary`)는 요청의 칸을 `RHIBackendInfoTable::canCreatePipeline` 으로 백엔드 능력 표와 대조한다 — 여기서 같은 판정을 본다.
 */
SW_TEST_CASE( ShaderCookCoverageTest, DisplacementRequestsSkipFormatsWithoutMaterialTessellation )
{
    vector<ShaderCookRequest> listRequest;
    const AbsolutePath        displacementRoot = engine::getSubsystem<AssetPaths>().getRootFolderPath().join( "game/playground/materials/displacement" );
    SW_REQUIRE_TRUE( ShaderCookRequestCollector::collectAllRequests( displacementRoot, listRequest ) );
    uint32 tessellatedVertexCount = 0;
    for ( const ShaderCookRequest& request : listRequest )
    {
        if ( request._bMaterialTessellation == SW_FALSE )
            continue;
        SW_EXPECT_TRUE( MaterialPermutation::hasDefineName( request._listPermutation, kMaterialDisplacementDefine ) );
        const ShaderStageFlag stages = ShaderStageInfo::toFlag( request._stage ) | request._pipelineStages;
        SW_EXPECT_TRUE( RHIBackendInfoTable::canCreatePipeline( ShaderTargetFormat::DXIL_D3D12, stages, true ) );
        SW_EXPECT_FALSE( RHIBackendInfoTable::canCreatePipeline( ShaderTargetFormat::SPIRV_OpenGL, stages, true ) );
        SW_EXPECT_FALSE( RHIBackendInfoTable::canCreatePipeline( ShaderTargetFormat::WGSL_WebGPU, stages, true ) );
        if ( request._stage == ShaderStage::Vertex )
            ++tessellatedVertexCount;
    }
    SW_EXPECT_TRUE( tessellatedVertexCount > 0u );
}
