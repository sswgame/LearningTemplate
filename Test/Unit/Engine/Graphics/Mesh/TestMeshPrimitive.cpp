// MeshPrimitiveTest — PrimitiveMeshBuilder 이 만드는 기본 도형의 공유 · 경계 반지름 · 위상 · 노멀 · UV · 탄젠트 · 정점 색. 디바이스 없음(nogpu).
#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Graphics/RHI/RHIFormat.h"
#include "Engine/Graphics/RHI/RHIHandle.h"

#include "Framework/TestCaseRegistration.h"

namespace
{
    /** @brief 메시의 삼각형을 인덱스 순서로 푼 모서리 정점입니다(셋이 삼각형 하나). 도형은 정점을 나눠 쓰므로 삼각형은 인덱스로 읽는다. */
    sw::vector<sw::MeshVertex> makeCornerVertices( const sw::Mesh& mesh )
    {
        sw::vector<sw::MeshVertex> listCorner;
        listCorner.reserve( mesh.getIndexCount() );
        for ( const uint32 index : mesh.getIndices() )
        {
            listCorner.push_back( mesh.getCPUView().getVertices()[index] );
        }
        return listCorner;
    }
} // namespace

/**
 * @brief [MeshPrimitiveTest] 같은 id 는 같은 메시 객체를 돌려주고, create 는 매번 새로 만드는지 검증
 *
 * @details 배치 키가 메시 포인터라, 씬에서 온 컴포넌트가 저마다 제 Mesh 를 만들면 같은 큐브
 *          8000 개가 배치 8000 개로 갈린다(GPU 정점 버퍼도 8000 벌). 벤치는 메시 하나를 나눠 쓰므로
 *          벤치로는 이것이 보이지 않는다.
 *
 *          `createPrimitive` 가 매번 새로 만드는 성질도 같이 지킨다 — 벤치가 그것으로 도형 변종을
 *          갈라 배치를 일부러 나눈다(`BenchScene`).
 */
SW_TEST_CASE( MeshPrimitiveTest, AcquireSharesOneMeshPerIDWhileCreateMakesNew )
{
    // 1. 같은 id -> 같은 객체.
    sw::shared_ptr<sw::Mesh> sharedA = sw::PrimitiveMeshBuilder::acquirePrimitive( "Cube" );
    sw::shared_ptr<sw::Mesh> sharedB = sw::PrimitiveMeshBuilder::acquirePrimitive( "Cube" );
    SW_REQUIRE_TRUE( sharedA != nullptr );
    SW_EXPECT_TRUE( sharedA.get() == sharedB.get() );

    // 2. 다른 도형은 다른 자리다.
    sw::shared_ptr<sw::Mesh> quad = sw::PrimitiveMeshBuilder::acquirePrimitive( "Quad" );
    SW_REQUIRE_TRUE( quad != nullptr );
    SW_EXPECT_TRUE( quad.get() != sharedA.get() );

    // 3. 이름은 철자 그대로만 받는다 — 별칭(`Rect`)과 대소문자가 다른 이름(`cube`)은 모르는 id 다(같은 기하를 여러 철자로 적지 않게).
    SW_EXPECT_TRUE( sw::PrimitiveMeshBuilder::acquirePrimitive( "Rect" ) == nullptr );
    SW_EXPECT_TRUE( sw::PrimitiveMeshBuilder::acquirePrimitive( "cube" ) == nullptr );

    // 4. create 는 매번 새로 만든다 — 벤치가 이 성질로 배치를 나눈다.
    sw::shared_ptr<sw::Mesh> freshA = sw::PrimitiveMeshBuilder::createPrimitive( "Cube" );
    sw::shared_ptr<sw::Mesh> freshB = sw::PrimitiveMeshBuilder::createPrimitive( "Cube" );
    SW_REQUIRE_TRUE( freshA != nullptr && freshB != nullptr );
    SW_EXPECT_TRUE( freshA.get() != freshB.get() );
    SW_EXPECT_TRUE( freshA.get() != sharedA.get() );

    // 5. 공유본과 새로 만든 것의 기하는 같아야 한다.
    SW_EXPECT_EQUAL( freshA->getCPUView().getVertices().size(), sharedA->getCPUView().getVertices().size() );

    // 6. 모르는 id 는 둘 다 nullptr.
    SW_EXPECT_TRUE( sw::PrimitiveMeshBuilder::acquirePrimitive( "NoSuchShape" ) == nullptr );
}

