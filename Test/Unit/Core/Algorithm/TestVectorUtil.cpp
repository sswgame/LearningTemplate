#include "pch.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVectorUtil )

namespace
{
    struct KeyedItem
    {
        int32 _id;
        int32 _layer;
        int32 _order;

        int32 getDoubleID() const { return _id * 2; }
    };

    struct NamedItem
    {
        sw::string _name;
        int32      _value{ 0 };
    };

    struct VectorUtilMemberTestItem
    {
        int32 _id{ 0 };
        int32 _type{ 0 };
    };

    struct SlotItem
    {
        uint32 _slot{ 0 };
    };

    /** 원소를 번호로 짚는 접근(`size()` · `operator[]`)을 세는 목록입니다. 검사 구성의 `sw::vector` 는 이 접근마다 경합 감지기를 거칩니다. */
    struct AccessCountingList
    {
        using value_type = KeyedItem;

        KeyedItem     _arrItem[4]{ { 1, 0, 0 }, { 2, 0, 1 }, { 3, 0, 2 }, { 4, 0, 3 } };
        mutable int32 _accessCount{ 0 };

        size_t size() const
        {
            ++_accessCount;
            return 4;
        }
        const KeyedItem& operator[]( size_t index ) const
        {
            ++_accessCount;
            return _arrItem[index];
        }
        const KeyedItem* begin() const { return _arrItem; }
        const KeyedItem* end() const { return _arrItem + 4; }
    };
} // namespace

/**
 * @brief [VectorUtilTest] findBy 는 키가 같은 첫 원소의 주소를, 없으면 nullptr 를 돌려준다(데이터 멤버 · const 멤버 함수 둘 다)
 */
SW_TEST_CASE( VectorUtilTest, FindByReturnsFirstMatchOrNull )
{
    sw::vector<KeyedItem> listItem{
        {1, 0, 0},
        {2, 0, 1},
        {2, 0, 2}
    };

    KeyedItem* pFound = sw::VectorUtil::findBy<&KeyedItem::_id>( listItem, 2 );
    SW_EXPECT_TRUE( pFound == &listItem[1] );
    SW_EXPECT_TRUE( sw::VectorUtil::findBy<&KeyedItem::_id>( listItem, 9 ) == nullptr );
    SW_EXPECT_TRUE( sw::VectorUtil::findBy<&KeyedItem::getDoubleID>( listItem, 2 ) == &listItem[0] );

    const sw::vector<KeyedItem>& listConst  = listItem;
    const KeyedItem*             pConstItem = sw::VectorUtil::findBy<&KeyedItem::_order>( listConst, 2 );
    SW_EXPECT_TRUE( pConstItem == &listItem[2] );
}

/**
 * @brief [VectorUtilTest] 원소가 원시 포인터 · unique_ptr 이면 findBy 는 가리키는 객체의 포인터를 돌려준다
 */
SW_TEST_CASE( VectorUtilTest, FindByThroughPointerElements )
{
    KeyedItem                             first{ 1, 0, 0 };
    KeyedItem                             second{ 2, 0, 0 };
    sw::vector<KeyedItem*>                listPointer{ &first, &second };
    sw::vector<sw::unique_ptr<KeyedItem>> listOwned;
    listOwned.push_back( sw::make_unique<KeyedItem>( KeyedItem{ 7, 0, 0 } ) );

    SW_EXPECT_TRUE( sw::VectorUtil::findBy<&KeyedItem::_id>( listPointer, 2 ) == &second );
    SW_EXPECT_TRUE( sw::VectorUtil::findBy<&KeyedItem::_id>( listOwned, 7 ) == listOwned[0].get() );
    SW_EXPECT_TRUE( sw::VectorUtil::findBy<&KeyedItem::_id>( listOwned, 8 ) == nullptr );
}

/**
 * @brief [VectorUtilTest] findIndexBy 는 첫 일치의 인덱스를, 없으면 빈 값을 돌려주고 containsBy 는 그 유무다
 */
SW_TEST_CASE( VectorUtilTest, FindIndexByAndContainsBy )
{
    const sw::vector<KeyedItem> listItem{
        {5, 0, 0},
        {6, 0, 0},
        {6, 1, 0}
    };

    const sw::optional<size_t> index = sw::VectorUtil::findIndexBy<&KeyedItem::_id>( listItem, 6 );
    SW_EXPECT_TRUE( index.has_value() );
    SW_EXPECT_EQUAL( size_t{ 1 }, *index );
    SW_EXPECT_FALSE( sw::VectorUtil::findIndexBy<&KeyedItem::_id>( listItem, 4 ).has_value() );
    SW_EXPECT_TRUE( sw::VectorUtil::containsBy<&KeyedItem::_layer>( listItem, 1 ) );
    SW_EXPECT_FALSE( sw::VectorUtil::containsBy<&KeyedItem::_layer>( listItem, 2 ) );
}

/**
 * @brief [VectorUtilTest] findIndex · findIndexBy 는 번호 형식을 템플릿 인자로 받아 그 형식의 optional 로 돌려준다(이름 → uint32 번호 표)
 */
