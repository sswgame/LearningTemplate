// ShaderCookDomainsTest — 쿠킹 검사가 보는 도메인은 쿠커의 요청에서 나온다(nogpu).
#include "pch.h"

#include "Dev/Tools/Client/Cook/ShaderBatchCooker.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShaderCookDomains )

using namespace sw;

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

SW_TEST_FILE_END()