/**
 * @brief [MeshPrimitiveTest] 메시는 자기 경계 반지름(가장 먼 정점)을 안다 — 메시 컴포넌트의 경계는 오브젝트가 있어야 해서 보지 않는다
 * @details `setVertices` 가 경계 반지름을 구하고, 컴포넌트는 적어 둔 값과 그것 중 큰 쪽을 쓴다. 모든 도형이 단위 상자의 반지름(0.866)을 쓰면
 *          그보다 큰 도형(캡슐 끝 · 평면)이 화면 가장자리에서 보이는데도 GPU 컬링에 잘린다.
 */
SW_TEST_CASE( MeshPrimitiveTest, MeshBoundsCoverEveryVertexOfEveryPrimitive )
{
    for ( const utf8* pMeshID : { "Cube", "Sphere", "Cylinder", "Capsule", "Plane", "PlaneDense", "Quad", "Cone" } )
    {
        const sw::shared_ptr<sw::Mesh> mesh = sw::PrimitiveMeshBuilder::acquirePrimitive( pMeshID );
        SW_REQUIRE_NOT_NULL( mesh );
        float32 farthest = 0.0f;
        for ( const sw::MeshVertex& vertex : mesh->getCPUView().getVertices() )
        {
            const sw::float3 position( vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2] );
            farthest = sw::MathUtil::max( farthest, position.getLength() );
        }
        SW_EXPECT_NEAR( farthest, mesh->getBoundingRadius(), 1e-4f );
    }
}

/**
 * @brief [MeshPrimitiveTest] 내장 도형이 닫혀 있고 바깥을 향하는지 (GPU 불필요).
 * @details 감김이 뒤집힌 메시는 화면에서 그냥 사라진다(후면 컬링). 그림으로는 "안 그려진다" 로만
 *          보여서 렌더러 버그로 오인하기 쉬우므로, 기하 자체를 CPU 에서 본다. 원점 중심 볼록 도형이면
 *          각 삼각형의 면 법선이 그 삼각형 중심과 같은 쪽을 향해야 한다(dot > 0).
 */
SW_TEST_CASE( MeshPrimitiveTest, PrimitivesAreClosedAndOutwardFacing )
{
    struct PrimitiveCase
    {
        const utf8* _pID;
        float32     _maxRadius; ///< 원점에서 가장 먼 정점까지의 허용 거리
    };
    // 큐브는 대각선이 가장 멀다(0.5 * sqrt(3)). 곡면은 반지름 0.5, 캡슐만 원통부 때문에 더 길다.
    const PrimitiveCase arrCase[] = {
        {    "Cube", 0.8661f},
        {  "Sphere", 0.5001f},
        {"Cylinder", 0.7072f},
        { "Capsule", 1.0001f},
        {    "Cone", 0.7072f},
    };

    for ( const PrimitiveCase& testCase : arrCase )
    {
        sw::shared_ptr<sw::Mesh> mesh = sw::PrimitiveMeshBuilder::createPrimitive( testCase._pID );
        SW_EXPECT_TRUE_MSG( mesh != nullptr, testCase._pID );
        SW_REQUIRE_TRUE( mesh != nullptr );

        const sw::vector<sw::MeshVertex> listVertex = makeCornerVertices( *mesh );
        SW_EXPECT_TRUE_MSG( listVertex.empty() == false, testCase._pID );
        SW_REQUIRE_TRUE( listVertex.size() >= 3 );
        SW_EXPECT_TRUE_MSG( ( listVertex.size() % 3 ) == 0, "the index list must hold whole triangles" );

        uint32 inwardCount{ 0 };
        uint32 degenerateCount{ 0 };
        for ( size_t base = 0; base + 2 < listVertex.size(); base += 3 )
        {
            auto toFloat3 = []( const sw::MeshVertex& vertex )
            { return sw::float3{ vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2] }; };

            const sw::float3 a = toFloat3( listVertex[base + 0] );
            const sw::float3 b = toFloat3( listVertex[base + 1] );
            const sw::float3 c = toFloat3( listVertex[base + 2] );

            for ( const sw::float3& point : { a, b, c } )
            {
                SW_EXPECT_TRUE_MSG( point.getLength() <= testCase._maxRadius,
                                    "a vertex lies outside the unit size of the shape" );
            }

            const sw::float3 normal = ( b - a ).cross( c - a );
            if ( normal.getLengthSquared() <= sw::MathUtil::kEpsilon )
            {
                ++degenerateCount;
                continue;
            }
            const sw::float3 centroid = ( a + b + c ) * ( 1.0f / 3.0f );
            if ( normal.dot( centroid ) <= 0.0f )
                ++inwardCount;
        }

        SW_EXPECT_TRUE_MSG( degenerateCount == 0, testCase._pID );
        SW_EXPECT_TRUE_MSG( inwardCount == 0, testCase._pID );
    }
}

