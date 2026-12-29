// NavGridTest — 내비 격자가 바깥에서 받은 크기를 거절하고, 먼 위치 · NaN 위치를 격자 밖 셀로 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Character/Navigation/NavGridTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestNavGrid )

/**
 * @brief [NavGridTest] 칸 크기가 NaN · 무한대이거나 셀 수가 int32 를 넘거나 원점이 유한하지 않으면 격자를 만들지 않는다 — 앞 격자가 그대로 남는다
 */
SW_TEST_CASE( NavGridTest, InitializeRefusesNonFiniteSizeAndOverflowingCellCount )
{
    SW_EXPECT_LOG( "NavGrid.NavGridRefusedXCells" );
    constexpr float32 kNaN      = std::numeric_limits<float32>::quiet_NaN();
    constexpr float32 kInfinity = std::numeric_limits<float32>::infinity();
    constexpr int32   kHuge     = 1 << 16; // 제곱이 int32 를 넘는다
    sw::NavGrid       grid;
    SW_REQUIRE_TRUE( grid.initialize( 4, 3, 1.0f, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    const uint32 revision = grid.getRevision();

    SW_EXPECT_FALSE( grid.initialize( 4, 3, kNaN, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_FALSE( grid.initialize( 4, 3, kInfinity, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_FALSE( grid.initialize( kHuge, kHuge, 1.0f, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_FALSE( grid.initialize( 4, 3, 1.0f, sw::float3{ kNaN, 0.0f, 0.0f } ) );

    SW_EXPECT_EQUAL( 4, grid.getWidth() );
    SW_EXPECT_EQUAL( 3, grid.getHeight() );
    SW_EXPECT_EQUAL( revision, grid.getRevision() );
}

/**
 * @brief [NavGridTest] 비용 0 은 1 로 들어가고, 같은 0 을 다시 넣어도 리비전이 오르지 않는다(흐름장 · 경로 캐시가 낡았다고 보지 않는다)
 */
SW_TEST_CASE( NavGridTest, SettingZeroCostTwiceKeepsRevision )
{
    sw::NavGrid grid;
    SW_REQUIRE_TRUE( grid.initialize( 4, 3, 1.0f, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    sw::NavGridTestAccess::setCost( grid, 1, 1, 0 );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( grid.getCost( 1, 1 ) ) );
    const uint32 revision = grid.getRevision();
    sw::NavGridTestAccess::setCost( grid, 1, 1, 0 );
    sw::NavGridTestAccess::setCost( grid, 1, 1, 1 );
    SW_EXPECT_EQUAL( revision, grid.getRevision() );
}

/**
 * @brief [NavGridTest] 격자에서 아주 먼 위치 · NaN 위치의 셀은 정수 변환을 넘치지 않고 격자 밖이다
 */
SW_TEST_CASE( NavGridTest, FarAndNaNPositionsMapOutside )
{
    sw::NavGrid grid;
    SW_REQUIRE_TRUE( grid.initialize( 4, 3, 1.0f, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    const sw::int2 insideCell = grid.computeCell( sw::float3{ 2.5f, 0.0f, 1.5f } );
    SW_EXPECT_EQUAL( 2, insideCell._x );
    SW_EXPECT_EQUAL( 1, insideCell._y );
    SW_EXPECT_FALSE( grid.isInside( grid.computeCell( sw::float3{ 1.0e20f, 0.0f, 1.0f } ) ) );
    SW_EXPECT_FALSE( grid.isInside( grid.computeCell( sw::float3{ 1.0f, 0.0f, -1.0e20f } ) ) );
    SW_EXPECT_FALSE( grid.isInside( grid.computeCell( sw::float3{ std::numeric_limits<float32>::quiet_NaN(), 0.0f, 1.0f } ) ) );
}

SW_TEST_FILE_END()
