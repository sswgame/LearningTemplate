// ShaderCookDomainsTest — 쿠킹 검사가 보는 도메인은 쿠커의 요청에서 나온다. ShaderBakeVariantsTest — 개발 굽기는 장치마다 청할 변형을 모두 든다. ShaderCookWebLossTest — 웹 쿠킹은 빠진 텍스처 읽기를 적는다(nogpu).
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationLogCapture.h"
#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"

#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Cook/ShaderBatchCookerTestAccess.h"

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
 * @brief [ShaderBakeVariantsTest] 개발 굽기의 목록은 런타임이 그 백엔드의 어느 장치에서든 청할 변형을 든다 — 능력이 있는 장치의 것(define 이 는다)과 없는 장치의 것
 * @details 결함(`002d755795a`): 굽기가 장치 능력으로 붙는 define(11_1 이상 DX11 장치의 메시지 링 자리)을 몰라 그 변형이 캐시에 없었고, 실행은 캐시 미스를 컴파일하지 않아 패스가 서지 않았다.
 *          런타임이 붙이는 함수(`RHIShaderRequest::applyDeviceDefines`)로 두 장치의 요청을 만들어 목록에 있는지 본다. 앞 단계가 버퍼에 못 쓰는 장치는 메시지 define 을 떼므로
 *          그 변형은 define 없는 요청의 것이다.
 */
SW_TEST_CASE( ShaderBakeVariantsTest, ListHoldsWhatEitherDeviceAsksFor )
{
    vector<ShaderCookRequest> listRequest( 2 );
    for ( ShaderCookRequest& request : listRequest )
    {
        request._shaderPath = "engine/shaders/surface/forward_lit.hlsl";
        request._entryPoint = "VSMain";
        request._stage      = ShaderStage::Vertex;
    }
    listRequest[0]._listPermutation = { kGPUMessagesDefine };
    const vector<RHIBackend>  listBackend{ RHIBackend::DirectX11, RHIBackend::DirectX12 };
    vector<ShaderCompileDesc> listBaked;
    ShaderBatchCooker::collectBakeVariants( listRequest, listBackend, listBaked );

    const auto hasDefine = []( const ShaderCompileDesc& desc, const utf8* pName )
    { return VectorUtil::findBy<&ShaderMacroDefine::_name>( desc._listDefine, string_view( pName ) ) != nullptr; };
    RHICapabilities weakDevice; // 앞 단계가 버퍼에 쓰지 못하는 장치
    weakDevice._bVertexPipelineShaderWrites = SW_FALSE;
    for ( const RHIBackend backend : listBackend )
    {
        for ( const RHICapabilities& capabilities : { RHIAvailability::getStaticCapabilities( backend ), weakDevice } )
        {
            ShaderCompileDesc asked = ShaderCooker::makeCompileDesc( ShaderSourceID{ listRequest[0]._shaderPath }, listRequest[0]._entryPoint, listRequest[0]._stage, backend, ShaderEnginePolicy::capture(),
                                                                     listRequest[0]._listPermutation );
            RHIShaderRequest::applyDeviceDefines( asked, capabilities );
            const bool bBaked = ContainerUtil::containsIf( listBaked, [&asked, &hasDefine]( const ShaderCompileDesc& baked )
            {
                const bool bSameMessages = hasDefine( baked, kGPUMessagesDefine ) == hasDefine( asked, kGPUMessagesDefine );
                const bool bSameRing     = hasDefine( baked, kGPUMessagesBehindTargetsDefine ) == hasDefine( asked, kGPUMessagesBehindTargetsDefine );
                return baked._targetFormat == asked._targetFormat && bSameMessages && bSameRing;
            } );
            SW_EXPECT_TRUE_MSG( bBaked, ShaderCooker::getSubfolderForFormat( backend ) );
        }
    }
    // 능력이 있는 DX11 장치의 요청은 링 자리 define 이 는 변형이다(이 줄이 지면 위 반복이 기본 변형만 보고 지나간 것이다).
    SW_EXPECT_TRUE( ContainerUtil::containsIf( listBaked, [&hasDefine]( const ShaderCompileDesc& baked )
    { return baked._targetFormat == RHIBackend::DirectX11 && hasDefine( baked, kGPUMessagesBehindTargetsDefine ); } ) );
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
        SW_EXPECT_TRUE( ShaderBatchCookerTestAccess::cookRequests( test::TestRunner::makeScratchPath( "cooked" ), listRequest, { RHIBackend::WebGPU } ).isClean() );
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
