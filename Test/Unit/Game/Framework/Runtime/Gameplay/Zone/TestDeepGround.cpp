#include "pch.h"

#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Gameplay/Zone/DeepGroundComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDeepGround )

using namespace sw;

SW_TEST_CASE( DeepGroundTest, CarveAndRefill )
{
    const DeepGroundGrid grid{ 8, 8, 0.25f };
    vector<uint8>        listCellDepth( grid.getCellCount(), 0 );
    grid.carve( listCellDepth, 0.1f, 0.1f, 0.25f, 30 );
    const uint32 center = grid.findCell( 0.1f, 0.1f );
    SW_REQUIRE_TRUE( center < grid.getCellCount() );
    SW_EXPECT_EQUAL( 30, static_cast<int32>( listCellDepth[center] ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( listCellDepth[grid.findCell( -0.9f, -0.9f )] ) );
    DeepGroundGrid::refill( listCellDepth, 50 );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( listCellDepth[center] ) );
}

SW_TEST_CASE( DeepGroundTest, OutsideCellsAndMoveScale )
{
    const DeepGroundGrid grid{ 4, 4, 0.5f };
    SW_EXPECT_EQUAL( grid.getCellCount(), grid.findCell( 1.5f, 0.0f ) );
    SW_EXPECT_EQUAL( grid.getCellCount(), grid.findCell( 0.0f, -1.5f ) );
    SW_EXPECT_NEAR( 1.0f, DeepGroundGrid::computeMoveScale( 0.0f, 0.5f, 0.4f ), 1e-5f );
    SW_EXPECT_NEAR( 0.4f, DeepGroundGrid::computeMoveScale( 2.0f, 0.5f, 0.4f ), 1e-5f );
    SW_EXPECT_NEAR( 0.7f, DeepGroundGrid::computeMoveScale( 0.25f, 0.5f, 0.4f ), 1e-5f );
}

SW_TEST_FILE_END()
