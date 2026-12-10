// GridTopology — 셀 번호와 좌표의 왕복, 경계, 음수 크기, 격자 밖 좌표의 단언.
#include "pch.h"

#include "Core/Spatial/GridTopology.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

using namespace sw;

/**
 * @brief [GridTopologyTest] 셀 번호는 행 우선이고 toCell 이 되돌린다
 */
SW_TEST_CASE( GridTopologyTest, IndexIsRowMajorAndRoundTrips )
{
    const GridTopology grid( 4, 3 );
    SW_EXPECT_EQUAL( 12, grid.getCellCount() );
    SW_EXPECT_EQUAL( 0, grid.toIndex( 0, 0 ) );
    SW_EXPECT_EQUAL( 4, grid.toIndex( 0, 1 ) );
    SW_EXPECT_EQUAL( 11, grid.toIndex( 3, 2 ) );
    SW_EXPECT_TRUE( grid.toOffset( 2, 1 ) == size_t{ 6 } );
    for ( int32 index = 0; index < grid.getCellCount(); ++index )
    {
        SW_EXPECT_EQUAL( index, grid.toIndex( grid.toCell( index ) ) );
    }
}

/**
 * @brief [GridTopologyTest] 경계 밖 좌표와 발자국을 거르고, 음수 크기는 빈 격자다
 */
SW_TEST_CASE( GridTopologyTest, RejectsOutsideCellsAndNegativeSize )
{
    const GridTopology grid( 4, 3 );
    SW_EXPECT_TRUE( grid.isInside( 3, 2 ) );
    SW_EXPECT_FALSE( grid.isInside( 4, 0 ) );
    SW_EXPECT_FALSE( grid.isInside( 0, -1 ) );
    SW_EXPECT_TRUE( grid.isRectInside( int2{ 2, 1 }, int2{ 2, 2 } ) );
    SW_EXPECT_FALSE( grid.isRectInside( int2{ 3, 1 }, int2{ 2, 1 } ) );

    const GridTopology empty( -2, 5 );
    SW_EXPECT_EQUAL( 0, empty.getCellCount() );
    SW_EXPECT_FALSE( empty.isInside( 0, 0 ) );
}

#if defined( SW_DO_CHECKS )
/**
 * @brief [GridTopologyTest] 너비를 넘는 x 는 다음 행 셀로 넘어가지 않고 단언한다
 */
SW_TEST_CASE( GridTopologyTest, AssertsOnCellOutsideGrid )
{
    const GridTopology              grid( 4, 3 );
    const test::ScopedAssertCapture capture;
    SW_EXPECT_EQUAL( 3, grid.toIndex( 4, 0 ) ); // 단언이 사라지는 배포에서도 격자 안 셀이다
    SW_EXPECT_EQUAL( 1u, capture.getCount() );
    SW_EXPECT_EQUAL( 3, grid.toCell( 12 )._y ); // 격자 밖 번호도 단언한다
    SW_EXPECT_EQUAL( 2u, capture.getCount() );
}

/**
 * @brief [GridTopologyTest] 셀 수가 int32 를 넘는 크기는 만들 때 단언한다(그대로 두면 `getCellCount` 가 넘쳐 음수가 된다)
 */
SW_TEST_CASE( GridTopologyTest, AssertsWhenCellCountOverflowsInt32 )
{
    const test::ScopedAssertCapture capture;
    const GridTopology              huge( 65536, 65536 );
    SW_EXPECT_EQUAL( 1u, capture.getCount() );
    SW_EXPECT_EQUAL( 65536, huge._width );
}
#endif
