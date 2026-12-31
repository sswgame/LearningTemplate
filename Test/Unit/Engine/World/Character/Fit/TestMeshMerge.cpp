#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/CharacterMeshUtil.h"
#include "Engine/World/Character/Fit/FitSolver.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshSkinBindingTestAccess.h"

SW_TEST_FILE_BEGIN( TestMeshMerge )

using namespace sw;

// 메시 병합(CharacterMeshUtil::mergeMeshes) — 구간 있는 부품은 고른 구간마다 조각이 되고, 고르지 않은 구간의 삼각형 · 정점은 빠진다. 디바이스 없음(nogpu).
// 덮인 삼각형 빼기 · 피팅 델타는 병합 앞의 굽기(createBakedMesh)가, 쉬는 강체 부품은 병합(소켓 본)과 떼어 내기(extractPart)가 맡는다.

namespace
{
    struct MeshMergeTestInternal
    {
        /** @brief 사각형(정점 넷 · 삼각형 둘)마다 구간 하나인 스킨드 메시입니다. 정점 i 는 x = i, 뼈 i % 4 에 가중치 1 이다. */
        static shared_ptr<Mesh> makeQuads( uint32 quadCount, bool bSections )
        {
            vector<MeshVertex>     listVertex( MathUtil::multiplySize( quadCount, 4u ) );
            vector<uint32>         listIndex;
            vector<MeshSkinVertex> listSkin( listVertex.size() );
            vector<MeshSection>    listSection;
            for ( uint32 quad = 0; quad < quadCount; ++quad )
            {
                const uint32 first = quad * 4u;
                for ( uint32 corner = 0; corner < 4u; ++corner )
                {
                    MeshVertex& vertex     = listVertex[first + corner];
                    vertex._arrPosition[0] = static_cast<float>( first + corner );
                    const uint32 cornerRow = corner / 2u;
                    vertex._arrPosition[1] = static_cast<float>( cornerRow );
                    vertex._arrNormal[2]   = 1.0f;
                    vertex._arrColor[3]    = 1.0f;
                    MeshSkinVertex& skin   = listSkin[first + corner];
                    skin._arrJoint[0]      = static_cast<uint16>( ( first + corner ) % 4u );
                    skin._arrWeight[0]     = 1.0f;
                }
                const uint32 firstIndex = static_cast<uint32>( listIndex.size() );
                listIndex.insert( listIndex.end(), { first, first + 1u, first + 2u, first, first + 2u, first + 3u } );
                MeshSection                            section;
                fixed_string<constant::buffer::kMax16> sectionName;
                formatstring( sectionName, "s%#", static_cast<utf8>( '0' + quad ) );
                section._name       = hashed_string( sectionName.view() );
                section._firstIndex = firstIndex;
                section._indexCount = 6u;
                listSection.push_back( section );
            }
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            SW_EXPECT_TRUE( mesh->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ) );
            SW_EXPECT_TRUE( mesh->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 4u ) ) );
            if ( bSections )
                SW_EXPECT_TRUE( mesh->setSections( std::move( listSection ) ) );
            return mesh;
        }

        /** @brief 스킨 없는 사각형 하나입니다(강체 소품). 정점 · 인덱스는 `makeQuads( 1 )` 과 같다. */
        static shared_ptr<Mesh> makeRigidQuad()
        {
            const shared_ptr<Mesh> skinned = makeQuads( 1u, false );
            shared_ptr<Mesh>       rigid   = Mesh::create( MeshCPUAccess::Keep );
            SW_EXPECT_TRUE( rigid->setGeometryWithTangents( vector<MeshVertex>( skinned->getCPUView().getVertices() ), vector<uint32>( skinned->getIndices() ) ) );
            return rigid;
        }
    };
} // namespace

/**
 * @brief [MeshMergeTest] 구간 있는 부품은 고른 구간마다 합친 구간이 되고, 고르지 않은 구간의 삼각형 · 정점은 빠지며 스킨이 따라오는지 검증
 */
