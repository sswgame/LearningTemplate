#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Character/Trail/WeaponTrailComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestWeaponTrail )

using namespace sw;

namespace
{
    /** @struct WeaponTrailComponentTestAccess @brief `WeaponTrailComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WeaponTrailComponentTestAccess
    {
        static constexpr const utf8* kRebuildVertices = "rebuildVertices";

        static bool rebuildVertices( const vector<WeaponTrailSample>& listSample, uint32 maxSampleCount, float32 lifetime, vector<MeshVertex>& outListVertex ) { return test::ReflectedMethod<bool( const vector<WeaponTrailSample>&, uint32, float32, vector<MeshVertex>& )>::callStatic<WeaponTrailComponent>( kRebuildVertices, listSample, maxSampleCount, lifetime, outListVertex ); }
    };
} // namespace

SW_TEST_CASE( WeaponTrailTest, BuildKeepsVertexCountAndTapers )
{
    vector<WeaponTrailSample> listSample;
    listSample.push_back( WeaponTrailSample{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, 0.5f } );
    listSample.push_back( WeaponTrailSample{ float3{ 1.0f, 0.0f, 0.0f }, float3{ 1.0f, 1.0f, 0.0f }, 0.0f } );
    vector<MeshVertex> listVertex;
    SW_REQUIRE_TRUE( WeaponTrailComponentTestAccess::rebuildVertices( listSample, 4, 1.0f, listVertex ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 * WeaponTrailComponent::kVerticesPerSegment ), listVertex.size() );
    // 나이 절반인 첫 표본의 밑동은 끝 쪽으로 반을 당겨 온다.
    SW_EXPECT_NEAR( 0.5f, listVertex[0].getPosition()._y, 0.0001f );
    // 남는 칸은 마지막 끝점에 접는다(넓이 0).
    SW_EXPECT_NEAR( 1.0f, listVertex.back().getPosition()._x, 0.0001f );
    SW_EXPECT_NEAR( 1.0f, listVertex.back().getPosition()._y, 0.0001f );
}

/** @brief u 는 표본 번호의 비율(앞 · 뒤 표본), v 는 밑동 0 · 끝 1 입니다. */
SW_TEST_CASE( WeaponTrailTest, BuildSpreadsUAlongSamples )
{
    vector<WeaponTrailSample> listSample;
    listSample.push_back( WeaponTrailSample{} );
    listSample.push_back( WeaponTrailSample{} );
    vector<MeshVertex> listVertex;
    SW_REQUIRE_TRUE( WeaponTrailComponentTestAccess::rebuildVertices( listSample, 4, 1.0f, listVertex ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 * WeaponTrailComponent::kVerticesPerSegment ), listVertex.size() );
    // 구간마다 앞면 · 뒷면 삼각형의 모서리 차례다(0 · 1 은 앞 표본, 2 · 3 은 뒤 표본).
    const uint32 arrCorner[WeaponTrailComponent::kVerticesPerSegment] = { 0, 1, 2, 2, 1, 3, 0, 2, 1, 2, 3, 1 };
    for ( size_t index = 0; index < listVertex.size(); ++index )
    {
        const uint32 corner = arrCorner[index % WeaponTrailComponent::kVerticesPerSegment];
        const size_t sample = index / WeaponTrailComponent::kVerticesPerSegment + corner / 2;
        const float2 uv     = listVertex[index].getUV();
        SW_EXPECT_NEAR( static_cast<float32>( sample ) / 3.0f, uv._x, 0.0001f );
        SW_EXPECT_NEAR( static_cast<float32>( corner % 2 ), uv._y, 0.0001f );
    }
}

SW_TEST_CASE( WeaponTrailTest, BuildNeedsTwoSamples )
{
    vector<WeaponTrailSample> listSample;
    listSample.push_back( WeaponTrailSample{} );
    vector<MeshVertex> listVertex;
    SW_EXPECT_FALSE( WeaponTrailComponentTestAccess::rebuildVertices( listSample, 4, 1.0f, listVertex ) );
    SW_EXPECT_TRUE( listVertex.empty() );
}

SW_TEST_FILE_END()
