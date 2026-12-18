#include "pch.h"

#include "Core/Container/UniqueList.h"
#include "Core/Container/string.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUniqueList )

using namespace sw;

/** @brief [UniqueListTest] 같은 값은 한 번만 들고 넣은 차례를 지킨다 */
SW_TEST_CASE( UniqueListTest, AddKeepsOrderAndSkipsDuplicates )
{
    UniqueList<int32> list;
    SW_EXPECT_TRUE( list.add( 3 ) );
    SW_EXPECT_TRUE( list.add( 1 ) );
    SW_EXPECT_FALSE( list.add( 3 ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, list.size() );
    SW_EXPECT_EQUAL( 3, list[0] );
    SW_EXPECT_EQUAL( 1, list[1] );
    SW_EXPECT_TRUE( list.contains( 1 ) );
}

/** @brief [UniqueListTest] 묶음 적용은 뺀 값을 접고, 같은 묶음에서 뺐다 다시 넣은 값은 원래 칸에 남긴다 */
SW_TEST_CASE( UniqueListTest, ApplyRemovesAndKeepsTheSlotOfReAddedValues )
{
    UniqueList<int32> list;
    for ( const int32 value : { 1, 2, 3, 4 } )
    {
        (void)list.add( value );
    }
    // 토글: 있는 값은 빼고 없는 값은 넣는다. 2 는 뺐다가 다시 넣는다.
    list.apply( vector<int32>{ 2, 3, 5, 2 }, []( bool bPresent ) { return bPresent; } );
    SW_REQUIRE_EQUAL( size_t{ 4 }, list.size() );
    SW_EXPECT_EQUAL( 1, list[0] );
    SW_EXPECT_EQUAL( 2, list[1] );
    SW_EXPECT_EQUAL( 4, list[2] );
    SW_EXPECT_EQUAL( 5, list[3] );
    SW_EXPECT_FALSE( list.contains( 3 ) );
}

/** @brief [UniqueListTest] 거르기 빼기와 넘기기는 목록과 집합을 함께 바꾼다 */
SW_TEST_CASE( UniqueListTest, RemoveIfAndTakeAllKeepTheSetInStep )
{
    UniqueList<int32> list;
    for ( const int32 value : { 1, 2, 3 } )
    {
        (void)list.add( value );
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, list.removeIf( []( int32 value ) { return value == 2; } ) );
    SW_EXPECT_FALSE( list.contains( 2 ) );
    SW_EXPECT_TRUE( list.add( 2 ) ); // 집합에서도 빠져 다시 넣을 수 있다
    const vector<int32> listTaken = list.takeAll();
    SW_EXPECT_EQUAL( size_t{ 3 }, listTaken.size() );
    SW_EXPECT_TRUE( list.empty() );
    SW_EXPECT_TRUE( list.add( 1 ) );
}

/** @brief [UniqueListTest] 키를 따로 주는 목록은 키로만 겹침을 본다(대소문자를 맞춘 경로) */
SW_TEST_CASE( UniqueListTest, SeparateKeyDecidesDuplicates )
{
    UniqueList<string, string> list;
    SW_EXPECT_TRUE( list.add( string( "Data/A.xml" ), string( "data/a.xml" ) ) );
    SW_EXPECT_FALSE( list.add( string( "data/a.XML" ), string( "data/a.xml" ) ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, list.size() );
    SW_EXPECT_TRUE( list[0] == "Data/A.xml" );
}

SW_TEST_FILE_END()