SW_TEST_CASE( MeshMergeTest, SectionedPartsMergeOnlyThePickedSections )
{
    using Internal                = MeshMergeTestInternal;
    const shared_ptr<Mesh> body   = Internal::makeQuads( 3u, true ); // 구간 s0 · s1 · s2 — s1 은 고르지 않는다(숨기는 머리카락 같은 것)
    const shared_ptr<Mesh> outfit = Internal::makeQuads( 1u, false );

    vector<MeshMergePart> listPart( 2 );
    listPart[0]._name  = hashed_string( "Body" );
    listPart[0]._pMesh = body.get();
    listPart[0]._listSection.push_back( MeshMergePart::SectionSelection{ hashed_string( "s2" ), hashed_string( "s2" ), hashed_string( "m2" ) } );
    listPart[0]._listSection.push_back( MeshMergePart::SectionSelection{ hashed_string( "s0" ), hashed_string( "s0" ), hashed_string( "m0" ) } );
    listPart[1]._name  = hashed_string( "Outfit.Body" );
    listPart[1]._pMesh = outfit.get();

    const expected<CharacterMeshUtil::MergeResult> result = CharacterMeshUtil::mergeMeshes( listPart, nullptr );
    SW_REQUIRE_TRUE( result.has_value() );
    const Mesh& merged = *result->_mesh;
    // 구간은 고른 순서(s2 · s0) 뒤에 옷이고, 고르지 않은 s1 의 정점 넷은 빠졌다.
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( merged.getSections().size() ) );
    SW_EXPECT_TRUE( merged.getSections()[0]._name == hashed_string( "s2" ) );
    SW_EXPECT_TRUE( merged.getSections()[1]._name == hashed_string( "s0" ) );
    SW_EXPECT_TRUE( merged.getSections()[2]._name == hashed_string( "Outfit.Body" ) );
    SW_EXPECT_EQUAL( 12u, merged.getVertexCount() );
    SW_EXPECT_EQUAL( 18u, merged.getIndexCount() );
    // 첫 구간의 첫 정점은 몸의 정점 8(s2 의 첫 정점)이고 스킨도 그 정점 것이다.
    const uint32 firstCorner = merged.getIndices()[merged.getSections()[0]._firstIndex];
    SW_EXPECT_NEAR( 8.0f, merged.getCPUView().getVertices()[firstCorner]._arrPosition[0], 1e-6f );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( merged.getSkinVertices()[firstCorner]._arrJoint[0] ) );
    SW_EXPECT_EQUAL( 4u, merged.getSkinBoneCount() );

    // 고른 구간이 메시에 없으면 · 훅 없이 조각 이름이 겹치면 까닭과 함께 거절한다.
    listPart[0]._listSection[1]._source     = hashed_string( "missing" );
    const expected<CharacterMeshUtil::MergeResult> missing = CharacterMeshUtil::mergeMeshes( listPart, nullptr );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().detail().find( "missing" ) != string_view::npos || missing.error().message().find( "missing" ) != string_view::npos );
    listPart[0]._listSection[1]._source   = hashed_string( "s0" );
    listPart[0]._listSection[1]._name     = hashed_string( "s2" );
    const expected<CharacterMeshUtil::MergeResult> twice = CharacterMeshUtil::mergeMeshes( listPart, nullptr );
    SW_REQUIRE_FALSE( twice.has_value() );
    SW_EXPECT_TRUE( twice.error().message().find( "used twice" ) != string_view::npos || twice.error().detail().find( "used twice" ) != string_view::npos );
}

/**
 * @brief [MeshMergeTest] 쓰는 본의 바인드 자세가 다른 부품은 첫 부품의 자세로 옮겨 합친다 - 옮긴 정점을 첫 부품의 역 바인드로 스킨하면 원래 부품의 스킨 결과와 같다.
 */
