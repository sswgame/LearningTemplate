// ModelImportGeometry — 임포트 메시를 고유 정점 + 인덱스로 만들기: 노멀이 있는 원본 정점은 한 번만 싣고, 노멀이 없는 정점은 삼각형마다 나눠 면 노멀을 준다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Base/Asset/ModelImport/ModelImportGeometry.h"
#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestModelImportGeometry )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ModelImportGeometryTestAccess @brief `ModelImportGeometry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelImportGeometryTestAccess
    {
        static constexpr const utf8* kAppendPrimitiveTriangles = "appendPrimitiveTriangles";

        template <typename... Args>
        static decltype( auto ) appendPrimitiveTriangles( Args&&... args )
        {
            return test::ReflectedMethod<bool( const cgltf_primitive&, const cgltf_mesh*, const float32 ( & )[ModelImportUtil::kMatrixFloatCount], uint32, cgltf_size, ModelImportUtil::ImportMesh& )>::callStatic<ModelImportGeometry>( kAppendPrimitiveTriangles, std::forward<Args>( args )... );
        }
    };

    /** @brief 정점 넷(사각형)을 삼각형 둘이 나눠 쓰는 원본입니다. 정점 3 만 노멀이 없고, 모프 타깃 하나가 정점 2 만 옮깁니다. */
    ModelImportUtil::ImportMesh makeQuad()
    {
        ModelImportUtil::ImportMesh mesh;
        const float3                arrPosition[4] = {
            float3{0.0f, 0.0f, 0.0f},
            float3{1.0f, 0.0f, 0.0f},
            float3{1.0f, 0.0f, 1.0f},
            float3{0.0f, 0.0f, 1.0f}
        };
        for ( uint32 index = 0; index < 4; ++index )
        {
            ModelImportUtil::ImportVertex vertex;
            vertex._position   = arrPosition[index];
            vertex._normal     = float3::UnitY;
            vertex._bHasNormal = index != 3;
            mesh._listVertex.push_back( vertex );
        }
        mesh._listIndex = vector<uint32>{ 0, 2, 1, 0, 3, 2 };
        mesh._listMorphName.push_back( hashed_string( "Lift" ) );
        mesh._listMorphPosition.push_back( vector<float3>{
            float3{},
            float3{},
            float3{ 0.0f, 1.0f, 0.0f },
            float3{}
        } );
        mesh._listMorphNormal.push_back( vector<float3>( 4, float3{} ) );
        return mesh;
    }
} // namespace

/**
 * @brief [ModelImportGeometryTest] 노멀이 있는 원본 정점은 처음 쓰인 순서로 한 번씩 실리고 노멀이 없는 정점(3)은 쓰인 삼각형마다 나뉘는지, 모프 차이가 원본 정점을 따르는지 검증
 */
SW_TEST_CASE( ModelImportGeometryTest, SharesVerticesWithNormalsInFirstUseOrder )
{
    const ModelImportUtil::ImportMesh source = makeQuad();
    MeshAssetData                     data;
    ModelImportGeometry::makeMeshDataInOrder( source, 0, data );
    // 삼각형 (0, 2, 1) → 정점 0 · 1 · 2 가 원본 0 · 2 · 1. 삼각형 (0, 3, 2) → 원본 0 · 2 는 나눠 쓰고 원본 3 은 노멀이 없어 새 정점 3 이다.
    SW_REQUIRE_EQUAL( size_t{ 4 }, data._listVertex.size() );
    SW_EXPECT_TRUE( data._listIndex == ( vector<uint32>{ 0, 1, 2, 0, 3, 1 } ) );
    SW_EXPECT_NEAR( 1.0f, data._listVertex[1]._arrPosition[0], 1e-6f ); // 출력 1 = 원본 2 (1, 0, 1)
    SW_EXPECT_NEAR( 1.0f, data._listVertex[1]._arrPosition[2], 1e-6f );
    // 노멀 없는 정점은 그 삼각형의 면 노멀(+Y — 감김이 위를 본다)을 받는다.
    SW_EXPECT_NEAR( 1.0f, MathUtil::abs( data._listVertex[3]._arrNormal[1] ), 1e-5f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, data._listMorphTarget.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, data._listMorphTarget[0]._listDelta.size() );
    SW_EXPECT_EQUAL( 1u, data._listMorphTarget[0]._listDelta[0]._vertexIndex ); // 원본 2 의 출력 정점
}

/**
 * @brief [ModelImportGeometryTest] glTF URI 가 원본이 든 뿌리 밖(`../` 로 벗어남 · 절대 경로)을 가리키면 풀지 않는지 검증 — 받아 온 원본 한 벌이 디스크의 아무 파일을 공유 원본으로 꺼내지 못한다
 * @details 원본 트리는 `models` 조상의 부모(여기서는 `ModelImportURI`)다. 그 안의 텍스처는 풀리고, 고치기 전에는 밖을 가리킨 세 URI 도 경로로 풀렸다.
 */
SW_TEST_CASE( ModelImportGeometryTest, URIOutsideTheSourceTreeIsRefused )
{
    const AbsolutePath sourcePath = test::TestRunner::makeScratchPath( "ModelImportURI" ).join( "models/hero.gltf" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourcePath, string_view{ "{}" } ).has_value() );
    SW_EXPECT_FALSE( ModelImportUtil::resolveURI( sourcePath, "textures/hero%20diffuse.png" ).empty() );
    SW_EXPECT_FALSE( ModelImportUtil::resolveURI( sourcePath, "../textures/hero.png" ).empty() ); // 이웃 텍스처 원본 폴더(Polyhaven · Quaternius glTF 의 꼴)
    SW_EXPECT_LOG( "ModelImporter.GlTFURIOutsideSourceTree" );
    SW_EXPECT_TRUE( ModelImportUtil::resolveURI( sourcePath, "../../secret.txt" ).empty() );
    SW_EXPECT_TRUE( ModelImportUtil::resolveURI( sourcePath, "..%2F..%2Fsecret.txt" ).empty() );
    SW_EXPECT_TRUE( ModelImportUtil::resolveURI( sourcePath, sourcePath.getParent().getParent().getParent().join( "secret.txt" ).c_str() ).empty() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent().getParent() ).has_value() );
}