/**
 * @brief [MeshPrimitiveTest] 내장 도형의 정점 노멀·UV 가 쓸 만한 값인지 (GPU 불필요).
 * @details 노멀과 UV 는 정점 속성이므로 생성기가 제대로 채웠는지가 유일한 실패 지점이다. 셰이더가 위치로 지어내면
 *          "원점 중심 박스형 단위 도형" 에만 맞아 평면·구·원뿔은 조용히 틀린 빛을 받고 텍스처가 엉뚱하게 붙는다.
 * @note 바깥을 향하는지는 `normal · position >= 0` 으로 본다 — 원점 중심 볼록 도형에서만 성립하는
 *       판정이라 평면은 따로 본다(면이 원점을 지나므로 내적이 0 이다).
 */
SW_TEST_CASE( MeshPrimitiveTest, PrimitiveNormalsAndUvsAreUsable )
{
    const utf8* arrPrimitiveID[] = { "Cube", "Sphere", "Cylinder", "Capsule", "Cone" };

    for ( const utf8* pID : arrPrimitiveID )
    {
        sw::shared_ptr<sw::Mesh> mesh = sw::PrimitiveMeshBuilder::createPrimitive( pID );
        SW_REQUIRE_TRUE( mesh != nullptr );
        const sw::vector<sw::MeshVertex>& listVertex = mesh->getCPUView().getVertices();
        SW_REQUIRE_TRUE( listVertex.size() >= 3 );

        uint32 badLengthCount = 0;
        uint32 inwardCount    = 0;
        uint32 badUVCount     = 0;
        for ( const sw::MeshVertex& vertex : listVertex )
        {
            const sw::float3 normal{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2] };
            const sw::float3 position{ vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2] };

            // 정규화되어 있지 않으면 조명이 도형마다 다른 밝기를 받는다 — 셰이더가 다시 정규화해 주더라도
            // 0 벡터는 살릴 수 없다(그 정점만 까맣게 죽는다).
            if ( sw::MathUtil::abs( normal.getLength() - 1.0f ) > 0.001f )
                ++badLengthCount;
            // 안쪽을 향하는 노멀은 빛을 반대로 받는다 — 그림에서는 "저 면만 어둡다" 로만 보인다.
            if ( normal.dot( position ) < -0.001f )
                ++inwardCount;
            const bool bBadUV = vertex._arrUV[0] < -0.001f || vertex._arrUV[0] > 1.001f || vertex._arrUV[1] < -0.001f ||
                                vertex._arrUV[1] > 1.001f;
            if ( bBadUV )
                ++badUVCount;
        }

        SW_EXPECT_TRUE_MSG( badLengthCount == 0, "vertex normals are not normalized" );
        SW_EXPECT_TRUE_MSG( inwardCount == 0, "vertex normals point inward" );
        SW_EXPECT_TRUE_MSG( badUVCount == 0, "UVs are outside 0..1" );

        // 곡면은 면마다 노멀이 달라야 한다 — 전부 같으면 평면 음영으로 되돌아간 것이다.
        if ( sw::StringUtil::equals( pID, "Sphere", sw::TextCase::IgnoreCase ) )
        {
            bool bFoundDifferent = false;
            for ( const sw::MeshVertex& vertex : listVertex )
            {
                if ( sw::MathUtil::abs( vertex._arrNormal[0] - listVertex[0]._arrNormal[0] ) > 0.01f )
                {
                    bFoundDifferent = true;
                    break;
                }
            }
            SW_EXPECT_TRUE_MSG( bFoundDifferent, "every sphere normal is the same - flat shading instead of smooth" );
        }
    }

    // 바닥 평면은 면이 원점을 지나므로 위 판정이 안 맞는다 — 노멀이 +Y 인지 직접 본다.
    // 이것이 틀리면 바닥이 옆을 보는 것처럼 칠해진다(정점 노멀이 없던 시절의 그 증상이다).
    sw::shared_ptr<sw::Mesh> plane = sw::PrimitiveMeshBuilder::createPrimitive( "Plane" );
    SW_REQUIRE_TRUE( plane != nullptr );
    const sw::vector<sw::MeshVertex>& listPlaneVertex = plane->getCPUView().getVertices();
    SW_REQUIRE_FALSE( listPlaneVertex.empty() );
    uint32 notUpCount = 0;
    for ( const sw::MeshVertex& vertex : listPlaneVertex )
    {
        if ( vertex._arrNormal[1] < 0.999f )
            ++notUpCount;
    }
    SW_EXPECT_TRUE_MSG( notUpCount == 0, "the floor plane normal is not +Y" );
}