SW_TEST_CASE( MeshMergeTest, PartsWithAnotherBindPoseMoveToTheFirstPose )
{
    using Internal                       = MeshMergeTestInternal;
    const shared_ptr<Mesh> body          = Internal::makeQuads( 1u, false );
    const shared_ptr<Mesh> outfit        = Internal::makeQuads( 1u, false );
    MeshSkinBinding        outfitBinding = MeshSkinBinding::makeIdentity( 4u );
    outfitBinding._listInverseBind[1].setTranslation( float3{ 0.0f, 0.0f, 5.0f } ); // 2 번째 정점(본 1)이 이 본을 쓴다
    vector<MeshSkinVertex> listOutfitSkin = outfit->getSkinVertices();
    SW_REQUIRE_TRUE( outfit->setSkin( std::move( listOutfitSkin ), outfitBinding ) );

    vector<MeshMergePart> listPart( 2 );
    listPart[0]._name  = hashed_string( "Body" );
    listPart[0]._pMesh = body.get();
    listPart[1]._name  = hashed_string( "Outfit.Body" );
    listPart[1]._pMesh = outfit.get();

    const expected<CharacterMeshUtil::MergeResult> result = CharacterMeshUtil::mergeMeshes( listPart, nullptr );
    SW_REQUIRE_TRUE( result.has_value() );
    SW_EXPECT_TRUE( MeshSkinBindingTestAccess::matches( result->_mesh->getSkinBinding(), body->getSkinBinding() ) );
    const vector<MeshVertex>& listVertex = result->_mesh->getCPUView().getVertices();
    SW_REQUIRE_TRUE( listVertex.size() == 8u );
    SW_EXPECT_NEAR( 0.0f, listVertex[1]._arrPosition[2], 1e-4f ); // 몸은 그대로다
    SW_EXPECT_NEAR( 5.0f, listVertex[5]._arrPosition[2], 1e-4f ); // 옷의 본 1 정점은 옮겼다
    SW_EXPECT_NEAR( 0.0f, listVertex[4]._arrPosition[2], 1e-4f ); // 옷의 본 0 정점은 바인드가 같아 그대로다
}

/**
 * @brief [MeshMergeTest] 스킨 있는 부품과 없는 부품을 섞으면 거절하고, 소켓 본이 있는 강체 부품은 그 본 하나에 가중치 1 로 묶여 스킨 부품과 합쳐진다
 * @details 변이: `validateMergeParts` 의 스킨 유무 검사를 빼면 섞인 병합이 성공하고 스킨 없는 부품의 정점이 스키닝에서 원점으로 접힌다.
 *          강체 갈래의 본 번호를 빼면 소품이 본 0 을 따라간다.
 */
SW_TEST_CASE( MeshMergeTest, RefusesMixingSkinnedAndUnskinnedParts )
{
    using Internal              = MeshMergeTestInternal;
    const shared_ptr<Mesh> body = Internal::makeQuads( 1u, false );
    const shared_ptr<Mesh> prop = Internal::makeRigidQuad();

    vector<MeshMergePart> listPart( 2 );
    listPart[0]._name  = hashed_string( "Body" );
    listPart[0]._pMesh = body.get();
    listPart[1]._name  = hashed_string( "Prop" );
    listPart[1]._pMesh = prop.get();
    SW_EXPECT_FALSE( CharacterMeshUtil::mergeMeshes( listPart, nullptr ).has_value() );

    listPart[1]._socketBone                = 2u;
    const expected<CharacterMeshUtil::MergeResult> result = CharacterMeshUtil::mergeMeshes( listPart, nullptr );
    SW_REQUIRE_TRUE( result.has_value() );
    const Mesh& merged = *result->_mesh;
    SW_REQUIRE_EQUAL( 8u, merged.getVertexCount() );
    SW_REQUIRE_EQUAL( 8u, static_cast<uint32>( merged.getSkinVertices().size() ) );
    SW_EXPECT_EQUAL( 4u, merged.getSkinBoneCount() ); // 뼈대는 첫 부품의 것이다
    for ( uint32 vertex = 4u; vertex < 8u; ++vertex )
    {
        SW_EXPECT_EQUAL( 2u, static_cast<uint32>( merged.getSkinVertices()[vertex]._arrJoint[0] ) );
        SW_EXPECT_NEAR( 1.0f, merged.getSkinVertices()[vertex]._arrWeight[0], 1e-6f );
    }
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( merged.getSkinVertices()[1]._arrJoint[0] ) ); // 몸의 스킨은 그대로다

    // 강체 부품의 거절: 소켓 본이 첫 부품의 본 수 밖 · 제 스킨이 있는 메시 · 뼈대를 줄 스킨 부품보다 앞.
    listPart[1]._socketBone = 4u;
    SW_EXPECT_FALSE( CharacterMeshUtil::mergeMeshes( listPart, nullptr ).has_value() );
    const shared_ptr<Mesh> skinnedProp = Internal::makeQuads( 1u, false );
    listPart[1]._socketBone            = 2u;
    listPart[1]._pMesh                 = skinnedProp.get();
    SW_EXPECT_FALSE( CharacterMeshUtil::mergeMeshes( listPart, nullptr ).has_value() );
    listPart[1]._pMesh = prop.get();
    std::swap( listPart[0], listPart[1] );
    SW_EXPECT_FALSE( CharacterMeshUtil::mergeMeshes( listPart, nullptr ).has_value() );
}

