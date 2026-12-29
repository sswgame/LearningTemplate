// ShaderCookSampleTest — 표본 굽기(`-cook-shaders-sample`)가 규칙의 축마다 모든 값을 한 번씩 덮는 요청만 고르고, 규칙 파일의 틀린 값은 오류다(nogpu).
#include "pch.h"

#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Cook/ShaderBatchCookerTestAccess.h"

SW_TEST_FILE_BEGIN( TestShaderCookSample )

using namespace sw;

namespace
{
    ShaderCookRequest makeRequest( string_view path, string_view entryPoint, ShaderStage stage, vector<string> permutations )
    {
        ShaderCookRequest request;
        request._shaderPath      = string( path );
        request._entryPoint      = string( entryPoint );
        request._stage           = stage;
        request._permutations = std::move( permutations );
        return request;
    }
} // namespace

/** @brief [ShaderCookSampleTest] 앞 요청이 이미 덮은 값만 가진 요청은 빠지고, 새 소스 · 진입점 · 스테이지 · define(퍼뮤테이션 없음 포함)을 가진 요청은 남는다. 순서는 요청 순서 그대로다 */
SW_TEST_CASE( ShaderCookSampleTest, KeepsRequestsThatAddAnUncoveredValue )
{
    const vector<ShaderCookRequest> requests{
        makeRequest( "engine/shaders/lit.hlsl", "VSMain", ShaderStage::Vertex, {} ),              // 모두 새 값
        makeRequest( "engine/shaders/lit.hlsl", "VSMain", ShaderStage::Vertex, { "A=1" } ),       // define A
        makeRequest( "engine/shaders/lit.hlsl", "VSMain", ShaderStage::Vertex, { "A=1" } ),       // 덮인 값뿐 — 빠진다
        makeRequest( "engine/shaders/lit.hlsl", "PSMain", ShaderStage::Pixel, { "A=1" } ),        // 진입점 · 스테이지
        makeRequest( "engine/shaders/lit.hlsl", "PSMain", ShaderStage::Pixel, { "A=1", "B=1" } ), // define B
        makeRequest( "engine/shaders/cull.hlsl", "CSMain", ShaderStage::Compute, {} ),            // 소스 · 컴퓨트
        makeRequest( "engine/shaders/lit.hlsl", "PSMain", ShaderStage::Pixel, { "B=1", "A=1" } ), // 덮인 값뿐 — 빠진다
    };
    const vector<ShaderCookSampleAxis> allList{ ShaderCookSampleAxis::Source, ShaderCookSampleAxis::EntryPoint, ShaderCookSampleAxis::Stage, ShaderCookSampleAxis::PermutationDefine };
    const vector<ShaderCookRequest>    samples = ShaderBatchCookerTestAccess::selectSample( requests, allList );
    SW_REQUIRE_EQUAL( size_t{ 5 }, samples.size() );
    SW_EXPECT_EQUAL( string( "VSMain" ), samples[0]._entryPoint );
    SW_EXPECT_TRUE( samples[1]._permutations == vector<string>{ "A=1" } );
    SW_EXPECT_EQUAL( string( "PSMain" ), samples[2]._entryPoint );
    SW_EXPECT_EQUAL( size_t{ 2 }, samples[3]._permutations.size() );
    SW_EXPECT_EQUAL( string( "engine/shaders/cull.hlsl" ), samples[4]._shaderPath );

    // 소스 축 하나면 소스마다 첫 요청 하나다.
    const vector<ShaderCookRequest> bySourceList = ShaderBatchCookerTestAccess::selectSample( requests, { ShaderCookSampleAxis::Source } );
    SW_REQUIRE_EQUAL( size_t{ 2 }, bySourceList.size() );
    SW_EXPECT_EQUAL( string( "engine/shaders/cull.hlsl" ), bySourceList[1]._shaderPath );
}

/** @brief [ShaderCookSampleTest] 규칙은 비지 않은 _coverAxes 배열이고 축 이름은 넷 가운데 하나씩이다 — 빠진 칸 · 빈 배열 · 모르는 · 겹친 이름은 오류다 */
SW_TEST_CASE( ShaderCookSampleTest, RuleNeedsKnownAxesOnce )
{
    const expected<ShaderCookSampleRule> rule = ConfigSubsystem::parseConfig<ShaderCookSampleRule>( R"({ "_coverAxes": [ "Stage", "Source" ] })", "test" );
    SW_REQUIRE_TRUE( rule.has_value() );
    SW_EXPECT_TRUE( rule->_coverAxes == ( vector<ShaderCookSampleAxis>{ ShaderCookSampleAxis::Stage, ShaderCookSampleAxis::Source } ) );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<ShaderCookSampleRule>( R"({})", "test" ).has_value() );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<ShaderCookSampleRule>( R"({ "_coverAxes": [] })", "test" ).has_value() );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<ShaderCookSampleRule>( R"({ "_coverAxes": [ "Format" ] })", "test" ).has_value() );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<ShaderCookSampleRule>( R"({ "_coverAxes": [ "Stage", "Stage" ] })", "test" ).has_value() );
}

/** @brief [ShaderCookSampleTest] 저장소의 규칙 파일(`Config/Dev/DevConfig.json:_shaderCookSample`)이 읽힌다 — 표본 굽기 테스트(ShaderCacheSubsystem.RebuildFromEmpty)가 기대는 파일이다 */
SW_TEST_CASE( ShaderCookSampleTest, ProjectRuleFileLoads )
{
    SW_EXPECT_TRUE( ConfigSubsystem::readConfig( ShaderCookSampleRule::kConfigFile ).has_value() );
}

SW_TEST_FILE_END()
