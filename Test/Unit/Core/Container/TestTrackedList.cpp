#include "pch.h"

#include "Core/Container/TrackedList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTrackedList )

using namespace sw;

namespace
{
    /** @brief 비공개 번호 칸을 별칭으로만 여는 원소입니다(운영 형식과 같은 꼴). */
    class TrackedItem
    {
    private:
        uint32 _index{ constant::InvalidIndex::kUint32 };

    public:
        using List = TrackedList<TrackedItem, &TrackedItem::_index>;
    };
} // namespace

/** @brief [TrackedListTest] 가운데를 빼면 끝 원소가 그 자리로 오고 번호도 따라가 이어서 뺄 수 있다 */
SW_TEST_CASE( TrackedListTest, RemoveMovesTheLastItemAndItsIndex )
{
    TrackedItem       first;
    TrackedItem       second;
    TrackedItem       third;
    TrackedItem::List list;
    SW_EXPECT_TRUE( list.add( first ) );
    SW_EXPECT_TRUE( list.add( second ) );
    SW_EXPECT_TRUE( list.add( third ) );
    SW_EXPECT_FALSE( list.add( second ) );

    SW_EXPECT_TRUE( list.remove( first ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, list.size() );
    SW_EXPECT_TRUE( list.getItems()[0] == &third );
    SW_EXPECT_TRUE( list.getItems()[1] == &second );
    SW_EXPECT_FALSE( list.remove( first ) );

    SW_EXPECT_TRUE( list.remove( third ) );
    SW_EXPECT_TRUE( list.contains( second ) );
    SW_EXPECT_TRUE( list.add( first ) ); // 빠진 원소는 다시 든다
    SW_REQUIRE_EQUAL( size_t{ 2 }, list.size() );
    SW_EXPECT_TRUE( list.getItems()[1] == &first );
}

/** @brief [TrackedListTest] 다른 목록에 든 원소는 넣지도 빼지도 않는다 */
SW_TEST_CASE( TrackedListTest, ItemBelongsToOneList )
{
    TrackedItem       item;
    TrackedItem::List owner;
    TrackedItem::List other;
    SW_EXPECT_TRUE( owner.add( item ) );
    SW_EXPECT_FALSE( other.add( item ) );
    SW_EXPECT_FALSE( other.remove( item ) );
    SW_EXPECT_TRUE( owner.contains( item ) );
}

SW_TEST_FILE_END()