/**
 * @brief [MeshMergeTest] 강체 부품은 쉬는 변환으로 옮겨 합쳐지고, 떼어 내면 부품 공간으로 돌아와 스킨이 없다. 스킨 부품은 떼어 내도 스킨을 가진다
 * @details 변이: `extractPart` 의 역변환을 빼면 떼어 낸 소품이 쉬는 자리에 남는다. 병합의 `transformVertex` 를 빼면 소품이 바인드 자세에서 원점에 놓인다.
 */
SW_TEST_CASE( MeshMergeTest, SocketPartMovesToRestAndExtractsBackToPartSpace )
{
    using Internal              = MeshMergeTestInternal;
    const shared_ptr<Mesh> body = Internal::makeQuads( 1u, false );
    const shared_ptr<Mesh> prop = Internal::makeRigidQuad();
    // X 축으로 세워 +X 로 5 옮긴다 — 회전이 x 를 바꾸지 않아 옮긴 x 는 곱 순서 규약과 무관하게 원래 x + 5 다.
    const float4x4 rest = float4x4::makeRotationX( MathUtil::kHalfPi ) * float4x4::makeTranslation( 5.0f, 0.0f, 0.0f );

    vector<MeshMergePart> listPart( 2 );
    listPart[0]._name          = hashed_string( "Body" );
    listPart[0]._pMesh         = body.get();
    listPart[1]._name          = hashed_string( "Prop" );
    listPart[1]._pMesh         = prop.get();
    listPart[1]._socketBone    = 3u;
    listPart[1]._restTransform = rest;

    const expected<CharacterMeshUtil::MergeResult> result = CharacterMeshUtil::mergeMeshes( listPart, nullptr );
    SW_REQUIRE_TRUE( result.has_value() );
    const vector<MeshVertex>& listMerged = result->_mesh->getCPUView().getVertices();
    const vector<MeshVertex>& listProp   = prop->getCPUView().getVertices();
    SW_REQUIRE_EQUAL( size_t( 8 ), listMerged.size() );
    for ( size_t vertex = 0; vertex < listProp.size(); ++vertex )
    {
        const float3 expectedPosition = float3::transform( listProp[vertex].getPosition(), rest );
        const float3 mergedPosition   = listMerged[4 + vertex].getPosition();
        SW_EXPECT_NEAR( listProp[vertex]._arrPosition[0] + 5.0f, mergedPosition._x, 1e-4f );
        SW_EXPECT_NEAR( 0.0f, ( mergedPosition - expectedPosition ).getLengthSquared(), 1e-6f );
        // 노멀 +Z 는 X 축 회전으로 Y 축에 눕는다.
        SW_EXPECT_NEAR( 1.0f, MathUtil::abs( listMerged[4 + vertex]._arrNormal[1] ), 1e-4f );
        SW_EXPECT_NEAR( 0.0f, listMerged[4 + vertex]._arrNormal[2], 1e-4f );
    }
    SW_EXPECT_NEAR( 1.0f, listMerged[0]._arrNormal[2], 1e-6f ); // 몸은 그대로다

    const expected<shared_ptr<Mesh>> extracted = result->extractPart( hashed_string( "Prop" ) );
    SW_REQUIRE_TRUE( extracted.has_value() );
    const Mesh& part = **extracted;
    SW_EXPECT_FALSE( part.hasSkin() );
    SW_REQUIRE_EQUAL( prop->getVertexCount(), part.getVertexCount() );
    SW_REQUIRE_EQUAL( prop->getIndexCount(), part.getIndexCount() );
    for ( size_t vertex = 0; vertex < listProp.size(); ++vertex )
    {
        const float3 difference = part.getCPUView().getVertices()[vertex].getPosition() - listProp[vertex].getPosition();
        SW_EXPECT_NEAR( 0.0f, difference.getLengthSquared(), 1e-6f );
        SW_EXPECT_NEAR( 1.0f, part.getCPUView().getVertices()[vertex]._arrNormal[2], 1e-4f );
    }
    for ( size_t corner = 0; corner < prop->getIndices().size(); ++corner )
    {
        SW_EXPECT_EQUAL( prop->getIndices()[corner], part.getIndices()[corner] );
    }

    const expected<shared_ptr<Mesh>> extractedBody = result->extractPart( hashed_string( "Body" ) );
    SW_REQUIRE_TRUE( extractedBody.has_value() );
    SW_EXPECT_TRUE( ( *extractedBody )->hasSkin() );
    SW_EXPECT_EQUAL( 4u, ( *extractedBody )->getVertexCount() );
    SW_EXPECT_EQUAL( 4u, ( *extractedBody )->getSkinBoneCount() );

    const expected<shared_ptr<Mesh>> missing = result->extractPart( hashed_string( "Sheath" ) );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().type() == Error::Type::NotFound );
}

