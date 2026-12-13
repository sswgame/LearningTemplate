// NavGridTest — 내비 격자가 바깥에서 받은 크기 · 위치를 거절하거나 격자 밖으로 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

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