SW_TEST_CASE( VectorUtilTest, FindIndexReturnsTheRequestedIndexType )
{
    const sw::vector<KeyedItem> listItem{
        {5, 0, 0},
        {6, 0, 0}
    };
    const sw::optional<uint32> keyed = sw::VectorUtil::findIndexBy<&KeyedItem::_id, uint32>( listItem, 6 );
    SW_EXPECT_TRUE( keyed.has_value() );
    SW_EXPECT_EQUAL( uint32{ 1 }, *keyed );
    SW_EXPECT_FALSE( ( sw::VectorUtil::findIndexBy<&KeyedItem::_id, uint32>( listItem, 4 ).has_value() ) );

    const sw::vector<int32>    listValue{ 3, 4, 5 };
    const sw::optional<uint32> byValue = sw::VectorUtil::findIndex<uint32>( listValue, 5 );
    SW_EXPECT_TRUE( byValue.has_value() );
    SW_EXPECT_EQUAL( uint32{ 2 }, *byValue );
    SW_EXPECT_FALSE( sw::VectorUtil::findIndex<int32>( listValue, 9 ).has_value() );
    const sw::optional<size_t> defaultIndex = sw::VectorUtil::findIndex( listValue, 3 ); // 형식을 안 적으면 size_t
    SW_EXPECT_TRUE( defaultIndex.has_value() );
    SW_EXPECT_EQUAL( size_t{ 0 }, *defaultIndex );
}

/**
 * @brief [VectorUtilTest] addUnique 는 없는 값만 끝에 더하고 더했는지를 돌려준다(vector<string> 에 string_view 도 받는다)
 */
SW_TEST_CASE( VectorUtilTest, AddUniqueAppendsOnlyMissingValues )
{
    sw::vector<int32> list{ 1, 2 };
    SW_EXPECT_FALSE( sw::VectorUtil::addUnique( list, 2 ) );
    SW_EXPECT_TRUE( sw::VectorUtil::addUnique( list, 3 ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, list.size() );
    SW_EXPECT_EQUAL( 3, list.back() );

    sw::vector<sw::string> listName{ "a" };
    SW_EXPECT_FALSE( sw::VectorUtil::addUnique( listName, sw::string_view( "a" ) ) );
    SW_EXPECT_TRUE( sw::VectorUtil::addUnique( listName, sw::string_view( "b" ) ) );
    SW_EXPECT_TRUE( listName.back() == "b" );
}

/**
 * @brief [VectorUtilTest] removeIf 는 조건에 맞는 원소를 모두 지우고 남은 순서를 지키며 지운 개수를 돌려준다
 */
SW_TEST_CASE( VectorUtilTest, RemoveIfKeepsOrderAndCounts )
{
    sw::vector<int32> list{ 1, 2, 3, 4, 5, 6 };
    const size_t      removeCount = sw::VectorUtil::removeIf( list, []( int32 value )
         { return value % 2 == 0; } );
    SW_EXPECT_EQUAL( size_t{ 3 }, removeCount );
    SW_EXPECT_EQUAL( size_t{ 3 }, list.size() );
    SW_EXPECT_EQUAL( 1, list[0] );
    SW_EXPECT_EQUAL( 3, list[1] );
    SW_EXPECT_EQUAL( 5, list[2] );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::VectorUtil::removeIf( list, []( int32 value )
    { return value > 100; } ) );
}

/**
 * @brief [VectorUtilTest] removeMarked 는 표시가 0 이 아닌 자리를 지우고 남은 순서를 지키며 지운 개수를 돌려준다
 */
SW_TEST_CASE( VectorUtilTest, RemoveMarkedKeepsOrderAndCounts )
{
    sw::vector<int32>       list{ 10, 20, 30, 40 };
    const sw::vector<uint8> listMarked{ 1, 0, 1, 0 };
    SW_EXPECT_EQUAL( size_t{ 2 }, sw::VectorUtil::removeMarked( list, listMarked ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, list.size() );
    SW_EXPECT_EQUAL( 20, list[0] );
    SW_EXPECT_EQUAL( 40, list[1] );
}

/**
 * @brief [VectorUtilTest] extractIf 는 조건에 맞는 원소를 차례대로 돌려주고 남은 순서를 지킨다
 */
SW_TEST_CASE( VectorUtilTest, ExtractIfReturnsMatchesInOrderAndKeepsTheRest )
{
    sw::vector<int32> list{ 1, 2, 3, 4, 5, 6 };
    sw::vector<int32> listExtracted = sw::VectorUtil::extractIf( list, []( int32 value )
    { return value % 2 == 0; } );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listExtracted.size() );
    SW_EXPECT_EQUAL( 2, listExtracted[0] );
    SW_EXPECT_EQUAL( 4, listExtracted[1] );
    SW_EXPECT_EQUAL( 6, listExtracted[2] );
    SW_REQUIRE_EQUAL( size_t{ 3 }, list.size() );
    SW_EXPECT_EQUAL( 1, list[0] );
    SW_EXPECT_EQUAL( 3, list[1] );
    SW_EXPECT_EQUAL( 5, list[2] );
    SW_EXPECT_TRUE( sw::VectorUtil::extractIf( list, []( int32 value )
    { return value > 100; } )
                        .empty() );
}

/**
 * @brief [VectorUtilTest] removeValue 는 같은 값을 모두 지우고 남은 순서를 지키며 지운 개수를 돌려준다
 */
SW_TEST_CASE( VectorUtilTest, RemoveValueKeepsOrderAndCounts )
{
    sw::vector<int32> list{ 1, 2, 1, 3, 1 };
    SW_EXPECT_EQUAL( size_t{ 3 }, sw::VectorUtil::removeValue( list, 1 ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, list.size() );
    SW_EXPECT_EQUAL( 2, list[0] );
    SW_EXPECT_EQUAL( 3, list[1] );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::VectorUtil::removeValue( list, 9 ) );
}