/**
 * @brief [MeshMergeTest] 피팅 결과의 덮인 삼각형은 굽기에서 빠져 정점이 압축되고 정점 델타가 더해지며, 그 구운 메시가 그대로 합쳐진다
 * @details 병합은 보임 마스크 · 델타를 받지 않는다. 런타임은 `AppearanceMeshPart::assemble` 이 구운 메시를 병합에 넣는다.
 *          변이: `bakeVertices` 의 보임 검사를 빼면 구운 정점이 8 개로 남고, 델타 더하기를 빼면 정점 1 의 z 가 0 이다.
 */
SW_TEST_CASE( MeshMergeTest, BakedPartDropsHiddenTrianglesAndAddsFitDeltasBeforeMerge )
{
    using Internal                = MeshMergeTestInternal;
    const shared_ptr<Mesh> body   = Internal::makeQuads( 1u, false );
    const shared_ptr<Mesh> outfit = Internal::makeQuads( 2u, false ); // 삼각형 넷 — 뒤 사각형(삼각형 2 · 3)이 덮였다

    AppearanceGeometry welded;
    CharacterMeshUtil::makeWeldedGeometry( *outfit, welded );
    FitPartResult fit;
    fit.initialize( outfit->getIndexCount() / 3u, welded.getVertexCount() );
    fit.setTriangleVisible( 2u, false );
    fit.setTriangleVisible( 3u, false );
    fit._listVertexDelta[welded._listIndex[1]] = float3{ 0.0f, 0.0f, 3.0f }; // 삼각형 0 의 둘째 모서리(메시 정점 1)

    const shared_ptr<Mesh> baked = CharacterMeshUtil::createBakedMesh( *outfit, vector_reference<const RigNamedWeight>{}, &welded, &fit );
    SW_REQUIRE_TRUE( baked != nullptr );
    SW_REQUIRE_EQUAL( 4u, baked->getVertexCount() ); // 덮인 사각형의 정점 넷이 빠졌다
    SW_EXPECT_EQUAL( 6u, baked->getIndexCount() );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( baked->getSkinVertices().size() ) );
    SW_EXPECT_NEAR( 3.0f, baked->getCPUView().getVertices()[1]._arrPosition[2], 1e-5f );
    SW_EXPECT_NEAR( 0.0f, baked->getCPUView().getVertices()[0]._arrPosition[2], 1e-5f );

    vector<MeshMergePart> listPart( 2 );
    listPart[0]._name  = hashed_string( "Body" );
    listPart[0]._pMesh = body.get();
    listPart[1]._name  = hashed_string( "Outfit.Body" );
    listPart[1]._pMesh = baked.get();
    const expected<CharacterMeshUtil::MergeResult> result = CharacterMeshUtil::mergeMeshes( listPart, nullptr );
    SW_REQUIRE_TRUE( result.has_value() );
    SW_EXPECT_EQUAL( 8u, result->_mesh->getVertexCount() );
    SW_EXPECT_EQUAL( 12u, result->_mesh->getIndexCount() );
    SW_EXPECT_NEAR( 3.0f, result->_mesh->getCPUView().getVertices()[5]._arrPosition[2], 1e-5f );
}

