#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Character/Trail/WeaponTrailComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct WeaponTrailComponentTestAccess @brief `WeaponTrailComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WeaponTrailComponentTestAccess
    {
        static bool rebuildVertices( const vector<WeaponTrailSample>& samples, uint32 maxSampleCount, float32 lifetime, vector<MeshVertex>& outVertices ) { return WeaponTrailComponent::rebuildVertices( samples, maxSampleCount, lifetime, outVertices ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestWeaponTrail )

using namespace sw;

SW_TEST_CASE( WeaponTrailTest, BuildKeepsVertexCountAndTapers )
{
    vector<WeaponTrailSample> samples;
    samples.push_back( WeaponTrailSample{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, 0.5f } );
    samples.push_back( WeaponTrailSample{ float3{ 1.0f, 0.0f, 0.0f }, float3{ 1.0f, 1.0f, 0.0f }, 0.0f } );
    vector<MeshVertex> vertices;
    SW_REQUIRE_TRUE( WeaponTrailComponentTestAccess::rebuildVertices( samples, 4, 1.0f, vertices ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 * WeaponTrailComponent::kVerticesPerSegment ), vertices.size() );
    // 나이 절반인 첫 표본의 밑동은 끝 쪽으로 반을 당겨 온다.
    SW_EXPECT_NEAR( 0.5f, vertices[0].getPosition()._y, 0.0001f );
    // 남는 칸은 마지막 끝점에 접는다(넓이 0).
    SW_EXPECT_NEAR( 1.0f, vertices.back().getPosition()._x, 0.0001f );
    SW_EXPECT_NEAR( 1.0f, vertices.back().getPosition()._y, 0.0001f );
}

SW_TEST_CASE( WeaponTrailTest, BuildNeedsTwoSamples )
{
    vector<WeaponTrailSample> samples;
    samples.push_back( WeaponTrailSample{} );
    vector<MeshVertex> vertices;
    SW_EXPECT_FALSE( WeaponTrailComponentTestAccess::rebuildVertices( samples, 4, 1.0f, vertices ) );
    SW_EXPECT_TRUE( vertices.empty() );
}

SW_TEST_FILE_END()