/**
 * @brief [MeshPrimitiveTest] 정점 탄젠트는 길이 1 이고 노멀에 수직이며 부호가 ±1 이다. 평면의 탄젠트는 u 가 느는 쪽(dP/du)이다
 * @details 탄젠트는 `Mesh::setVertices` 가 구한다 — 도형 생성기는 채우지 않는다. 0 탄젠트로 그려지면 노멀 맵이 노멀을 0 으로 만들어 그 면이 까맣다.
 *          바이탄젠트(cross( N, T ) × w)는 v 가 줄어드는 쪽이다(v 는 위가 0 — glTF 노멀 맵의 초록이 위).
 */
SW_TEST_CASE( MeshPrimitiveTest, PrimitiveTangentsAreOrthonormalToNormals )
{
    const utf8* arrPrimitiveID[] = { "Cube", "Plane", "Sphere", "Cylinder", "Capsule", "Cone", "Sprite" };
    for ( const utf8* pID : arrPrimitiveID )
    {
        sw::shared_ptr<sw::Mesh> mesh = sw::PrimitiveMeshBuilder::createPrimitive( pID );
        SW_REQUIRE_TRUE( mesh != nullptr );
        uint32 badCount = 0;
        for ( const sw::MeshVertex& vertex : mesh->getCPUView().getVertices() )
        {
            const sw::float3 normal{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2] };
            const sw::float3 tangent{ vertex._arrTangent[0], vertex._arrTangent[1], vertex._arrTangent[2] };
            const bool       bUnit       = sw::MathUtil::abs( tangent.getLength() - 1.0f ) <= 0.001f;
            const bool       bOrthogonal = sw::MathUtil::abs( tangent.dot( normal ) ) <= 0.001f;
            const bool       bSign       = sw::MathUtil::abs( vertex._arrTangent[3] ) == ( vertex.isOnSeam() ? sw::MeshVertex::makeSeamTangentW( 1.0f, vertex.getSeamEdgeMask() ) : 1.0f );
            const bool       bValid      = bUnit && bOrthogonal && bSign;
            if ( bValid == false )
                ++badCount;
        }
        SW_EXPECT_TRUE_MSG( badCount == 0, pID );
    }

    // 이음매 표시: 평면은 이음매가 없고, 면마다 노멀이 갈린 큐브의 정점은 모두 이음매다.
    const sw::shared_ptr<sw::Mesh> flatPlane = sw::PrimitiveMeshBuilder::createPrimitive( "Plane" ); // 도는 동안 메시가 산다(범위 for 의 임시 값은 첫 바퀴 전에 사라진다)
    for ( const sw::MeshVertex& vertex : flatPlane->getCPUView().getVertices() )
    {
        SW_EXPECT_FALSE( vertex.isOnSeam() );
    }
    const sw::shared_ptr<sw::Mesh>    cube           = sw::PrimitiveMeshBuilder::createPrimitive( "Cube" );
    const sw::vector<sw::MeshVertex>& listCubeVertex = cube->getCPUView().getVertices();
    const sw::vector<uint32>&         listCubeIndex  = cube->getIndices();
    for ( const sw::MeshVertex& vertex : listCubeVertex )
    {
        SW_EXPECT_TRUE( vertex.isOnSeam() );
    }
    // 이음매 변: 큐브의 모서리(길이 1)만 이음매다 — 면의 대각선은 두 끝이 이음매여도 아니다.
    uint32 wrongEdgeCount = 0;
    for ( size_t corner = 0; corner < listCubeIndex.size(); ++corner )
    {
        const size_t          next = corner % 3 == 2 ? corner - 2 : corner + 1;
        const sw::MeshVertex& from = listCubeVertex[listCubeIndex[corner]];
        const sw::MeshVertex& to   = listCubeVertex[listCubeIndex[next]];
        const sw::float3      edge{ to._arrPosition[0] - from._arrPosition[0], to._arrPosition[1] - from._arrPosition[1], to._arrPosition[2] - from._arrPosition[2] };
        const bool            bCubeEdge = edge.getLength() < 1.2f;
        if ( sw::MeshVertex::isSeamEdge( from, to ) != bCubeEdge )
            ++wrongEdgeCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongEdgeCount );

    // 평면(XZ, 노멀 +Y): 탄젠트가 위치의 u 기울기 방향이고, 바이탄젠트가 v 가 줄어드는 쪽이다.
    sw::shared_ptr<sw::Mesh> plane = sw::PrimitiveMeshBuilder::createPrimitive( "Plane" );
    SW_REQUIRE_TRUE( plane != nullptr );
    const sw::vector<sw::MeshVertex> listVertex = makeCornerVertices( *plane );
    SW_REQUIRE_TRUE( listVertex.size() >= 3 );
    const sw::MeshVertex& vertex0 = listVertex[0];
    const sw::MeshVertex& vertex1 = listVertex[1];
    const sw::MeshVertex& vertex2 = listVertex[2];
    const sw::float3      edge1{ vertex1._arrPosition[0] - vertex0._arrPosition[0], vertex1._arrPosition[1] - vertex0._arrPosition[1], vertex1._arrPosition[2] - vertex0._arrPosition[2] };
    const sw::float3      edge2{ vertex2._arrPosition[0] - vertex0._arrPosition[0], vertex2._arrPosition[1] - vertex0._arrPosition[1], vertex2._arrPosition[2] - vertex0._arrPosition[2] };
    const float32         du1         = vertex1._arrUV[0] - vertex0._arrUV[0];
    const float32         dv1         = vertex1._arrUV[1] - vertex0._arrUV[1];
    const float32         du2         = vertex2._arrUV[0] - vertex0._arrUV[0];
    const float32         dv2         = vertex2._arrUV[1] - vertex0._arrUV[1];
    const float32         determinant = du1 * dv2 - du2 * dv1;
    SW_REQUIRE_TRUE( determinant != 0.0f );
    const sw::float3 expectedTangent   = ( ( edge1 * dv2 - edge2 * dv1 ) / determinant ).normalize();
    const sw::float3 expectedBitangent = ( ( edge1 * du2 - edge2 * du1 ) / determinant ).normalize();
    const sw::float3 normal{ vertex0._arrNormal[0], vertex0._arrNormal[1], vertex0._arrNormal[2] };
    const sw::float3 tangent{ vertex0._arrTangent[0], vertex0._arrTangent[1], vertex0._arrTangent[2] };
    const sw::float3 bitangent = normal.cross( tangent ) * vertex0._arrTangent[3];
    SW_EXPECT_NEAR( 1.0f, tangent.dot( expectedTangent ), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, bitangent.dot( expectedBitangent ), 1e-4f );
}