/**
 * @brief [MeshMergeTest] 베이크한 사본이 원본의 용접 번호 표를 남은 정점 번호로 옮겨 받는다 — 덮인 삼각형의 정점이 빠지면 번호를 처음 나온 순서로 다시 매기고, 남은 모프 타깃의 첫 차이도 다시 모은다
 * @details 절단이 피팅한 몸을 실행 중에 다시 용접하지 않는 근거다. 변이: `createBakedMesh` 가 표를 옮기지 않으면 표가 비고, 다시 매기지 않으면 번호가 {0, 2, 3, 1, 0, 4, 5} 다.
 */
SW_TEST_CASE( MeshMergeTest, BakedCopyInheritsTheWeldTable )
{
    using Internal                    = MeshMergeTestInternal;
    const shared_ptr<Mesh> source     = Internal::makeQuads( 2u, false );
    vector<MeshVertex>     listVertex = source->getCPUView().getVertices();
    for ( uint32 axis = 0; axis < 3u; ++axis )
    {
        listVertex[4]._arrPosition[axis] = listVertex[1]._arrPosition[axis];
        listVertex[5]._arrPosition[axis] = listVertex[0]._arrPosition[axis];
    }
    SW_REQUIRE_TRUE( source->setGeometryWithTangents( std::move( listVertex ), vector<uint32>( source->getIndices() ) ) );
    vector<MeshMorphTarget> listTarget( 1 );
    listTarget[0]._name = hashed_string( "Chest" );
    for ( const uint32 vertexIndex : { 0u, 5u, 4u } )
    {
        listTarget[0]._listDelta.push_back( MeshMorphTarget::Delta{
            vertexIndex, float3{0.0f, 0.0f, 1.0f},
            float3{}
        } );
    }
    SW_REQUIRE_TRUE( source->setMorphTargets( std::move( listTarget ) ) );
    const shared_ptr<Mesh> mesh = MeshAssetFormatTestAccess::makeLoadedCopy( *source );
    SW_REQUIRE_TRUE( mesh != nullptr );

    AppearanceGeometry welded;
    CharacterMeshUtil::makeWeldedGeometry( *mesh, welded );
    FitPartResult fit;
    fit.initialize( mesh->getIndexCount() / 3u, welded.getVertexCount() );
    fit.setTriangleVisible( 0u, false ); // 정점 1 은 이 삼각형만 써서 빠지고, 같은 자리의 정점 4 는 남는다

    const shared_ptr<Mesh> baked = CharacterMeshUtil::createBakedMesh( *mesh, vector_reference<const RigNamedWeight>{}, &welded, &fit );
    SW_REQUIRE_TRUE( baked != nullptr );
    SW_REQUIRE_EQUAL( 7u, baked->getVertexCount() );
    SW_EXPECT_TRUE( baked->getWeldTable()._listVertexToWelded == vector<uint32>( { 0u, 1u, 2u, 3u, 0u, 4u, 5u } ) );
    // 구운 위치에서 새로 만든 표와 같다.
    const MeshWeldTable expected = MeshWeldTable::make( baked->getCPUView().getVertices(), baked->getMorphTargets() );
    SW_EXPECT_TRUE( baked->getWeldTable()._listVertexToWelded == expected._listVertexToWelded );
    SW_EXPECT_TRUE( baked->getWeldTable()._listMorphFirstDelta == expected._listMorphFirstDelta );
}