/**
 * @brief [VectorUtilTest] removeRepeated 는 처음 나온 자리를 남기고 같은 원소를 지우며 남은 순서를 지킨다
 */
SW_TEST_CASE( VectorUtilTest, RemoveRepeatedKeepsFirstOccurrenceOrder )
{
    sw::vector<int32> list{ 3, 1, 3, 2, 1, 3 };
    SW_EXPECT_EQUAL( size_t{ 3 }, sw::VectorUtil::removeRepeated<sw::unordered_set<int32>>( list ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, list.size() );
    SW_EXPECT_EQUAL( 3, list[0] );
    SW_EXPECT_EQUAL( 1, list[1] );
    SW_EXPECT_EQUAL( 2, list[2] );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::VectorUtil::removeRepeated<sw::unordered_set<int32>>( list ) );
}

/**
 * @brief [VectorUtilTest] removeAt 은 그 자리만 지우고 남은 순서를 지킨다. extractBy 는 키가 같은 첫 원소를 옮겨 꺼내고, 없으면 빈 값이다
 */
// 부호 있는 번호는 음수 · 크기 이상이면 nullptr 이고, const 배열은 const 포인터를 준다.
SW_TEST_CASE( VectorUtilTest, FindAtRejectsOutOfRangeSignedIndex )
{
    sw::vector<int32> list{ 10, 20 };
    SW_EXPECT_TRUE( sw::VectorUtil::findAt( list, -1 ) == nullptr );
    SW_EXPECT_TRUE( sw::VectorUtil::findAt( list, 2 ) == nullptr );
    int32* const pSecond = sw::VectorUtil::findAt( list, 1 );
    SW_REQUIRE_TRUE( pSecond != nullptr );
    *pSecond                           = 21;
    const sw::vector<int32>& listConst = list;
    const int32* const       pConst    = sw::VectorUtil::findAt( listConst, 1 );
    SW_REQUIRE_TRUE( pConst != nullptr );
    SW_EXPECT_EQUAL( 21, *pConst );
}

SW_TEST_CASE( VectorUtilTest, RemoveAtAndExtractByKeepOrder )
{
    sw::vector<int32> list{ 1, 2, 3, 4 };
    sw::VectorUtil::removeAt( list, 1 );
    SW_REQUIRE_EQUAL( size_t{ 3 }, list.size() );
    SW_EXPECT_EQUAL( 1, list[0] );
    SW_EXPECT_EQUAL( 3, list[1] );
    SW_EXPECT_EQUAL( 4, list[2] );
    sw::VectorUtil::removeAt( list, 2 );
    SW_EXPECT_EQUAL( size_t{ 2 }, list.size() );

    sw::vector<KeyedItem> listItem{
        {1, 0, 0},
        {2, 0, 1},
        {2, 0, 2},
        {3, 0, 3}
    };
    const sw::optional<KeyedItem> extracted = sw::VectorUtil::extractBy<&KeyedItem::_id>( listItem, 2 );
    SW_REQUIRE_TRUE( extracted.has_value() );
    SW_EXPECT_EQUAL( 1, extracted->_order );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listItem.size() );
    SW_EXPECT_EQUAL( 2, listItem[1]._order );
    SW_EXPECT_EQUAL( 3, listItem[2]._id );
    SW_EXPECT_FALSE( sw::VectorUtil::extractBy<&KeyedItem::_id>( listItem, 9 ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 3 }, listItem.size() );

    sw::vector<sw::unique_ptr<KeyedItem>> listOwned;
    listOwned.push_back( sw::make_unique<KeyedItem>( KeyedItem{ 7, 0, 0 } ) );
    const sw::optional<sw::unique_ptr<KeyedItem>> owned = sw::VectorUtil::extractBy<&KeyedItem::_id>( listOwned, 7 ); // 이동만 되는 원소
    SW_EXPECT_TRUE( owned.has_value() && *owned != nullptr );
    SW_EXPECT_TRUE( listOwned.empty() );
}

/**
 * @brief [VectorUtilTest] upsertBy 는 키가 같은 원소를 제자리에서 바꾸고, 없으면 끝에 덧붙인다(덮어쓰기 병합)
 */
SW_TEST_CASE( VectorUtilTest, UpsertByReplacesInPlaceOrAppends )
{
    sw::vector<KeyedItem> listItem{
        {1, 0, 0},
        {2, 0, 1}
    };
    SW_EXPECT_EQUAL( 5, ( sw::VectorUtil::upsertBy<&KeyedItem::_id>( listItem, KeyedItem{ 1, 0, 5 } )._order ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listItem.size() );
    SW_EXPECT_EQUAL( 5, listItem[0]._order );
    (void)sw::VectorUtil::upsertBy<&KeyedItem::_id>( listItem, KeyedItem{ 3, 0, 7 } );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listItem.size() );
    SW_EXPECT_EQUAL( 3, listItem[2]._id );
    SW_EXPECT_EQUAL( 1, listItem[1]._order );
}

/**
 * @brief [VectorUtilTest] getOrCreateBy 는 키가 같은 원소를 그대로 돌려주고, 없으면 키만 채운 기본 원소를 끝에 더한다
 */
