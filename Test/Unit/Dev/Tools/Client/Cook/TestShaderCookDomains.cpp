// ShaderCookDomainsTest — 쿠킹 검사가 보는 도메인은 쿠커의 요청에서 나온다. ShaderCookWebLossTest — 웹 쿠킹은 빠진 텍스처 읽기를 적는다(nogpu).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationLogCapture.h"
#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShaderCookDomains )

using namespace sw;

namespace
{
    /** @brief 웹 셰이더를 컴파일할 수 있는 빌드인지 먼저 컴파일해 보는 증표입니다. */
    struct ShaderCookTestKey : private PassKeyAccess<ShaderCompileKey>
    {
        using PassKeyAccess<ShaderCompileKey>::makeKey;
    };
} // namespace

/** @brief [ShaderCookDomainsTest] 요청이 있는 도메인만 처음 나온 순서로 모은다. 요청이 없는 폴더(editor)는 판정 대상이 아니다. shaders 칸이 없는 요청은 건너뛴다 */
SW_TEST_CASE( ShaderCookDomainsTest, DomainsComeFromTheRequests )
{
    vector<ShaderCookRequest> listRequest( 5 );
    listRequest[0]._shaderPath = "engine/shaders/surface/forward_lit.hlsl";
    listRequest[1]._shaderPath = "game/shaders/hub/sub/demo.hlsl";
    listRequest[2]._shaderPath = "engine/shaders/sky/sky.hlsl";
    listRequest[3]._shaderPath = "common/shaders/surface/toon.hlsl";
    listRequest[4]._shaderPath = "not/a/shader/path.hlsl";

    vector<string> listDomain{ "stale" };
    ShaderBatchCooker::collectCookedDomains( listRequest, listDomain );
    const vector<string> listExpected{ "engine", "game", "common" };
    SW_EXPECT_TRUE( listDomain == listExpected );

    ShaderBatchCooker::collectCookedDomains( {}, listDomain );
    SW_EXPECT_TRUE( listDomain.empty() );
}

/**
 * @brief [ShaderCookDomainsTest] `shaders` 칸을 대문자로 적어도 그 도메인이 나온다 — 칸 판정(`ShaderSourceID::getShadersFolder`)과 같은 규칙이다
 * @details 변이: `"/shaders"` 접미를 대소문자 구분으로 떼면 `game/Shaders/…` 의 도메인이 빠져 그 도메인 쿠킹본 판정이 조용히 건너뛰어진다.
 */
SW_TEST_CASE( ShaderCookDomainsTest, ShadersFolderCaseDoesNotDropTheDomain )
{
    vector<ShaderCookRequest> listRequest( 1 );
    listRequest[0]._shaderPath = "game/Shaders/hub/demo.hlsl";
    vector<string> listDomain;
    ShaderBatchCooker::collectCookedDomains( listRequest, listDomain );
    const vector<string> listExpected{ "game" };
    SW_EXPECT_TRUE( listDomain == listExpected );
}

/**
 * @brief [ShaderCookWebLossTest] 웹으로 구운 조명 셰이더가 텍스처 한도로 뺀 읽기를 셰이더마다 한 줄로 적고, 머티리얼 칸이 적어 다 든 변형은 적지 않는다
 * @details 변이: 웹 전체가 끄는 가상 그림자를 손실로 세면 첫 단언이, 견주는 형식을 WebGPU 로 바꾸면 손실이 비어 둘째 단언이 진다.
 */
SW_TEST_CASE( ShaderCookWebLossTest, WebCookNamesTheDroppedReads, ._timeout = Duration::fromSeconds( 120 ) )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 DXC 를 싣지 않는다(sw_deploy_runtime_dependencies 는 App 만 부른다)" );
    const ShaderCompileDesc   probeDesc = ShaderCooker::makeCompileDesc( ShaderSourceID{ "engine/shaders/surface/forward_lit.hlsl" }, "PSMain", ShaderStage::Pixel, RHIBackend::WebGPU,
                                                                         ShaderEnginePolicy::capture(), { "MATERIAL_SURFACE_MODEL_LIT=1", "MATERIAL_TEXTURE_COUNT=2" } );
    const ShaderCompileResult probed    = ShaderCompiler::compileHLSL( ShaderCookTestKey::makeKey(), probeDesc );
    if ( probed._bSuccess == false && StringUtil::contains( probed._errorMessage, "is not in Bin/ThirdParty" ) )
        SW_TEST_SKIP( "Tint 가 없는 빌드는 웹 셰이더를 굽지 않는다" );

    const auto cookForWeb = []( const utf8* pTextureCount )
    {
        vector<ShaderCookRequest> listRequest( 1 );
        listRequest[0]._shaderPath      = "engine/shaders/surface/forward_lit.hlsl";
        listRequest[0]._entryPoint      = "PSMain";
        listRequest[0]._stage           = ShaderStage::Pixel;
        listRequest[0]._listPermutation = { "MATERIAL_SURFACE_MODEL_LIT=1", pTextureCount };
        SW_EXPECT_TRUE( ShaderBatchCooker::cookRequests( test::makeScratchPath( "cooked" ), listRequest, { RHIBackend::WebGPU } ).isClean() );
    };
    const string         kLossID = "ShaderCooker.WebTextureLoss";
    AutomationLogCapture capture;
    capture.start();
    cookForWeb( "MATERIAL_TEXTURE_COUNT=2" );
    SW_EXPECT_EQUAL( 0u, capture.countLinesWithID( kLossID, "", 0 ) );
    cookForWeb( "MATERIAL_TEXTURE_COUNT=9" );
    capture.stop();
    SW_EXPECT_EQUAL( 1u, capture.countLinesWithID( kLossID, "", 0 ) );
    SW_EXPECT_EQUAL( 1u, capture.countLinesWithID( kLossID, "RainOcclusion", 0 ) );
    SW_EXPECT_EQUAL( 0u, capture.countLinesWithID( kLossID, "DBufferA", 0 ) );
}

SW_TEST_FILE_END()
