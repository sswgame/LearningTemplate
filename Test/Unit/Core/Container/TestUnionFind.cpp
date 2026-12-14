// UnionFind — 만들면 저마다 따로인 집합이고, 합치면 작은 번호가 루트이며 합치는 순서와 무관하다.
#include "pch.h"

#include "Core/Container/UnionFind.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUnionFind )

using namespace sw;

/** @brief [UnionFindTest] 처음에는 원소마다 자기 자신이 루트다 */
SW_TEST_CASE( UnionFindTest, StartsWithSingletons )
{
    UnionFind sets( 4 );
    SW_EXPECT_EQUAL( 4u, sets.getElementCount() );
    for ( uint32 element = 0; element < 4; ++element )
    {
        SW_EXPECT_EQUAL( element, sets.findRoot( element ) );
    }
}

/** @brief [UnionFindTest] 합친 집합의 루트는 가장 작은 번호이고, 합치는 순서가 달라도 같다 */
SW_TEST_CASE( UnionFindTest, SmallestElementIsRootWhateverTheOrder )
{
    UnionFind forward( 5 );
    forward.unite( 3, 4 );
    forward.unite( 1, 3 );
    UnionFind backward( 5 );
    backward.unite( 4, 1 );
    backward.unite( 3, 4 );
    for ( const uint32 element : { 1u, 3u, 4u } )
    {
        SW_EXPECT_EQUAL( 1u, forward.findRoot( element ) );
        SW_EXPECT_EQUAL( 1u, backward.findRoot( element ) );
    }
    SW_EXPECT_EQUAL( 0u, forward.findRoot( 0 ) );
    SW_EXPECT_EQUAL( 2u, backward.findRoot( 2 ) );
}

SW_TEST_FILE_END()