/**
 * @brief [MeshPrimitiveTest] 스프라이트 사각형은 양면이고, 어느 면이든 그 면을 보는 카메라의 화면 오른쪽으로 u 가 는다(글자가 뒤집히지 않는다)
 * @details 3D 쿼드(+Z 한 면, u 가 +X 로 는다)를 쓰면 그 면은 -Z 를 보는 카메라에서만 보이는데 그 카메라의 화면 오른쪽은 -X 라 모든 스프라이트가
 *          좌우로 뒤집히고(데미지 숫자 "123" 이 거울 글자가 된다), +Z 를 보는 2D 카메라에서는 후면 컬링으로 사라진다.
 *          카메라는 +Z 를 볼 때 화면 오른쪽이 +X 이고(왼손 좌표계, `CameraComponent::getViewMatrix`), -Z 를 볼 때는 -X 다. 면의 노멀이 -Z 면
 *          +Z 를 보는 카메라가 그 면을 본다. 그래서 노멀 -Z 면은 u 가 +X 로, 노멀 +Z 면은 u 가 -X 로 늘어야 한다. v 는 두 면 모두 위가 0 이다.
 *          감김은 엔진의 앞면 규약((b - a) x (c - a) 가 노멀)을 따라야 컬링이 맞는 면을 남긴다.
 */