/**
 * @brief [MeshMergeTest] 구운 용접 번호 표로 모프를 건 형상(`tryMakeMorphedWeldedGeometry`)이 모든 타깃을 편 형상에 같은 가중치를 건 것과 위치 · 노멀 · 번호가 같고, 구운 표가 없는 메시는 거절한다
 * @details 변이: 표의 첫 차이 대신 모든 차이를 더하면 이음매의 형상 정점 0 이 두 번 움직이고, 표가 없을 때 만들어 쓰면 거절하지 않는다.
 */
SW_TEST_CASE( MeshMergeTest, MorphedWeldedGeometryMatchesWeldThenApply )
{
    using Internal                    = MeshMergeTestInternal;
    const shared_ptr<Mesh> source     = Internal::makeQuads( 2u, false );
    vector<MeshVertex>     listVertex = source->getCPUView().getVertices();
    listVertex[4].setPosition( listVertex[0].getPosition() ); // UV 이음매 — 정점은 둘이고 형상 정점은 하나다
    SW_REQUIRE_TRUE( source->setGeometryWithTangents( std::move( listVertex ), vector<uint32>( source->getIndices() ) ) );
    vector<MeshMorphTarget> listTarget( 2 );
    listTarget[0]._name = hashed_string( "Belly" );
    for ( const uint32 vertexIndex : { 0u, 1u, 4u } )
    {
        listTarget[0]._listDelta.push_back( MeshMorphTarget::Delta{
            vertexIndex, float3{0.0f, 0.0f, 2.0f},
            float3{0.0f, 0.5f, 0.0f}
        } );
    }
    listTarget[1]._name = hashed_string( "Chest" );
    listTarget[1]._listDelta.push_back( MeshMorphTarget::Delta{
        2u, float3{ 0.0f, 0.0f, 5.0f },
        float3{}
    } );
    SW_REQUIRE_TRUE( source->setMorphTargets( std::move( listTarget ) ) );
    vector<RigNamedWeight> listWeight( 2 );
    listWeight[0] = RigNamedWeight{ hashed_string( "Belly" ), 0.5f };
    listWeight[1] = RigNamedWeight{ hashed_string( "Chest" ), 0.0f };
    const vector_reference<const RigNamedWeight> listWeightView( listWeight.data(), listWeight.size() );
    AppearanceGeometry                           morphed;
    SW_EXPECT_FALSE( CharacterMeshUtil::tryMakeMorphedWeldedGeometry( *source, listWeightView, morphed ) ); // 코드가 지은 메시는 구운 표가 없다

    const shared_ptr<Mesh> mesh = MeshAssetFormatTestAccess::makeLoadedCopy( *source );
    SW_REQUIRE_TRUE( mesh != nullptr );
    AppearanceGeometry expectedGeometry;
    CharacterMeshUtil::makeWeldedGeometry( *mesh, expectedGeometry );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( expectedGeometry._listMorph.size() ) );
    for ( uint32 vertex = 0; vertex < expectedGeometry.getVertexCount(); ++vertex )
    {
        expectedGeometry._listPosition[vertex] += expectedGeometry._listMorph[0]._listPositionDelta[vertex] * 0.5f;
        const float3 normal                  = expectedGeometry._listNormal[vertex] + expectedGeometry._listMorph[0]._listNormalDelta[vertex] * 0.5f;
        expectedGeometry._listNormal[vertex] = CharacterGeometryUtil::makeUnitOr( normal, float3::UnitY );
    }
    SW_REQUIRE_TRUE( CharacterMeshUtil::tryMakeMorphedWeldedGeometry( *mesh, listWeightView, morphed ) );
    SW_REQUIRE_EQUAL( 7u, morphed.getVertexCount() );

    SW_REQUIRE_EQUAL( expectedGeometry.getVertexCount(), morphed.getVertexCount() );
    SW_REQUIRE_EQUAL( expectedGeometry._listIndex.size(), morphed._listIndex.size() );
    for ( size_t corner = 0; corner < morphed._listIndex.size(); ++corner )
    {
        SW_EXPECT_EQUAL( expectedGeometry._listIndex[corner], morphed._listIndex[corner] );
    }
    for ( uint32 vertex = 0; vertex < morphed.getVertexCount(); ++vertex )
    {
        SW_EXPECT_TRUE( Memory::compare( &expectedGeometry._listPosition[vertex], &morphed._listPosition[vertex], sizeof( float3 ) ) == 0 );
        SW_EXPECT_TRUE( Memory::compare( &expectedGeometry._listNormal[vertex], &morphed._listNormal[vertex], sizeof( float3 ) ) == 0 );
    }
    SW_EXPECT_NEAR( 1.0f, morphed._listPosition[0]._z, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, morphed._listPosition[1]._z, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, morphed._listPosition[2]._z, 1e-6f ); // 가중치 0 인 타깃은 걸지 않는다
}