/**
 * @brief [ModelImportGeometryTest] 겹치지 않는 파일 이름이 지어 낸 이름과도 겹치지 않는지 검증 — 원본의 `a` · `a` · `a_1` 이 `a_1` 둘이 되면 한 파일을 두 결과가 덮는다
 */
SW_TEST_CASE( ModelImportGeometryTest, UniqueStemsAvoidGeneratedNames )
{
    unordered_set<string> uniqueUsedStem;
    SW_EXPECT_EQUAL( string( "a" ), ModelImportUtil::makeUniqueStem( "a", uniqueUsedStem ) );
    SW_EXPECT_EQUAL( string( "a_1" ), ModelImportUtil::makeUniqueStem( "a", uniqueUsedStem ) );
    SW_EXPECT_EQUAL( string( "a_1_1" ), ModelImportUtil::makeUniqueStem( "a_1", uniqueUsedStem ) );
    SW_EXPECT_EQUAL( string( "a_2" ), ModelImportUtil::makeUniqueStem( "a", uniqueUsedStem ) );
    SW_EXPECT_EQUAL( string( "B" ), ModelImportUtil::makeUniqueStem( "B", uniqueUsedStem ) );
    SW_EXPECT_EQUAL( string( "b_1" ), ModelImportUtil::makeUniqueStem( "b", uniqueUsedStem ) ); // 대소문자만 다르면 Windows 에서 한 파일이다
}

/**
 * @brief [ModelImportGeometryTest] 모프 노멀 차이는 노드 스케일에 끌려 줄거나 늘지 않고(균등 스케일), 회전은 노멀처럼 따른다
 * @details 위치 차이처럼 3x3 만 곱하면 스케일 0.01 노드의 노멀 차이가 0.01 배가 되어 모프가 음영을 거의 바꾸지 못한다.
 */
SW_TEST_CASE( ModelImportGeometryTest, MorphNormalDeltaIgnoresUniformScale )
{
    const float32 arrScaled[16]{ 0.01f, 0.0f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0.0f, 0.01f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
    const float3  scaled = ModelImportGeometry::transformNormal( arrScaled, float3{ 0.0f, 0.5f, 0.0f }, ModelImportGeometry::NormalVector::Delta );
    SW_EXPECT_NEAR( 0.5f, scaled._y, 1e-4f );
    // Z 축 90 도 회전: X 가 Y 가 된다.
    const float32 arrRotated[16]{ 0.0f, 1.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
    const float3  rotated = ModelImportGeometry::transformNormal( arrRotated, float3{ 0.25f, 0.0f, 0.0f }, ModelImportGeometry::NormalVector::Delta );
    SW_EXPECT_NEAR( 0.25f, rotated._y, 1e-5f );
    SW_EXPECT_NEAR( 0.0f, rotated._x, 1e-5f );
}

/**
 * @brief [ModelImportGeometryTest] 프리미티브 정점 밖을 가리키는 인덱스가 있으면 삼각형을 버리고 이어 가지 않고 실패하는지 검증
 * @details 앞 프리미티브 정점 셋 뒤에 정점 셋인 프리미티브를 더한다. 인덱스 0xFFFFFFFF 는 기준 정점 3 에 더해 uint32 로 감기면 앞 프리미티브의 정점 2 가 된다.
 */
SW_TEST_CASE( ModelImportGeometryTest, OutOfRangeIndexFailsThePrimitive )
{
    uint32            arrIndex[6] = { 0, 1, 2, 0, 1, 0xFFFFFFFFu };
    cgltf_buffer      buffer{};
    cgltf_buffer_view view{};
    cgltf_accessor    indices{};
    buffer.data            = arrIndex;
    buffer.size            = sizeof( arrIndex );
    view.buffer            = &buffer;
    view.size              = sizeof( arrIndex );
    indices.component_type = cgltf_component_type_r_32u;
    indices.type           = cgltf_type_scalar;
    indices.count          = 3;
    indices.stride         = sizeof( uint32 );
    indices.buffer_view    = &view;
    cgltf_primitive primitive{};
    primitive.type    = cgltf_primitive_type_triangles;
    primitive.indices = &indices;
    const float32 arrWorld[16]{ 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };

    ModelImportUtil::ImportMesh mesh;
    mesh._listVertex.resize( 6 );
    SW_REQUIRE_TRUE( ModelImportGeometryTestAccess::appendPrimitiveTriangles( primitive, nullptr, arrWorld, 3, 3, mesh ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, mesh._listIndex.size() );

    view.size      = sizeof( arrIndex ) - sizeof( uint32 ) * 3;
    buffer.data    = &arrIndex[3];
    SW_EXPECT_LOG( "ModelImporter.GlTFIndexOutOfRange" );
    SW_EXPECT_FALSE( ModelImportGeometryTestAccess::appendPrimitiveTriangles( primitive, nullptr, arrWorld, 3, 3, mesh ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, mesh._listIndex.size() ); // 앞 삼각형만 남고 감긴 삼각형은 더하지 않았다
}

SW_TEST_FILE_END()