SW_TEST_CASE( MeshPrimitiveTest, SpriteQuadReadsTheSameFromBothSides )
{
    sw::shared_ptr<sw::Mesh> sprite = sw::PrimitiveMeshBuilder::createPrimitive( "Sprite" );
    SW_REQUIRE_NOT_NULL( sprite.get() );
    sw::shared_ptr<sw::Mesh> sharedSprite = sw::PrimitiveMeshBuilder::acquirePrimitive( "Sprite" );
    SW_EXPECT_TRUE( sharedSprite != nullptr && sharedSprite == sw::PrimitiveMeshBuilder::acquirePrimitive( "Sprite" ) );
    SW_EXPECT_TRUE( sw::PrimitiveMeshBuilder::acquirePrimitive( "sprite" ) == nullptr ); // 철자는 정확히 맞춘다 — 소문자는 다른 이름이다
    const sw::vector<sw::MeshVertex> listVertex = makeCornerVertices( *sprite );
    SW_REQUIRE_EQUAL( 12u, static_cast<uint32>( listVertex.size() ) );

    uint32 frontCount{ 0 };
    uint32 backCount{ 0 };
    for ( size_t base = 0; base + 2 < listVertex.size(); base += 3 )
    {
        const sw::MeshVertex& vertexA = listVertex[base + 0];
        const sw::MeshVertex& vertexB = listVertex[base + 1];
        const sw::MeshVertex& vertexC = listVertex[base + 2];
        const sw::float3      positionA{ vertexA._arrPosition[0], vertexA._arrPosition[1], vertexA._arrPosition[2] };
        const sw::float3      positionB{ vertexB._arrPosition[0], vertexB._arrPosition[1], vertexB._arrPosition[2] };
        const sw::float3      positionC{ vertexC._arrPosition[0], vertexC._arrPosition[1], vertexC._arrPosition[2] };
        const sw::float3      faceNormal = ( positionB - positionA ).cross( positionC - positionA );
        // 감김의 노멀과 정점 노멀이 같은 쪽이다 — 컬링이 남기는 면이 정점 노멀이 말하는 면이다.
        SW_EXPECT_TRUE( faceNormal._z * vertexA._arrNormal[2] > 0.0f );
        const bool bFront = vertexA._arrNormal[2] < 0.0f;
        if ( bFront )
            ++frontCount;
        else
            ++backCount;

        for ( const sw::MeshVertex* pVertex : { &vertexA, &vertexB, &vertexC } )
        {
            // 화면 오른쪽: 노멀 -Z 면(+Z 를 보는 카메라)은 +X, 노멀 +Z 면(-Z 를 보는 카메라)은 -X.
            const float32 screenRight = bFront ? pVertex->_arrPosition[0] : -pVertex->_arrPosition[0];
            SW_EXPECT_NEAR( screenRight + 0.5f, pVertex->_arrUV[0], 1e-6f );
            SW_EXPECT_NEAR( 0.5f - pVertex->_arrPosition[1], pVertex->_arrUV[1], 1e-6f );
        }
    }
    SW_EXPECT_EQUAL( 2u, frontCount );
    SW_EXPECT_EQUAL( 2u, backCount );
}

