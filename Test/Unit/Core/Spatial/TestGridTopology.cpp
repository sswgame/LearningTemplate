// GridTopology — 셀 번호와 좌표의 왕복, 경계, 음수 크기, 격자 밖 좌표의 단언.
#include "pch.h"

#include "Core/Spatial/GridTopology.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestGridTopology )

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
    // 원점 + 크기가 int32 를 넘어 음수로 감기는 발자국도 밖이다
    SW_EXPECT_FALSE( grid.isRectInside( int2{ 2, 1 }, int2{ std::numeric_limits<int32>::max(), 1 } ) );
    SW_EXPECT_FALSE( grid.isRectInside( int2{ std::numeric_limits<int32>::max(), 0 }, int2{ 1, 1 } ) );

    const GridTopology empty( -2, 5 );
    SW_EXPECT_EQUAL( 0, empty.getCellCount() );
    SW_EXPECT_FALSE( empty.isInside( 0, 0 ) );
}

/**
 * @brief [GridTopologyTest] 밖일 수 있는 좌표 · 번호는 find 가 없음으로 돌려준다(다음 행 셀 · 빈 격자의 0 나눗셈으로 새지 않는다)
 */
SW_TEST_CASE( GridTopologyTest, FindReturnsNothingOutsideGrid )
{
    const GridTopology grid( 4, 3 );
    SW_EXPECT_TRUE( grid.findIndex( 3, 2 ) == optional<int32>( 11 ) );
    SW_EXPECT_TRUE( grid.findOffset( int2{ 2, 1 } ) == optional<size_t>( size_t{ 6 } ) );
    SW_EXPECT_FALSE( grid.findIndex( 4, 0 ).has_value() );
    SW_EXPECT_FALSE( grid.findOffset( 0, -1 ).has_value() );

    const GridTopology empty( 0, 5 );
    SW_EXPECT_FALSE( empty.findIndex( 0, 0 ).has_value() );
}

#if defined( SW_DO_CHECKS )
/**
 * @brief [GridTopologyTest] 너비를 넘는 x(다음 행 셀이 된다)와 격자 밖 번호는 단언한다
 */
SW_TEST_CASE( GridTopologyTest, AssertsOnCellOutsideGrid )
{
    const GridTopology              grid( 4, 3 );
    const test::ScopedAssertCapture capture;
    (void)grid.toIndex( 4, 0 );
    SW_EXPECT_EQUAL( 1u, capture.getCount() );
    (void)grid.toCell( 12 );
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

/**
 * @brief [GridTopologyTest] 셀 단위 위치를 내림하고, int32 로 담기지 않는 값 · 무한대는 ±2^30 에서 멈추며 NaN 은 아래 끝이다(범위 밖 float → int 변환은 정의되지 않은 동작)
 */
SW_TEST_CASE( GridTopologyTest, FloorToCoordinateSaturates )
{
    SW_EXPECT_EQUAL( 2, GridTopology::floorToCoordinate( 2.75f ) );
    SW_EXPECT_EQUAL( -3, GridTopology::floorToCoordinate( -2.25f ) );
    SW_EXPECT_EQUAL( GridTopology::kMaxCoordinate, GridTopology::floorToCoordinate( 1.0e20f ) );
    SW_EXPECT_EQUAL( -GridTopology::kMaxCoordinate, GridTopology::floorToCoordinate( -1.0e20f ) );
    SW_EXPECT_EQUAL( GridTopology::kMaxCoordinate, GridTopology::floorToCoordinate( std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_EQUAL( -GridTopology::kMaxCoordinate, GridTopology::floorToCoordinate( std::numeric_limits<float32>::quiet_NaN() ) );
}

/**
 * @brief [GridTopologyTest] 발자국 사각형을 행 순서로 돌고, 모든 셀 검사는 처음 거짓인 셀에서 멈춘다(음수 원점도 그대로 돈다)
 */
SW_TEST_CASE( GridTopologyTest, RectVisitsRowMajorAndStopsAtFirstFalse )
{
    vector<int2> listVisited;
    GridTopology::forEachCellInRect( int2{ -1, 2 }, int2{ 2, 2 }, [&listVisited]( int32 x, int32 y ) { listVisited.push_back( int2{ x, y } ); } );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( listVisited.size() ) );
    SW_EXPECT_TRUE( listVisited[0] == ( int2{ -1, 2 } ) );
    SW_EXPECT_TRUE( listVisited[1] == ( int2{ 0, 2 } ) );
    SW_EXPECT_TRUE( listVisited[3] == ( int2{ 0, 3 } ) );

    int32 visitCount = 0;
    SW_EXPECT_TRUE( GridTopology::isEveryCellInRect( int2{ 0, 0 }, int2{ 3, 3 }, []( int32, int32 ) { return true; } ) );
    SW_EXPECT_FALSE( GridTopology::isEveryCellInRect( int2{ 0, 0 }, int2{ 3, 3 }, [&visitCount]( int32 x, int32 y )
    {
        ++visitCount;
        return ( x == 1 && y == 1 ) == false;
    } ) );
    SW_EXPECT_EQUAL( 5, visitCount ); // (0,0) (1,0) (2,0) (0,1) (1,1) 에서 멈춘다
    SW_EXPECT_EQUAL( 7, GridTopology::getManhattanDistance( int2{ -2, 1 }, int2{ 1, -3 } ) );
}

/**
 * @brief [GridTopologyTest] 열린 목록은 섞어 넣은 항목을 싼 것부터 꺼내고, 꺼내는 사이에 더 싼 것을 넣으면 그것이 먼저 나온다
 */
SW_TEST_CASE( GridTopologyTest, OpenListPopsCheapestFirst )
{
    using OpenEntry = GridOpenEntry<int32>;
    vector<OpenEntry> listOpen;
    for ( const int32 cost : { 7, 3, 9, 1, 5 } )
    {
        OpenEntry::push( listOpen, cost, cost * 10 );
    }
    SW_EXPECT_EQUAL( 10, OpenEntry::pop( listOpen )._index );
    SW_EXPECT_EQUAL( 30, OpenEntry::pop( listOpen )._index );
    OpenEntry::push( listOpen, 2, 20 );
    for ( const int32 cost : { 2, 5, 7, 9 } )
    {
        const OpenEntry entry = OpenEntry::pop( listOpen );
        SW_EXPECT_EQUAL( cost, entry._cost );
        SW_EXPECT_EQUAL( cost * 10, entry._index );
    }
    SW_EXPECT_TRUE( listOpen.empty() );
}

SW_TEST_FILE_END()
