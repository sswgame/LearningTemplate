#include "pch.h"

#include "Core/Container/SortedTable.h"
#include "Core/Container/string.h"
#include "Core/TestFramework/TestCaseRegistration.h"

namespace
{
    // 줄 차례가 키 순이 아니어도 makeSortedTable 이 정렬한다.
    constexpr auto kArrCodeName = sw::makeSortedTable<uint32, const utf8*>( {
        {404u, "NotFound"},
        {200u,       "OK"},
        {301u,    "Moved"},
    } );
    static_assert( kArrCodeName.begin()[0]._key == 200u && kArrCodeName.begin()[2]._key == 404u, "makeSortedTable 은 키 순으로 정렬한다" );
    static_assert( kArrCodeName.find( 301u ) != nullptr && kArrCodeName.find( 302u ) == nullptr, "없는 키는 nullptr 이다" );
} // namespace

/**
 * @brief [SortedTableTest] 정렬 표의 찾기가 맨 앞 · 가운데 · 맨 뒤 · 범위 밖 키를 가른다
 */
SW_TEST_CASE( SortedTableTest, FindsEveryKeyAndRejectsMissingOnes )
{
    SW_EXPECT_TRUE( sw::string_view( *kArrCodeName.find( 200u ) ) == "OK" );
    SW_EXPECT_TRUE( sw::string_view( *kArrCodeName.find( 301u ) ) == "Moved" );
    SW_EXPECT_TRUE( sw::string_view( *kArrCodeName.find( 404u ) ) == "NotFound" );
    SW_EXPECT_TRUE( kArrCodeName.find( 100u ) == nullptr );
    SW_EXPECT_TRUE( kArrCodeName.find( 500u ) == nullptr );
}