/**
 * @brief [MeshPrimitiveTest] 이름으로 받는 내장 도형(게임 · 씬 · 에디터)은 정점 색이 흰색이고, 검증 색은 따로 고를 때만 온다
 * @details 셰이더는 정점 색에 머티리얼 색을 곱한다. 생성기의 검증 색(큐브의 면별 색 · 곡면의 노멀 음영 · 평면의 바둑판)이 게임으로 새면
 *          회색으로 칠한 벽이 면마다 초록 · 주황으로 그려진다(사격장의 벽이 그랬다).
 */
SW_TEST_CASE( MeshPrimitiveTest, NamedPrimitivesAreWhiteUnlessDiagnosticIsAsked )
{
    const utf8* const arrID[] = { "Cube", "Quad", "Sprite", "Plane", "PlaneDense", "Sphere", "Cylinder", "Capsule", "Cone" };
    for ( const utf8* pID : arrID )
    {
        const sw::shared_ptr<sw::Mesh> acquired = sw::PrimitiveMeshBuilder::acquirePrimitive( pID );
        const sw::shared_ptr<sw::Mesh> created  = sw::PrimitiveMeshBuilder::createPrimitive( pID );
        SW_REQUIRE_NOT_NULL( acquired.get() );
        SW_REQUIRE_NOT_NULL( created.get() );
        for ( const sw::Mesh* pMesh : { acquired.get(), created.get() } )
        {
            bool bAllWhite = true;
            for ( const sw::MeshVertex& vertex : pMesh->getCPUView().getVertices() )
            {
                bAllWhite = bAllWhite && vertex._arrColor[0] == 1.0f && vertex._arrColor[1] == 1.0f && vertex._arrColor[2] == 1.0f && vertex._arrColor[3] == 1.0f;
            }
            sw::fixed_string<sw::constant::buffer::kMax256> message;
            sw::formatstring( message.data(), message.capacity(), "vertex colors are not white: %#", pID );
            SW_EXPECT_TRUE_MSG( bAllWhite, message );
        }
    }

    // 검증 색을 고르면 큐브의 면이 서로 다른 색이다(벤치 · 렌더 테스트가 면을 가려 본다).
    const sw::shared_ptr<sw::Mesh> diagnostic = sw::PrimitiveMeshBuilder::createPrimitive( "Cube", sw::PrimitiveVertexColor::Diagnostic );
    SW_REQUIRE_NOT_NULL( diagnostic.get() );
    const sw::vector<sw::MeshVertex> listVertex = makeCornerVertices( *diagnostic ); // 모서리 0 · 6 은 다른 면이다
    SW_REQUIRE_TRUE( listVertex.size() >= 12u );
    SW_EXPECT_TRUE( listVertex[0]._arrColor[0] != listVertex[6]._arrColor[0] || listVertex[0]._arrColor[1] != listVertex[6]._arrColor[1] ||
                    listVertex[0]._arrColor[2] != listVertex[6]._arrColor[2] );
}

/**
 * @brief [MeshPrimitiveTest] 촘촘한 바닥 평면(PlaneDense)은 평면과 같은 한 변 1 의 +Y 면이고, 정점 간격이 1 / kDensePlaneSegmentCount 다
 * @details 표면 변형 층(`surface_deform.hlsl`)은 정점을 내려 자국을 그린다 — 정점이 성기면 발자국이 칸 사이로 빠져 보이지 않는다.
 */