SW_TEST_CASE( VectorUtilTest, GetOrCreateByKeepsFoundOrAppendsKeyed )
{
    sw::vector<KeyedItem> listItem{
        {1, 0, 4},
    };
    SW_EXPECT_EQUAL( 4, ( sw::VectorUtil::getOrCreateBy<&KeyedItem::_id>( listItem, 1 )._order ) ); // 있던 원소는 건드리지 않는다
    SW_REQUIRE_EQUAL( size_t{ 1 }, listItem.size() );
    sw::VectorUtil::getOrCreateBy<&KeyedItem::_id>( listItem, 7 )._order = 9;
    SW_REQUIRE_EQUAL( size_t{ 2 }, listItem.size() );
    SW_EXPECT_EQUAL( 7, listItem[1]._id );
    SW_EXPECT_EQUAL( 9, listItem[1]._order );
    SW_EXPECT_EQUAL( 0, listItem[1]._layer );
}

/**
 * @brief [VectorUtilTest] addUniqueBy 는 키가 같은 원소가 없을 때만 끝에 넣고, 있으면 먼저 있던 원소를 그대로 둔다
 * @details 변이: 키 대신 원소 전체를 견주면 둘째 호출(`_order` 만 다름)이 들어가 크기가 3 이 된다.
 */
SW_TEST_CASE( VectorUtilTest, AddUniqueByKeepsTheFirstOfAKey )
{
    sw::vector<KeyedItem> listItem{
        { 1, 0, 0 }
    };
    SW_EXPECT_TRUE( sw::VectorUtil::addUniqueBy<&KeyedItem::_id>( listItem, KeyedItem{ 2, 0, 1 } ) );
    SW_EXPECT_FALSE( sw::VectorUtil::addUniqueBy<&KeyedItem::_id>( listItem, KeyedItem{ 2, 0, 9 } ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listItem.size() );
    SW_EXPECT_EQUAL( 1, listItem[1]._order );
}

/**
 * @brief [VectorUtilTest] 찾기 · allOf 는 C 배열도 받는다(`std::size` · `std::begin` 으로 돈다)
 */
SW_TEST_CASE( VectorUtilTest, SearchesAcceptCArrays )
{
    const KeyedItem arrItem[] = {
        {4, 0, 0},
        {5, 1, 0}
    };
    SW_EXPECT_TRUE( sw::VectorUtil::findBy<&KeyedItem::_id>( arrItem, 5 ) == &arrItem[1] );
    SW_EXPECT_TRUE( sw::VectorUtil::findBy<&KeyedItem::_id>( arrItem, 6 ) == nullptr );
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::VectorUtil::findIndexBy<&KeyedItem::_layer>( arrItem, 1 ).value_or( 0 ) );
    SW_EXPECT_TRUE( sw::VectorUtil::containsBy<&KeyedItem::_id>( arrItem, 4 ) );
    SW_EXPECT_TRUE( sw::VectorUtil::findIf( arrItem, []( const KeyedItem& item )
    { return item._layer == 1; } ) == &arrItem[1] );
    SW_EXPECT_TRUE( sw::VectorUtil::allOf( arrItem, []( const KeyedItem& item )
    { return item._order == 0; } ) );

    const int32 arrValue[] = { 7, 8, 9 };
    SW_EXPECT_EQUAL( size_t{ 2 }, sw::VectorUtil::findIndex( arrValue, 9 ).value_or( 0 ) );
    SW_EXPECT_TRUE( sw::VectorUtil::allOf( sw::vector<int32>{}, []( int32 )
    { return false; } ) ); // 빈 목록은 true
}

/**
 * @brief [VectorUtilTest] sortUnique 는 정렬한 뒤 같은 이웃을 하나만 남기고, 비교자를 주면 그 비교자로 같음을 판단한다
 */
SW_TEST_CASE( VectorUtilTest, SortUniqueDropsDuplicates )
{
    sw::vector<int32> list{ 3, 1, 3, 2, 1 };
    sw::VectorUtil::sortUnique( list );
    SW_EXPECT_EQUAL( size_t{ 3 }, list.size() );
    SW_EXPECT_EQUAL( 1, list[0] );
    SW_EXPECT_EQUAL( 2, list[1] );
    SW_EXPECT_EQUAL( 3, list[2] );

    sw::vector<KeyedItem> listItem{
        {2, 0, 9},
        {1, 0, 0},
        {2, 1, 5}
    };
    sw::VectorUtil::sortUnique( listItem, sw::Ascending<&KeyedItem::_id>{} );
    SW_EXPECT_EQUAL( size_t{ 2 }, listItem.size() );
    SW_EXPECT_EQUAL( 1, listItem[0]._id );
    SW_EXPECT_EQUAL( 2, listItem[1]._id );
}

/**
 * @brief [VectorUtilTest] 안정 정렬은 같은 키의 원래 차례를 지키고, 이미 차례대로인 목록은 한 번 훑고 그대로 둔다(임시 버퍼를 잡는 정렬을 부르지 않는다)
 * @details 변이: 정렬됐는지 먼저 보지 않으면 정렬된 100 개의 비교 횟수가 99 를 넘는다(조각을 합치는 비교가 더 든다).
 */
