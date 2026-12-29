// GridReachabilityTest — 이동 범위가 큰 지형 비용 · 큰 사거리에서 정수를 넘치지 않는다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/GridReachability.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGridReachability )

/**
 * @brief [GridReachabilityTest] 막힘을 최대 정수 비용으로 적은 지형은 남은 이동력보다 비싸 닿지 않는다 — 더해서 넘친 음수 비용으로 받아들이지 않는다
 */
SW_TEST_CASE( GridReachabilityTest, HugeStepCostDoesNotWrap )
{
    sw::GridReachability reach;
    reach.compute( 3, 1, sw::int2{ 0, 0 }, 5, []( const sw::int2&, const sw::int2& to )
    { return to._x == 2 ? sw::MathUtil::kMaxInt32 : 1; }, []( const sw::int2& ) { return true; } );
    SW_EXPECT_TRUE( reach.isReachable( sw::int2{ 1, 0 } ) );
    SW_EXPECT_FALSE( reach.isReachable( sw::int2{ 2, 0 } ) );
    SW_EXPECT_EQUAL( sw::GridReachability::kUnreached, reach.getCost( sw::int2{ 2, 0 } ) );
}

/**
 * @brief [GridReachabilityTest] 격자보다 큰 사거리는 격자 안 칸만 돌아 낸다 — 사거리² 번 돌거나 `-maxRange` 가 넘치지 않는다
 */
SW_TEST_CASE( GridReachabilityTest, HugeRangeStaysInsideTheGrid )
{
    const sw::GridTopology   topology( 3, 3 );
    sw::vector<sw::int2>     listCell;
    sw::GridReachability::collectRangeCells( sw::int2{ 1, 1 }, 0, sw::MathUtil::kMaxInt32, topology, listCell );
    SW_EXPECT_EQUAL( size_t{ 9 }, listCell.size() );
    sw::GridReachability::collectRangeCells( sw::int2{ 1, 1 }, 1, 1, topology, listCell );
    SW_EXPECT_EQUAL( size_t{ 4 }, listCell.size() );
    sw::GridReachability::collectRangeCells( sw::int2{ 1, 1 }, 0, -1, topology, listCell );
    SW_EXPECT_TRUE( listCell.empty() );
}

SW_TEST_FILE_END()
