/**
 * @file TestShaderRecompiler.cpp
 * @brief 셰이더 리로드의 실패 목록(`ShaderRecompiler::copyLastFailures`)이 되돌린 PSO 를 싣고, 그 PSO 의 셰이더가 다시 바뀌는 묶음까지 남기는가.
 * @details 묶음(`update`)은 셰이더 캐시가 있어야 돌아 여기서는 목록을 고치는 세 자리(`reportPipelineKept` · `removeRetriedPipelines` · `mergeBatchFailures`)만 본다.
 *          묶음이 그 셋을 부르는 차례는 시나리오 `shader_reload` 가 본다.
 */
#include "pch.h"

#include "Dev/Tools/Client/Shader/ShaderRecompiler.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShaderRecompiler )

using namespace sw;

namespace
{
    /** @struct ShaderRecompilerTestAccess @brief `ShaderRecompiler` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderRecompilerTestAccess
    {
        static constexpr const utf8* kRemoveRetriedPipelines = "removeRetriedPipelines";
        static constexpr const utf8* kMergeBatchFailures     = "mergeBatchFailures";

        static void                                    removeRetriedPipelines( vector<ShaderRecompiler::ReloadFailure>& inoutListFailure, const vector<string>& listChangedPath ) { test::ReflectedMethod<void( vector<ShaderRecompiler::ReloadFailure>&, const vector<string>& )>::callStatic<ShaderRecompiler>( kRemoveRetriedPipelines, inoutListFailure, listChangedPath ); }
        static vector<ShaderRecompiler::ReloadFailure> mergeBatchFailures( vector<ShaderRecompiler::ReloadFailure> listCompileFailure, vector<ShaderRecompiler::ReloadFailure> listPrevious ) { return test::ReflectedMethod<vector<ShaderRecompiler::ReloadFailure>( vector<ShaderRecompiler::ReloadFailure>, vector<ShaderRecompiler::ReloadFailure> )>::callStatic<ShaderRecompiler>( kMergeBatchFailures, std::move( listCompileFailure ), std::move( listPrevious ) ); }
    };

    RHIPipelineStateDesc makeGraphicsDesc( const utf8* pVertexPath, const utf8* pPixelPath )
    {
        RHIPipelineStateDesc desc{};
        desc._vertexShaderPath = pVertexPath;
        desc._pixelShaderPath  = pPixelPath;
        return desc;
    }

    ShaderRecompiler::ReloadFailure makeCompileFailure( const utf8* pPath )
    {
        ShaderRecompiler::ReloadFailure failure{};
        failure._path         = pPath;
        failure._errorMessage = "error X3000";
        return failure;
    }
} // namespace

/**
 * @brief [ShaderRecompilerTest] 되돌린 PSO 는 파일마다 한 줄로 실리고 목록 번호가 오른다 — 줄의 파일은 픽셀 셰이더이고, 그 PSO 의 셰이더를 모두 적는다
 * @details 변이: 번호를 올리지 않으면 에디터가 묶음 뒤에 온 줄을 읽지 않는다(예전에는 묶음 수만 봤다). 같은 파일을 줄마다 더하면 둘째 알림에서 줄 수가 2 라 진다.
 *          둘째 PSO 의 셰이더를 보태지 않으면 그 정점 셰이더만 고친 묶음이 줄을 지우지 못해 마지막 묶음이 진다.
 */
SW_TEST_CASE( ShaderRecompilerTest, KeptPipelineIsListedOncePerFile )
{
    ShaderRecompiler recompiler;
    const uint32     serialAtStart = recompiler.getFailureSerial();
    recompiler.reportPipelineKept( makeGraphicsDesc( "shaders/fullscreen_vs.hlsl", "shaders/post/bloom.hlsl" ), "Bloom" );

    vector<ShaderRecompiler::ReloadFailure> listFailure = recompiler.copyLastFailures();
    SW_REQUIRE_TRUE( listFailure.size() == 1 );
    SW_EXPECT_TRUE( listFailure[0]._path == "shaders/post/bloom.hlsl" );
    SW_EXPECT_TRUE( listFailure[0]._errorMessage.find( "Bloom" ) != string::npos );
    SW_EXPECT_TRUE( listFailure[0]._listPipelineShader == ( vector<string>{ "shaders/post/bloom.hlsl", "shaders/fullscreen_vs.hlsl" } ) );
    SW_EXPECT_EQUAL( serialAtStart + 1, recompiler.getFailureSerial() );

    // 같은 픽셀 셰이더의 다른 PSO: 줄은 그대로이고(번호도 그대로) 그 PSO 의 정점 셰이더만 보탠다.
    recompiler.reportPipelineKept( makeGraphicsDesc( "shaders/mesh_vs.hlsl", "shaders/post/bloom.hlsl" ), "BloomMesh" );
    listFailure = recompiler.copyLastFailures();
    SW_REQUIRE_TRUE( listFailure.size() == 1 );
    SW_EXPECT_TRUE( listFailure[0]._errorMessage.find( "BloomMesh" ) == string::npos );
    SW_EXPECT_EQUAL( serialAtStart + 1, recompiler.getFailureSerial() );
    ShaderRecompilerTestAccess::removeRetriedPipelines( listFailure, vector<string>{ "engine:shaders/mesh_vs.hlsl" } );
    SW_EXPECT_TRUE( listFailure.empty() );

    // 컴퓨트 PSO 는 컴퓨트 셰이더가 줄의 파일이다. 셰이더가 없는 서술은 싣지 않는다.
    RHIPipelineStateDesc computeDesc{};
    computeDesc._computeShaderPath = "shaders/blur_cs.hlsl";
    recompiler.reportPipelineKept( computeDesc, "Blur" );
    recompiler.reportPipelineKept( RHIPipelineStateDesc{}, "Nothing" );
    listFailure = recompiler.copyLastFailures();
    SW_REQUIRE_TRUE( listFailure.size() == 2 );
    SW_EXPECT_TRUE( listFailure[1]._path == "shaders/blur_cs.hlsl" );
    SW_EXPECT_EQUAL( serialAtStart + 2, recompiler.getFailureSerial() );
}

/**
 * @brief [ShaderRecompilerTest] 묶음은 셰이더가 바뀐 PSO 의 줄만 지우고, 다시 만들어 보지 않은 PSO 의 줄은 다음 목록으로 넘긴다. 컴파일 오류 줄은 묶음마다 새로 선다
 * @details 변이: 줄의 파일 하나만 견주면(예전) 정점 셰이더를 고쳐 PSO 가 선 뒤에도 픽셀 셰이더의 줄이 남아 첫 묶음이 진다. 되돌린 줄을 묶음 끝에 모두 버리면 둘째 묶음이 지고,
 *          앞 묶음의 컴파일 오류 줄을 넘기면 고친 파일의 알림이 닫히지 않아 셋째 묶음이 진다.
 */
SW_TEST_CASE( ShaderRecompilerTest, BatchDropsOnlyThePipelinesItRetried )
{
    ShaderRecompiler recompiler;
    recompiler.reportPipelineKept( makeGraphicsDesc( "shaders/fullscreen_vs.hlsl", "shaders/post/bloom.hlsl" ), "Bloom" );
    recompiler.reportPipelineKept( makeGraphicsDesc( "shaders/fullscreen_vs.hlsl", "shaders/post/tonemap.hlsl" ), "Tonemap" );
    recompiler.reportPipelineKept( makeGraphicsDesc( "shaders/mesh_vs.hlsl", "shaders/surface/toon.hlsl" ), "material variant" );
    vector<ShaderRecompiler::ReloadFailure> listFailure = recompiler.copyLastFailures();
    SW_REQUIRE_TRUE( listFailure.size() == 3 );

    // 함께 쓰는 정점 셰이더가 바뀌었다 — 그것을 쓰는 두 PSO 를 다시 만들어 보므로 두 줄을 지운다. 다른 PSO 의 줄은 남는다.
    ShaderRecompilerTestAccess::removeRetriedPipelines( listFailure, vector<string>{ "shaders/fullscreen_vs.hlsl" } );
    SW_REQUIRE_TRUE( listFailure.size() == 1 );
    SW_EXPECT_TRUE( listFailure[0]._path == "shaders/surface/toon.hlsl" );

    // 묶음 끝: 이번 컴파일 오류에 되돌린 줄을 잇는다. 앞 목록의 컴파일 오류 줄은 넘기지 않는다.
    vector<ShaderRecompiler::ReloadFailure> listPrevious = listFailure;
    listPrevious.push_back( makeCompileFailure( "shaders/fixed.hlsl" ) );
    vector<ShaderRecompiler::ReloadFailure> listCompileFailure;
    listCompileFailure.push_back( makeCompileFailure( "shaders/broken.hlsl" ) );
    listFailure = ShaderRecompilerTestAccess::mergeBatchFailures( listCompileFailure, listPrevious );
    SW_REQUIRE_TRUE( listFailure.size() == 2 );
    SW_EXPECT_TRUE( listFailure[0]._path == "shaders/broken.hlsl" );
    SW_EXPECT_TRUE( listFailure[1]._path == "shaders/surface/toon.hlsl" );

    // 같은 파일이 이번에는 컴파일에서 졌다 — 컴파일러 오류 한 줄만 남는다(알림은 파일마다 하나다).
    listCompileFailure.clear();
    listCompileFailure.push_back( makeCompileFailure( "engine:shaders/surface/toon.hlsl" ) );
    listFailure = ShaderRecompilerTestAccess::mergeBatchFailures( listCompileFailure, listPrevious );
    SW_REQUIRE_TRUE( listFailure.size() == 1 );
    SW_EXPECT_TRUE( listFailure[0]._listPipelineShader.empty() );
}

SW_TEST_FILE_END()