SW_TEST_CASE( MeshPrimitiveTest, DensePlaneIsAFinelySplitFloor )
{
    const sw::shared_ptr<sw::Mesh> dense = sw::PrimitiveMeshBuilder::createPrimitive( "PlaneDense" );
    SW_REQUIRE_NOT_NULL( dense.get() );
    const float32 step    = 1.0f / static_cast<float32>( sw::PrimitiveMeshBuilder::kDensePlaneSegmentCount );
    float32       minX    = 1.0f;
    float32       maxX    = -1.0f;
    uint32        notUp   = 0;
    uint32        offGrid = 0;
    for ( const sw::MeshVertex& vertex : dense->getCPUView().getVertices() )
    {
        minX = sw::MathUtil::min( minX, vertex._arrPosition[0] );
        maxX = sw::MathUtil::max( maxX, vertex._arrPosition[0] );
        notUp += vertex._arrNormal[1] < 0.999f || sw::MathUtil::abs( vertex._arrPosition[1] ) > 1e-6f ? 1u : 0u;
        const float32 cells = ( vertex._arrPosition[0] + 0.5f ) / step;
        offGrid += sw::MathUtil::abs( cells - sw::MathUtil::round( cells ) ) > 1e-3f ? 1u : 0u;
    }
    SW_EXPECT_NEAR( -0.5f, minX, 1e-5f );
    SW_EXPECT_NEAR( 0.5f, maxX, 1e-5f );
    SW_EXPECT_EQUAL( 0u, notUp );
    SW_EXPECT_EQUAL( 0u, offGrid );
}

/**
 * @brief [MeshPrimitiveTest] 메시 칸(`AssetRef<MeshAssetFormat>`)은 메시 종류의 내장 이름을 받고 그 이름은 모두 만들 수 있는 도형이다 — 다른 철자 · 모르는 이름은 폴백 없이 로드 오류다
 * @details 내장 이름 표는 메시 종류(`MeshAssetFormat::kArrBuiltinName`) 한 벌이고 `PrimitiveMeshBuilder` 이 같은 표로 만든다. 머티리얼 칸은 내장 이름이 없어, 빈 이름의 옛 철자 `None`
 *          (`hashed_string` 이 빈 이름을 그렇게 썼다)도 머티리얼이 아니라 로드 오류다.
 */
SW_TEST_CASE( MeshPrimitiveTest, MeshReferenceTakesBuiltinShapesOnly )
{
    for ( const sw::string_view name : sw::MeshAssetFormat::kArrBuiltinName )
    {
        sw::AssetRef<sw::MeshAssetFormat> mesh;
        mesh = name;
        sw::fixed_string<sw::constant::buffer::kMax256> message;
        sw::formatstring( message.data(), message.capacity(), "built-in mesh name is not taken: %#", name );
        SW_EXPECT_TRUE_MSG( mesh == name && mesh.isBuiltin(), message );
        sw::formatstring( message.data(), message.capacity(), "built-in mesh name makes no shape: %#", name );
        SW_EXPECT_TRUE_MSG( sw::PrimitiveMeshBuilder::createPrimitive( name ) != nullptr, message );
    }

    sw::AssetRef<sw::MeshAssetFormat> mesh;
    mesh = "common/models/crate.mesh";
    SW_EXPECT_FALSE( mesh.isBuiltin() );
    SW_EXPECT_LOG( "AssetRef.WrongType" );
    mesh = "cube";
    SW_EXPECT_LOG( "AssetRef.WrongType" );
    mesh = "Rect";
    SW_EXPECT_TRUE( mesh == "common/models/crate.mesh" );

    sw::AssetRef<sw::Material> material;
    SW_EXPECT_LOG( "AssetRef.WrongType" );
    material = "None";
    SW_EXPECT_TRUE( material.empty() );
    SW_EXPECT_LOG( "AssetRef.WrongType" );
    material = "Cube";
    SW_EXPECT_TRUE( material.empty() );
}