SW_TEST_CASE( VectorUtilTest, StableSortKeepsOrderAndLeavesSortedListsAlone )
{
    sw::vector<KeyedItem> listItem{
        {1, 0, 2},
        {2, 0, 1},
        {3, 0, 2},
        {4, 0, 1}
    };
    sw::VectorUtil::sort<sw::SortStability::Stable>( listItem, sw::Ascending<&KeyedItem::_order>{} );
    SW_EXPECT_EQUAL( 2, listItem[0]._id );
    SW_EXPECT_EQUAL( 4, listItem[1]._id );
    SW_EXPECT_EQUAL( 1, listItem[2]._id );
    SW_EXPECT_EQUAL( 3, listItem[3]._id );

    constexpr int32   kCount = 100;
    sw::vector<int32> listSorted;
    for ( int32 value = 0; value < kCount; ++value )
    {
        listSorted.push_back( value / 2 ); // 같은 값이 이웃한 오름차순
    }
    uint32 compareCount = 0;
    sw::VectorUtil::sort<sw::SortStability::Stable>( listSorted, [&compareCount]( int32 left, int32 right )
    {
        ++compareCount;
        return left < right;
    } );
    SW_EXPECT_EQUAL( static_cast<uint32>( kCount - 1 ), compareCount );
    SW_EXPECT_EQUAL( 0, listSorted.front() );
    SW_EXPECT_EQUAL( ( kCount - 1 ) / 2, listSorted.back() );
}

/**
 * @brief [CompareUtilTest] Ascending · Descending 은 멤버 키로 비교하고, 키를 여럿 주면 앞 키가 같을 때만 다음 키를 본다
 */
SW_TEST_CASE( CompareUtilTest, AscendingAndDescendingByMember )
{
    const KeyedItem low{ 1, 2, 0 };
    const KeyedItem high{ 1, 3, 0 };

    SW_EXPECT_TRUE( ( sw::Ascending<&KeyedItem::_layer>{}( low, high ) ) );
    SW_EXPECT_FALSE( ( sw::Ascending<&KeyedItem::_layer>{}( high, low ) ) );
    SW_EXPECT_FALSE( ( sw::Ascending<&KeyedItem::_id>{}( low, high ) ) ); // 같으면 앞이 아니다
    SW_EXPECT_TRUE( ( sw::Descending<&KeyedItem::_layer>{}( high, low ) ) );
    SW_EXPECT_TRUE( ( sw::Ascending<&KeyedItem::_id, &KeyedItem::_layer>{}( low, high ) ) );
    SW_EXPECT_TRUE( ( sw::Descending<&KeyedItem::_id, &KeyedItem::_layer>{}( high, low ) ) );

    const KeyedItem* pLow  = &low;
    const KeyedItem* pHigh = &high;
    SW_EXPECT_TRUE( ( sw::Ascending<&KeyedItem::getDoubleID, &KeyedItem::_layer>{}( pLow, pHigh ) ) ); // 포인터 원소 · 멤버 함수 키
}

/**
 * @brief [CompareUtilTest] Lexicographic 은 앞 비교자가 같다고 볼 때만 다음 비교자를 본다(방향이 섞인 정렬)
 */
SW_TEST_CASE( CompareUtilTest, LexicographicMixesDirections )
{
    sw::vector<KeyedItem> listItem{
        {1, 0, 1},
        {2, 0, 5},
        {3, 0, 5},
        {4, 0, 1}
    };
    sw::VectorUtil::sort( listItem, sw::Lexicographic<sw::Descending<&KeyedItem::_order>, sw::Ascending<&KeyedItem::_id>>{} );
    SW_EXPECT_EQUAL( 2, listItem[0]._id );
    SW_EXPECT_EQUAL( 3, listItem[1]._id );
    SW_EXPECT_EQUAL( 1, listItem[2]._id );
    SW_EXPECT_EQUAL( 4, listItem[3]._id );
}

/**
 * @brief [CompareUtilTest] Ascending 은 투명 비교자라 string 키 집합을 string_view 로 찾는다
 */
SW_TEST_CASE( CompareUtilTest, AscendingFindsByStringViewKey )
{
    sw::set<NamedItem, sw::Ascending<&NamedItem::_name>> uniqueItem;
    uniqueItem.insert( NamedItem{ "c", 3 } );
    uniqueItem.insert( NamedItem{ "a", 1 } );
    uniqueItem.insert( NamedItem{ "b", 2 } );

    const auto found = uniqueItem.find( sw::string_view{ "b" } );
    SW_REQUIRE_TRUE( found != uniqueItem.end() );
    SW_EXPECT_EQUAL( 2, found->_value );
    SW_EXPECT_FALSE( sw::ContainerUtil::contains( uniqueItem, sw::string_view{ "z" } ) );
    SW_EXPECT_TRUE( uniqueItem.begin()->_name == "a" );
}

SW_TEST_CASE( VectorUtilTest, FindDuplicateReturnsTheLaterElement )
{
    const sw::vector<int32> listRepeated{ 1, 2, 3, 2, 3 };
    const int32*            pDuplicate = sw::VectorUtil::findDuplicate( listRepeated );
    SW_REQUIRE_NOT_NULL( pDuplicate );
    SW_EXPECT_TRUE( pDuplicate == &listRepeated[3] );

    const sw::vector<int32> listUnique{ 1, 2, 3 };
    SW_EXPECT_TRUE( sw::VectorUtil::findDuplicate( listUnique ) == nullptr );
    SW_EXPECT_TRUE( sw::VectorUtil::findDuplicate( sw::vector<int32>{} ) == nullptr );
}

