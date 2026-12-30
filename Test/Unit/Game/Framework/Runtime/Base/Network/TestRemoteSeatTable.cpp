// RemoteSeatTableTest — 온 차례대로 맡기고 떠난 자리를 다시 주는 자리 표(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/RemoteSeatTable.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRemoteSeatTable )

using namespace sw;

namespace
{
    /** @brief 연결마다 값을 하나 더 드는 줄입니다. */
    struct CountingSeat : RemoteSeat
    {
        int32 _count{ 0 };
    };
} // namespace

/** @brief [RemoteSeatTableTest] 연결은 첫 자리부터 빈 자리를 온 차례대로 맡고 다시 물어도 같으며, 다 차면 자리 없는 줄로 남았다가 난 자리를 맡는다 */
SW_TEST_CASE( RemoteSeatTableTest, SeatsAreGivenInOrderAndReused )
{
    constexpr int32   kSeatCount = 4; ///< 0 번은 호스트다
    RemoteSeatTable<> table;
    table.initialize( 1, kSeatCount );
    SW_EXPECT_NULL( table.find( 7 ) );
    SW_EXPECT_EQUAL( 1, table.assign( 7 )._seat );
    SW_EXPECT_EQUAL( 2, table.assign( 0 )._seat );
    SW_EXPECT_EQUAL( 1, table.assign( 7 )._seat );
    SW_EXPECT_FALSE( table.isSeated( 0 ) || table.isSeated( 3 ) );

    SW_EXPECT_EQUAL( 3, table.assign( 2 )._seat );
    SW_EXPECT_TRUE( table.assign( 3 )._seat == RemoteSeat::kNoSeat );
    SW_EXPECT_FALSE( table.isSeated( RemoteSeat::kNoSeat ) );
    SW_EXPECT_EQUAL( 4u, table.getAll().size() );

    table.release( 7 );
    SW_EXPECT_FALSE( table.isSeated( 1 ) );
    SW_REQUIRE_NOT_NULL( table.findBySeat( 2 ) );
    SW_EXPECT_EQUAL( 0, table.findBySeat( 2 )->_connection );
    SW_EXPECT_EQUAL( 1, table.assign( 3 )._seat );
    SW_EXPECT_EQUAL( 3u, table.getAll().size() );
    table.clear();
    SW_EXPECT_TRUE( table.getAll().empty() );
    SW_EXPECT_EQUAL( 1, table.assign( 9 )._seat ); // 채우는 순서는 비워도 남는다
}

/** @brief [RemoteSeatTableTest] 받은 순서대로 채우고, 연결마다 든 값은 다시 물어도 남으며 떠나면 함께 사라진다 */
SW_TEST_CASE( RemoteSeatTableTest, CustomOrderAndRecordAreKept )
{
    RemoteSeatTable<CountingSeat> table;
    table.initialize( vector<int32>{ 2, 1, 3 } );
    table.assign( 5 )._count = 7;
    SW_EXPECT_EQUAL( 1, table.assign( 6 )._seat );
    SW_EXPECT_EQUAL( 2, table.assign( 5 )._seat );
    SW_EXPECT_EQUAL( 7, table.assign( 5 )._count );
    table.release( 5 );
    SW_EXPECT_EQUAL( 0, table.assign( 5 )._count );
    SW_EXPECT_EQUAL( 2, table.find( 5 )->_seat );
}

SW_TEST_FILE_END()