/**
 * @brief [MeshMergeTest] 용접 번호 표가 위치가 같은 정점을 한 번호로 잇고 번호를 처음 나온 순서로 매기며, 형상의 정점 · 인덱스가 그 표를 따르는지 검증
 */
SW_TEST_CASE( MeshMergeTest, WeldMapNumbersPositionsInFirstSeenOrder )
{
    using Internal                 = MeshMergeTestInternal;
    const shared_ptr<Mesh> source  = Internal::makeQuads( 2u, false );
    vector<MeshVertex>     listVertex = source->getCPUView().getVertices();
    // 뒤 사각형의 앞 두 정점을 앞 사각형의 정점 1 · 0 자리에 놓는다(UV 이음매처럼 정점은 둘이고 위치는 하나다).
    for ( uint32 axis = 0; axis < 3u; ++axis )
    {
        listVertex[4]._arrPosition[axis] = listVertex[1]._arrPosition[axis];
        listVertex[5]._arrPosition[axis] = listVertex[0]._arrPosition[axis];
    }
    SW_REQUIRE_TRUE( source->setGeometryWithTangents( std::move( listVertex ), vector<uint32>( source->getIndices() ) ) );

    const shared_ptr<Mesh> mesh = MeshAssetFormatTestAccess::makeLoadedCopy( *source );
    SW_REQUIRE_TRUE( mesh != nullptr );
    SW_EXPECT_TRUE( mesh->getWeldTable()._listVertexToWelded == vector<uint32>( { 0u, 1u, 2u, 3u, 1u, 0u, 4u, 5u } ) );
    AppearanceGeometry geometry;
    SW_REQUIRE_TRUE( CharacterMeshUtil::tryMakeMorphedWeldedGeometry( *mesh, vector_reference<const RigNamedWeight>{}, geometry ) );
    SW_REQUIRE_EQUAL( 6u, geometry.getVertexCount() );
    SW_EXPECT_TRUE( geometry._listIndex == vector<uint32>( { 0u, 1u, 2u, 0u, 2u, 3u, 1u, 0u, 4u, 1u, 4u, 5u } ) );
    SW_EXPECT_NEAR( 6.0f, geometry._listPosition[4]._x, 1e-6f ); // 메시 정점 6

    // 이은 형상은 구운 표가 있으면 그것을, 없으면 그 자리에서 지은 표를 쓴다 — 둘이 같다.
    SW_REQUIRE_TRUE( source->getWeldTable()._listVertexToWelded.empty() );
    AppearanceGeometry fromBakedTable;
    AppearanceGeometry fromBuiltTable;
    CharacterMeshUtil::makeWeldedGeometry( *mesh, fromBakedTable );
    CharacterMeshUtil::makeWeldedGeometry( *source, fromBuiltTable );
    SW_EXPECT_TRUE( fromBakedTable._listIndex == fromBuiltTable._listIndex );
    SW_REQUIRE_EQUAL( fromBuiltTable.getVertexCount(), fromBakedTable.getVertexCount() );
    SW_EXPECT_TRUE( Memory::compare( fromBuiltTable._listPosition.data(), fromBakedTable._listPosition.data(), fromBuiltTable._listPosition.size() * sizeof( float3 ) ) == 0 );
}

SW_TEST_FILE_END()