SW_TEST_CASE( VectorUtilTest, MemberSearchesLookAtTheMember )
{
    const sw::vector<VectorUtilMemberTestItem> listItem{
        {1, 7},
        {2, 7},
        {1, 8}
    };
    SW_EXPECT_EQUAL( sw::VectorUtil::countBy<&VectorUtilMemberTestItem::_type>( listItem, 7 ), 2 );
    SW_EXPECT_EQUAL( sw::VectorUtil::countBy<&VectorUtilMemberTestItem::_type>( listItem, 9 ), 0 );
    SW_EXPECT_EQUAL( sw::ContainerUtil::countIf( listItem, []( const VectorUtilMemberTestItem& item )
    { return item._id == 1 && item._type == 7; } ),
                     1 );
    SW_EXPECT_EQUAL( sw::ContainerUtil::countIf( listItem, []( const VectorUtilMemberTestItem& item )
    { return item._type > 9; } ),
                     0 );

    const sw::optional<uint32> typeIndex = sw::VectorUtil::findIndexIf<uint32>( listItem, []( const VectorUtilMemberTestItem& item )
    { return item._type == 8; } );
    SW_REQUIRE_TRUE( typeIndex.has_value() );
    SW_EXPECT_EQUAL( uint32{ 2 }, *typeIndex );
    SW_EXPECT_FALSE( sw::VectorUtil::findIndexIf( listItem, []( const VectorUtilMemberTestItem& item )
    { return item._type == 9; } )
                         .has_value() );

    sw::vector<VectorUtilMemberTestItem> listRemove = listItem;
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::VectorUtil::removeSingleBy<&VectorUtilMemberTestItem::_id>( listRemove, 1 ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRemove.size() );
    SW_EXPECT_EQUAL( 2, listRemove[0]._id ); // 첫 일치만 지우고 남은 순서는 지킨다
    SW_EXPECT_EQUAL( 8, listRemove[1]._type );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::VectorUtil::removeSingleBy<&VectorUtilMemberTestItem::_id>( listRemove, 9 ) );

    const VectorUtilMemberTestItem* pDuplicate = sw::VectorUtil::findDuplicateBy<&VectorUtilMemberTestItem::_id>( listItem );
    SW_REQUIRE_NOT_NULL( pDuplicate );
    SW_EXPECT_EQUAL( pDuplicate->_type, 8 );
    SW_EXPECT_TRUE( sw::VectorUtil::findDuplicateBy<&VectorUtilMemberTestItem::_type>( sw::vector<VectorUtilMemberTestItem>{
                        {1, 7},
                        {2, 8}
    } ) == nullptr );
}

/**
 * @brief [VectorUtilTest] removeAtSwapTracked 는 끝 원소를 빈 자리로 옮기고 그 번호를 고치며, 지운 원소의 번호는 notRegistered 가 된다(nullptr 칸은 건너뛴다)
 */
SW_TEST_CASE( VectorUtilTest, RemoveAtSwapTrackedFixesMovedSlot )
{
    constexpr uint32      kNone = 99;
    SlotItem              first{ 0 };
    SlotItem              second{ 1 };
    SlotItem              third{ 2 };
    sw::vector<SlotItem*> list{ &first, &second, &third };
    sw::VectorUtil::removeAtSwapTracked( list, first, &SlotItem::_slot, kNone );
    SW_REQUIRE_EQUAL( size_t{ 2 }, list.size() );
    SW_EXPECT_TRUE( list[0] == &third );
    SW_EXPECT_EQUAL( uint32{ 0 }, third._slot );
    SW_EXPECT_EQUAL( kNone, first._slot );

    sw::VectorUtil::removeAtSwapTracked( list, second, &SlotItem::_slot, kNone ); // 끝 원소를 지우면 옮길 것이 없다
    SW_REQUIRE_EQUAL( size_t{ 1 }, list.size() );
    SW_EXPECT_EQUAL( kNone, second._slot );

    first._slot = 0;
    sw::vector<SlotItem*> listWithHole{ &first, nullptr };
    sw::VectorUtil::removeAtSwapTracked( listWithHole, first, &SlotItem::_slot, kNone );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listWithHole.size() );
    SW_EXPECT_TRUE( listWithHole[0] == nullptr );
}

/**
 * @brief [VectorUtilTest] keepLast 는 뒤에서 상한만큼만 남기고(0 이하면 비움, 길이보다 크면 그대로), pushKeepingLast 는 상한이 0 · 1 이어도 새 원소 하나를 남긴다
 */
SW_TEST_CASE( VectorUtilTest, KeepLastAndPushKeepingLastTrimFromTheFront )
{
    const sw::vector<int32> listAll{ 1, 2, 3, 4 };
    const sw::vector<int32> listLastTwo{ 3, 4 };
    sw::vector<int32>       list = listAll;
    sw::VectorUtil::keepLast( list, 9 ); // 상한이 길이보다 크면 그대로
    SW_EXPECT_TRUE( list == listAll );
    sw::VectorUtil::keepLast( list, 2 );
    SW_EXPECT_TRUE( list == listLastTwo );
    sw::VectorUtil::keepLast( list, -1 );
    SW_EXPECT_TRUE( list.empty() );
    sw::vector<int32> listZero = listAll;
    sw::VectorUtil::keepLast( listZero, 0 );
    SW_EXPECT_TRUE( listZero.empty() );

    const sw::vector<int32> listOnlyNew{ 9 };
    for ( const int32 maxCount : { 0, 1 } )
    {
        sw::vector<int32> listSingle{ 7, 8 };
        sw::VectorUtil::pushKeepingLast( listSingle, 9, maxCount );
        SW_EXPECT_TRUE( listSingle == listOnlyNew );
    }
    const sw::vector<int32> listLastThree{ 2, 3, 4 };
    sw::vector<int32>       listRecent;
    for ( const int32 value : { 1, 2, 3, 4 } )
    {
        sw::VectorUtil::pushKeepingLast( listRecent, value, 3 );
    }
    SW_EXPECT_TRUE( listRecent == listLastThree ); // 넷째를 넣으면 첫째가 빠진다
}

