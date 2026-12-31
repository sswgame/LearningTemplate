#include "pch.h"

#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawCanvasOverlay.h"
#include "Dev/Tools/Client/DebugDraw/DebugDrawOcclusion.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"
#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/DebugDraw/DebugDrawQueueSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestDebugDrawCanvas )

using namespace sw;

/**
 * @brief [DebugDrawCanvasTest] 단위 뷰-투영에서 clip 원점은 화면 가운데, (1, 1) 은 오른쪽 위 모서리로 간다(왼쪽 위 원점, 아래로 +y)
 */
SW_TEST_CASE( DebugDrawCanvasTest, ProjectSegmentMapsClipSpaceToTopLeftPixels )
{
    const float4x4 viewProj{};
    float2         from;
    float2         to;
    SW_REQUIRE_TRUE( SceneViewQuery::projectSegment( viewProj, float3{ 0.0f, 0.0f, 0.5f }, float3{ 1.0f, 1.0f, 0.5f }, float2{ 0.0f, 0.0f }, float2{ 200.0f, 100.0f }, from, to ) );
    SW_EXPECT_NEAR( 100.0f, from._x, 0.001f );
    SW_EXPECT_NEAR( 50.0f, from._y, 0.001f );
    SW_EXPECT_NEAR( 200.0f, to._x, 0.001f );
    SW_EXPECT_NEAR( 0.0f, to._y, 0.001f );
}

/**
 * @brief [DebugDrawCanvasTest] 큐가 확정한 선 하나는 캔버스 사각형 하나, 구 하나는 대원 셋의 선분만큼이 된다 — 게임 화면 겹치기는 씬 뷰와 같은 선분을 그린다
 */
SW_TEST_CASE( DebugDrawCanvasTest, PaintAddsOneQuadPerVisibleSegment )
{
    DebugDrawQueueSubsystem queue;
    DebugDrawQueueSubsystemTestAccess::drawLine( queue, float3{ -0.5f, 0.0f, 0.5f }, float3{ 0.5f, 0.0f, 0.5f }, float4{ 1.0f, 0.0f, 0.0f, 1.0f } );
    queue.drawSphere( float3{ 0.0f, 0.0f, 0.5f }, 0.25f, float4{ 0.0f, 1.0f, 0.0f, 1.0f } );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 1.0f / 60.0f } );

    CanvasDrawList canvas;
    canvas._targetSize = float2{ 256.0f, 256.0f };
    const uint32      paintedCount  = DebugDrawCanvasOverlay::paint( queue, DebugDrawOcclusion( queue, nullptr ), float4x4{}, canvas._targetSize, nullptr, 0, canvas );
    const uint32      expectedCount = 1 + 3 * DebugDrawQueueSubsystem::kSphereCircleSegmentCount;
    SW_EXPECT_EQUAL( expectedCount, paintedCount );
    SW_EXPECT_EQUAL( size_t{ expectedCount }, canvas._listQuad.size() );
}

/**
 * @brief [DebugDrawCanvasTest] 가려지게 한 카테고리의 선은 벽 뒤 절반이 잘리고, 정하지 않은 카테고리와 사본이 없는 시점은 그대로다
 */
SW_TEST_CASE( DebugDrawCanvasTest, OccludedCategoryLosesThePartBehindTheScene )
{
    // 단위 뷰-투영의 256 x 256 화면. 왼쪽 절반은 깊이 0.1 의 벽, 오른쪽은 비어 있다.
    constexpr uint32                  tileCount = 16;
    shared_ptr<OcclusionTileSnapshot> pSnapshot = make_shared<OcclusionTileSnapshot>();
    pSnapshot->_columns                         = tileCount;
    pSnapshot->_rows                            = tileCount;
    pSnapshot->_tileSize                        = 16;
    pSnapshot->_depthWidth                      = 256.0f;
    pSnapshot->_depthHeight                     = 256.0f;
    for ( uint32 tile = 0; tile < tileCount * tileCount; ++tile )
    {
        pSnapshot->_listTileDepth.push_back( tile % tileCount < tileCount / 2 ? 0.1f : 1.0f );
    }

    DebugDrawQueueSubsystem queue;
    const float3            from{ -0.9f, 0.05f, 0.5f };
    const float3            to{ 0.9f, 0.05f, 0.5f };
    DebugDrawQueueSubsystemTestAccess::drawLine( queue, from, to, float4{ 1.0f, 0.0f, 0.0f, 1.0f } );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 1.0f / 60.0f } );
    vector<hashed_string> listCategory;
    queue.collectCategories( listCategory );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCategory.size() );

    vector<DebugLine> listLine;
    DebugDrawOcclusion( queue, pSnapshot ).appendVisibleSegments( ViewDimension::Scene3D, listLine );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLine.size() );
    SW_EXPECT_NEAR( from._x, listLine[0]._from._x, 1.0e-5f ); // 정하지 않은 카테고리는 가려져도 보인다

    queue.setCategoryOccluded( listCategory[0], true );
    const DebugDrawOcclusion occlusion( queue, pSnapshot );
    listLine.clear();
    occlusion.appendVisibleSegments( ViewDimension::Scene3D, listLine );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLine.size() );           // 보이는 토막은 하나로 이어진다
    SW_EXPECT_NEAR( 0.0f, listLine[0]._from._x, 2.0f / 16.0f ); // 타일 한 칸 안에서 벽의 끝에 맞는다
    SW_EXPECT_NEAR( to._x, listLine[0]._to._x, 1.0e-5f );
    SW_EXPECT_TRUE( occlusion.isOccluded( listCategory[0], from ) );
    SW_EXPECT_FALSE( occlusion.isOccluded( listCategory[0], to ) );

    listLine.clear();
    DebugDrawOcclusion( queue, nullptr ).appendVisibleSegments( ViewDimension::Scene3D, listLine );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLine.size() );
    SW_EXPECT_NEAR( from._x, listLine[0]._from._x, 1.0e-5f ); // 가림을 모르는 시점은 모두 보인다
}

SW_TEST_FILE_END()
