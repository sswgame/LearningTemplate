#include "pch.h"

#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Character/Fit/MergedMesh.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

// 형상 수준 부품 병합(MergedMesh). 디바이스 없음(nogpu).

namespace
{
    /** @brief 삼각형 하나입니다. @p bSkinned 면 정점마다 본 0 에 가중치 1 입니다. */
    AppearanceGeometry makeTriangle( bool bSkinned )
    {
        AppearanceGeometry geometry;
        geometry._listPosition = { float3{ 0.0f, 0.0f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f } };
        geometry._listIndex    = { 0u, 1u, 2u };
        if ( bSkinned )
        {
            SkinInfluence skin;
            skin._arrWeight[0] = 1.0f;
            geometry._listSkin.assign( 3, skin );
        }
        return geometry;
    }
} // namespace

/**
 * @brief [MergedMeshTest] 스킨 있는 부품과 없는 부품을 섞으면 거절하고, 소켓 본이 있는 강체 부품은 스킨 부품과 합친다
 * @details 변이: `MergedMesh::merge` 의 스킨 유무 검사를 빼면 섞인 병합이 성공하고 스킨 없는 부품 정점이 가중치 0 이 된다.
 */
SW_TEST_CASE( MergedMeshTest, RefusesMixingSkinnedAndUnskinnedParts )
{
    const AppearanceGeometry skinned   = makeTriangle( true );
    const AppearanceGeometry rigid     = makeTriangle( false );

    MeshMergeSource body;
    body._name      = hashed_string( "Body" );
    body._pGeometry = &skinned;
    MeshMergeSource prop;
    prop._name      = hashed_string( "Prop" );
    prop._pGeometry = &rigid;

    MergedMesh merged;

    vector<MeshMergeSource> listMixed{ body, prop };
    SW_EXPECT_FALSE( MergedMesh::merge( listMixed, nullptr, merged ).has_value() );

    prop._socketBone = 0u;
    vector<MeshMergeSource> listWithSocket{ body, prop };
    SW_REQUIRE_TRUE( MergedMesh::merge( listWithSocket, nullptr, merged ).has_value() );
    SW_REQUIRE_EQUAL( merged._geometry.getVertexCount(), static_cast<uint32>( merged._geometry._listSkin.size() ) );
    for ( const SkinInfluence& skin : merged._geometry._listSkin )
    {
        SW_EXPECT_NEAR( 1.0f, skin._arrWeight[0], 1e-6f );
    }
}