/**
 * @brief [VectorUtilTest] findLastIndexIf 는 맞는 것 가운데 마지막 번호를(없으면 빈 값), removeSingle 은 같은 값 가운데 앞 하나만 지우고 남은 차례를 지킨다
 */
SW_TEST_CASE( VectorUtilTest, FindLastIndexIfAndRemoveSingleTouchOneElement )
{
    const sw::vector<int32> list{ 5, 8, 5, 3 };
    const auto              isFive = []( int32 value )
    { return value == 5; };
    const auto isNine = []( int32 value )
    { return value == 9; };
    const auto last = sw::VectorUtil::findLastIndexIf( list, isFive );
    SW_REQUIRE_TRUE( last.has_value() );
    SW_EXPECT_EQUAL( size_t{ 2 }, *last );
    SW_EXPECT_FALSE( sw::VectorUtil::findLastIndexIf( list, isNine ).has_value() );
    const auto lastSigned = sw::VectorUtil::findLastIndexIf<int32>( list, isFive ); // 번호 형식을 고른다
    SW_REQUIRE_TRUE( lastSigned.has_value() );
    SW_EXPECT_EQUAL( 2, *lastSigned );

    const sw::vector<int32> listAfterRemove{ 8, 5, 3 };
    sw::vector<int32>       listRemove = list;
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::VectorUtil::removeSingle( listRemove, 5 ) );
    SW_EXPECT_TRUE( listRemove == listAfterRemove );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::VectorUtil::removeSingle( listRemove, 9 ) );
    SW_EXPECT_TRUE( listRemove == listAfterRemove );
}

/**
 * @brief [VectorUtilTest] 정렬한 목록의 lowerBoundBy 는 같은 키의 첫 자리(모두 작으면 끝)를, findSortedBy 는 있는 키의 첫 원소를(사이 값 · 빈 목록이면 nullptr) 낸다
 */
SW_TEST_CASE( VectorUtilTest, SortedSearchesFindTheFirstOfAKey )
{
    sw::vector<KeyedItem> listItem{
        {1, 0, 0},
        {3, 0, 1},
        {3, 0, 2},
        {7, 0, 3}
    };
    const auto first = sw::VectorUtil::lowerBoundBy<&KeyedItem::_id>( listItem, 3 );
    SW_REQUIRE_TRUE( first != listItem.end() );
    SW_EXPECT_EQUAL( 1, first->_order );
    SW_EXPECT_TRUE( sw::VectorUtil::lowerBoundBy<&KeyedItem::_id>( listItem, 9 ) == listItem.end() );
    SW_EXPECT_TRUE( sw::VectorUtil::lowerBoundBy<&KeyedItem::_id>( listItem, 0 ) == listItem.begin() );
    const auto between = sw::VectorUtil::lowerBoundBy<&KeyedItem::_id>( listItem, 5 ); // 사이 값은 넣을 자리
    SW_REQUIRE_TRUE( between != listItem.end() );
    SW_EXPECT_EQUAL( 3, between->_order );

    SW_EXPECT_TRUE( sw::VectorUtil::findSortedBy<&KeyedItem::_id>( listItem, 7 ) == &listItem[3] );
    SW_EXPECT_TRUE( sw::VectorUtil::findSortedBy<&KeyedItem::_id>( listItem, 3 ) == &listItem[1] );
    SW_EXPECT_TRUE( sw::VectorUtil::findSortedBy<&KeyedItem::_id>( listItem, 5 ) == nullptr );
    sw::vector<KeyedItem> listEmpty;
    SW_EXPECT_TRUE( sw::VectorUtil::findSortedBy<&KeyedItem::_id>( listEmpty, 1 ) == nullptr );
}

/**
 * @brief [VectorUtilTest] findMaxIndex 는 음수 점수만 있어도 번호를 내고, 후보가 없으면 -1, 동점이면 첫 번호와 `_bTied`, 뒤에 더 큰 점수가 오면 동점을 푼다
 */
