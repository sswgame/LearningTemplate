#include "pch.h"

#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Gameplay/Zone/DeformableGroundComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDeepGround )

using namespace sw;

SW_TEST_CASE( DeepGroundTest, CarveAndRefill )
{
    const GroundDeformationGrid grid{ 8, 8, 0.25f };
    vector<uint8>               listCellDepth( grid.getCellCount(), 0 );
    grid.carve( listCellDepth, 0.1f, 0.1f, 0.25f, 30 );
    const uint32 center = grid.findCell( 0.1f, 0.1f );
    SW_REQUIRE_TRUE( center < grid.getCellCount() );
    SW_EXPECT_EQUAL( 30, static_cast<int32>( listCellDepth[center] ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( listCellDepth[grid.findCell( -0.9f, -0.9f )] ) );
    GroundDeformationGrid::refill( listCellDepth, 50 );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( listCellDepth[center] ) );
}

SW_TEST_CASE( DeepGroundTest, OutsideCellsAndMoveScale )
{
    const GroundDeformationGrid grid{ 4, 4, 0.5f };
    SW_EXPECT_EQUAL( grid.getCellCount(), grid.findCell( 1.5f, 0.0f ) );
    SW_EXPECT_EQUAL( grid.getCellCount(), grid.findCell( 0.0f, -1.5f ) );
    SW_EXPECT_NEAR( 1.0f, GroundDeformationGrid::computeMoveScale( 0.0f, 0.5f, 0.4f ), 1e-5f );
    SW_EXPECT_NEAR( 0.4f, GroundDeformationGrid::computeMoveScale( 2.0f, 0.5f, 0.4f ), 1e-5f );
    SW_EXPECT_NEAR( 0.7f, GroundDeformationGrid::computeMoveScale( 0.25f, 0.5f, 0.4f ), 1e-5f );
}

SW_TEST_CASE( DeepGroundTest, LargeBoxGrowsCellsAndRefillCarryStops )
{
    // 100 m 상자를 0.25 m 칸으로는 256 칸이 못 덮는다 — 칸을 키워 끝까지 덮는다.
    const GroundDeformationGrid grid = GroundDeformationGrid::make( 50.0f, 2.0f, 0.25f, 256 );
    SW_EXPECT_TRUE( grid.findCell( 49.9f, 0.0f ) < grid.getCellCount() );
    SW_EXPECT_TRUE( grid.findCell( -49.9f, 0.0f ) < grid.getCellCount() );
    // 오래 비운 몫은 칸 상한(2.55 m)에서 멈춰 다음 자국을 지우지 않는다.
    float32 carry = 0.0f;
    SW_EXPECT_EQUAL( 255, static_cast<int32>( GroundDeformationGrid::takeRefillSteps( carry, 1000.0f ) ) );
    SW_EXPECT_NEAR( 0.0f, carry, 1e-4f );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( GroundDeformationGrid::takeRefillSteps( carry, 0.0f ) ) );
}

SW_TEST_CASE( DeepGroundTest, CarveCountsOnlyFreshCells )
{
    const GroundDeformationGrid grid{ 8, 8, 0.25f };
    vector<uint8>               listCellDepth( grid.getCellCount(), 0 );
    SW_EXPECT_TRUE( grid.carve( listCellDepth, 0.1f, 0.1f, 0.25f, 30 ) > 0 );
    SW_EXPECT_EQUAL( 0u, grid.carve( listCellDepth, 0.1f, 0.1f, 0.25f, 30 ) );
    GroundDeformationGrid::refill( listCellDepth, 10 ); // 조금 메워진 골은 새 눈이 아니다
    SW_EXPECT_EQUAL( 0u, grid.carve( listCellDepth, 0.1f, 0.1f, 0.25f, 30 ) );
}

SW_TEST_FILE_END()
