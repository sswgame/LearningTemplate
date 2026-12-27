#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAreaIndicator )

using namespace sw;

SW_TEST_CASE( AreaIndicatorTest, ShapeContains )
{
    AreaShape shape{};
    shape._radius      = 4.0f;
    shape._innerRadius = 1.0f;
    SW_EXPECT_TRUE( shape.contains( 0.0f, -2.0f ) );
    SW_EXPECT_FALSE( shape.contains( 0.0f, 0.5f ) ); // 고리 안쪽
    shape._type      = AreaShapeType::Sector;
    shape._halfAngle = Radians::fromDegrees( 45.0f );
    SW_EXPECT_TRUE( shape.contains( 1.0f, 2.0f ) );
    SW_EXPECT_FALSE( shape.contains( 0.0f, -2.0f ) );
    shape._type  = AreaShapeType::Line;
    shape._width = 1.0f;
    SW_EXPECT_TRUE( shape.contains( 0.4f, 3.9f ) );
    SW_EXPECT_FALSE( shape.contains( 0.6f, 2.0f ) );
}

SW_TEST_CASE( AreaIndicatorTest, DrawnPointsAreInsideTheShape )
{
    AreaShape shape{};
    shape._type      = AreaShapeType::Sector;
    shape._radius    = 2.0f;
    shape._halfAngle = Radians::fromDegrees( 60.0f );
    const float2 point = shape.computePoint( 0.25f, 0.5f );
    SW_EXPECT_TRUE( shape.contains( point._x, point._y ) );
}

SW_TEST_CASE( AreaIndicatorTest, BuildKeepsVertexCount )
{
    vector<float3> listPoint( AreaIndicatorComponent::kPointCount, float3{ 0.0f, 0.0f, 0.0f } );
    listPoint.back() = float3{ 1.0f, 0.0f, 1.0f };
    vector<MeshVertex> listVertex;
    AreaIndicatorComponent::rebuildVertices( listPoint, 1, listVertex );
    SW_EXPECT_EQUAL( static_cast<size_t>( AreaIndicatorComponent::kRowCount * AreaIndicatorComponent::kVerticesPerRow ), listVertex.size() );
    // 채우지 않은 행은 첫 점에 접는다.
    SW_EXPECT_NEAR( 0.0f, listVertex.back().getPosition()._x, 0.0001f );
}

SW_TEST_FILE_END()