SW_TEST_CASE( VectorUtilTest, FindMaxIndexReportsTiesAndSkipsNonCandidates )
{
    const auto findMax = []( const sw::vector<int32>& listScore, int32 skippedIndex )
    {
        return sw::VectorUtil::findMaxIndex( static_cast<int32>( listScore.size() ), [&listScore]( int32 index )
        { return listScore[static_cast<size_t>( index )]; }, [skippedIndex]( int32 index )
        { return index != skippedIndex; } );
    };
    constexpr int32         kNoSkip = -1;
    const sw::vector<int32> listNegative{ -5, -2, -9 };
    const sw::vector<int32> listTied{ 4, 4, 1 };
    const sw::vector<int32> listTiedThenHigher{ 4, 4, 6 };
    const sw::vector<int32> listEmpty;

    const sw::VectorUtil::MaxIndexResult negative = findMax( listNegative, kNoSkip );
    SW_EXPECT_EQUAL( 1, negative._index );
    SW_EXPECT_FALSE( negative._bTied );
    SW_EXPECT_EQUAL( 1, negative.findUniqueIndex() );

    const sw::VectorUtil::MaxIndexResult none = findMax( listEmpty, kNoSkip );
    SW_EXPECT_EQUAL( -1, none._index );
    SW_EXPECT_EQUAL( -1, none.findUniqueIndex() );

    const sw::VectorUtil::MaxIndexResult tied = findMax( listTied, kNoSkip );
    SW_EXPECT_EQUAL( 0, tied._index );
    SW_EXPECT_TRUE( tied._bTied );
    SW_EXPECT_EQUAL( -1, tied.findUniqueIndex() );

    const sw::VectorUtil::MaxIndexResult higher = findMax( listTiedThenHigher, kNoSkip );
    SW_EXPECT_EQUAL( 2, higher._index );
    SW_EXPECT_FALSE( higher._bTied );

    const sw::VectorUtil::MaxIndexResult skipped = findMax( listTiedThenHigher, 2 ); // 후보가 아닌 번호의 점수는 견주지 않는다
    SW_EXPECT_EQUAL( 0, skipped._index );
    SW_EXPECT_TRUE( skipped._bTied );
}

/**
 * @brief [VectorUtilTest] hasLaterDuplicateBy 는 겹친 것 가운데 앞 원소에서만 참이고, sortRange 는 준 구간만 정렬하며 Stable 이면 같은 키의 차례를 지킨다
 */
SW_TEST_CASE( VectorUtilTest, LaterDuplicateAndSortRangeLookOnlyAtTheirPart )
{
    const sw::vector<KeyedItem> listDuplicate{
        {1, 0, 0},
        {2, 0, 1},
        {1, 0, 2}
    };
    SW_EXPECT_TRUE( sw::VectorUtil::hasLaterDuplicateBy<&KeyedItem::_id>( listDuplicate, 0 ) );
    SW_EXPECT_FALSE( sw::VectorUtil::hasLaterDuplicateBy<&KeyedItem::_id>( listDuplicate, 1 ) );
    SW_EXPECT_FALSE( sw::VectorUtil::hasLaterDuplicateBy<&KeyedItem::_id>( listDuplicate, 2 ) );

    // 앞 둘은 두고 꼬리 넷만 `_id` 로 정렬한다. 같은 `_id` 는 넣은 차례(`_order`)가 그대로다.
    sw::vector<KeyedItem> listItem{
        {9, 0, 0},
        {8, 0, 1},
        {2, 0, 2},
        {1, 0, 3},
        {2, 0, 4},
        {1, 0, 5}
    };
    sw::VectorUtil::sortRange<sw::SortStability::Stable>( listItem.begin() + 2, listItem.end(), sw::Ascending<&KeyedItem::_id>{} );
    const int32 arrExpectedOrder[] = { 0, 1, 3, 5, 2, 4 };
    for ( size_t index = 0; index < listItem.size(); ++index )
    {
        SW_EXPECT_EQUAL( arrExpectedOrder[index], listItem[index]._order );
    }

    const sw::vector<int32> listSortedTail{ 9, 8, 1, 2, 3 };
    sw::vector<int32>       listNumber{ 9, 8, 3, 1, 2 };
    sw::VectorUtil::sortRange( listNumber.begin() + 2, listNumber.end() );
    SW_EXPECT_TRUE( listNumber == listSortedTail );
}

/**
 * @brief [VectorUtilTest] 원소를 도는 찾기는 원소마다 `size()` · `operator[]` 를 부르지 않는다(많아야 한 번) — 워커가 나눠 읽는 배열이 원소 수만큼 경합 감지기를 거치지 않게 한다
 */
SW_TEST_CASE( VectorUtilTest, SearchesDoNotTouchTheListPerElement )
{
    const AccessCountingList list;
    const auto               isLast = []( const KeyedItem& item )
    { return item._id == 4; };

    const sw::optional<size_t> index = sw::VectorUtil::findIndexIf( list, isLast );
    SW_REQUIRE_TRUE( index.has_value() );
    SW_EXPECT_EQUAL( size_t{ 3 }, *index );
    SW_EXPECT_EQUAL( 0, list._accessCount );

    SW_EXPECT_TRUE( sw::VectorUtil::findIf( list, isLast ) == &list._arrItem[3] );
    SW_EXPECT_EQUAL( 0, list._accessCount );

    SW_EXPECT_TRUE( sw::VectorUtil::findLastIndexIf( list, isLast ).has_value() );
    SW_EXPECT_EQUAL( 1, list._accessCount );

    list._accessCount = 0;
    SW_EXPECT_TRUE( sw::VectorUtil::findDuplicateBy<&KeyedItem::_id>( list ) == nullptr );
    SW_EXPECT_EQUAL( 1, list._accessCount );

    list._accessCount = 0;
    SW_EXPECT_FALSE( sw::VectorUtil::hasLaterDuplicateBy<&KeyedItem::_id>( list, 0 ) );
    SW_EXPECT_EQUAL( 1, list._accessCount );
}

SW_TEST_FILE_END()
