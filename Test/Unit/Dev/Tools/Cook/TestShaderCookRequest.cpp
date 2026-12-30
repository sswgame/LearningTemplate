// ShaderCookRequestTest — 같은 바이너리 이름에 다른 define 이 오면 쿠킹이 잡는다(nogpu).
#include "pch.h"

#include "Dev/Tools/Cook/ShaderCookRequest.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShaderCookRequest )

using namespace sw;

namespace
{
    /** @brief 같은 경로 · 스테이지 · 진입점에 해시와 define 만 다른 쿠킹 요청입니다. */
    ShaderCookRequest makeRequest( uint64 permutationHash, vector<string> listPermutation )
    {
        ShaderCookRequest request;
        request._shaderPath      = "engine/shaders/post/post_bloom.hlsl";
        request._entryPoint      = "PSMain";
        request._stage           = ShaderStage::Pixel;
        request._listPermutation = std::move( listPermutation );
        request._permutationHash = permutationHash;
        return request;
    }
} // namespace

/**
 * @brief [ShaderCookRequestTest] 같은 이름에 정본 define 이 다른 요청 짝만 충돌이다 — 차례만 다르거나 `FOO` · `FOO=1` 처럼 같은 집합은 아니다
 * @details 변이: 검사를 빼거나 define 을 정본으로 맞추지 않고 비교하면 첫 단언(짝 하나) 또는 둘째 단언(짝 없음)이 진다.
 */
SW_TEST_CASE( ShaderCookRequestTest, CollisionIsADifferentDefineSetUnderTheSameName )
{
    const vector<ShaderCookRequest> listRequest{
        makeRequest( 0x1111u, { "A=1", "B" } ),
        makeRequest( 0x1111u, { "B=1", "A=1" } ), // 같은 집합 — 중복 요청이지 충돌이 아니다
        makeRequest( 0x1111u, { "C=2" } ),        // 해시가 겹친 다른 집합 — 충돌
        makeRequest( 0x2222u, { "C=2" } ),
    };
    const vector<ShaderCookRequest::BinaryNameCollision> listCollision = ShaderCookRequest::findBinaryNameCollisions( listRequest );
    SW_REQUIRE_EQUAL( listCollision.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), listCollision[0]._firstIndex );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listCollision[0]._secondIndex );
    SW_EXPECT_TRUE( ShaderCookRequest::findBinaryNameCollisions( vector<ShaderCookRequest>{ listRequest[0], listRequest[1] } ).empty() );
}

SW_TEST_FILE_END()
