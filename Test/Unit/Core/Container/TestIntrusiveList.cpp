#include "pch.h"

#include "Core/Container/IntrusiveList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestIntrusiveList )

using namespace sw;

namespace
{
    struct IntrusiveListTestNode
    {
        int32                                      _value;
        IntrusiveList<IntrusiveListTestNode>::Link _link{ this };

        explicit IntrusiveListTestNode( int32 value )
            : _value{ value }
        {
        }
    };

    /** @brief 앞에서부터 값을 이어 붙인 수입니다(차례를 한 값으로 본다). */
    int32 joinValues( const IntrusiveList<IntrusiveListTestNode>& list )
    {
        int32 joined = 0;
        list.forEach( [&joined]( const IntrusiveListTestNode& node )
        { joined = joined * 10 + node._value; } );
        return joined;
    }
} // namespace

SW_TEST_CASE( IntrusiveListTest, PushFrontRemoveKeepsOrder )
{
    IntrusiveList<IntrusiveListTestNode> list;
    IntrusiveListTestNode                first{ 1 };
    IntrusiveListTestNode                second{ 2 };
    IntrusiveListTestNode                third{ 3 };
    list.pushFront( first._link );
    list.pushFront( second._link );
    list.pushFront( third._link );
    SW_EXPECT_EQUAL( 321, joinValues( list ) );

    list.remove( second._link ); // 가운데
    SW_EXPECT_EQUAL( 31, joinValues( list ) );
    SW_EXPECT_FALSE( list.contains( second._link ) );
    list.remove( third._link ); // 머리
    SW_EXPECT_EQUAL( 1, joinValues( list ) );
    SW_EXPECT_TRUE( list.contains( first._link ) );
    list.remove( first._link ); // 마지막 하나
    SW_EXPECT_TRUE( list.getHead() == nullptr );
    SW_EXPECT_FALSE( list.contains( first._link ) );
}

SW_TEST_CASE( IntrusiveListTest, ReplaceMovesPlaceToNewOwner )
{
    IntrusiveList<IntrusiveListTestNode> list;
    IntrusiveListTestNode                first{ 1 };
    IntrusiveListTestNode                moving{ 2 };
    IntrusiveListTestNode                last{ 3 };
    IntrusiveListTestNode                target{ 9 };
    list.pushFront( last._link );
    list.pushFront( moving._link );
    list.pushFront( first._link );

    list.replace( moving._link, target._link );
    SW_EXPECT_EQUAL( 193, joinValues( list ) );
    SW_EXPECT_FALSE( list.contains( moving._link ) );
    SW_EXPECT_TRUE( list.contains( target._link ) );

    list.replace( first._link, moving._link ); // 머리 자리도 옮긴다
    SW_EXPECT_EQUAL( 293, joinValues( list ) );
    SW_EXPECT_TRUE( list.getHead()->getOwner() == &moving );
}

SW_TEST_CASE( IntrusiveListTest, ClearAndFindIf )
{
    IntrusiveList<IntrusiveListTestNode> list;
    IntrusiveListTestNode                first{ 1 };
    IntrusiveListTestNode                second{ 2 };
    list.pushFront( first._link );
    list.pushFront( second._link );

    SW_EXPECT_TRUE( list.findIf( []( const IntrusiveListTestNode& node ) { return node._value == 1; } ) == &first );
    SW_EXPECT_TRUE( list.findIf( []( const IntrusiveListTestNode& node ) { return node._value == 5; } ) == nullptr );

    list.clear();
    SW_EXPECT_TRUE( list.getHead() == nullptr );
    SW_EXPECT_FALSE( list.contains( first._link ) );
    SW_EXPECT_FALSE( list.contains( second._link ) );
    list.pushFront( first._link ); // 비운 뒤 다시 올린다
    SW_EXPECT_EQUAL( 1, joinValues( list ) );
}

SW_TEST_FILE_END()
