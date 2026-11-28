#include "pch.h"

#include "Core/Algorithm/MapUtil.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/TestFramework/ScopedAssertCapture.h"
#include "Core/TestFramework/TestCaseRegistration.h"

/**
 * @brief [MapUtilTest] 줄 차례가 키 순이 아니어도 찾기가 맨 앞 · 가운데 · 맨 뒤 키를 찾고, 없는 키는 nullptr 이다
 */
SW_TEST_CASE( MapUtilTest, FindsEveryKeyAndRejectsMissingOnes )
{
    const sw::map<uint32, const utf8*> mapCodeName = sw::MapUtil::makeUniqueKeyMap<sw::map<uint32, const utf8*>>( {
        {404, "NotFound"},
        {200,       "OK"},
        {301,    "Moved"},
    } );
    SW_EXPECT_EQUAL( size_t( 3 ), mapCodeName.size() );
    SW_EXPECT_EQUAL( 200u, mapCodeName.begin()->first );
    SW_EXPECT_TRUE( sw::string_view( *sw::MapUtil::findValue( mapCodeName, 200u ) ) == "OK" );
    SW_EXPECT_TRUE( sw::string_view( *sw::MapUtil::findValue( mapCodeName, 301u ) ) == "Moved" );
    SW_EXPECT_TRUE( sw::string_view( *sw::MapUtil::findValue( mapCodeName, 404u ) ) == "NotFound" );
    SW_EXPECT_TRUE( sw::MapUtil::findValue( mapCodeName, 100u ) == nullptr );
    SW_EXPECT_TRUE( sw::MapUtil::findValue( mapCodeName, 500u ) == nullptr );
}

/**
 * @brief [MapUtilTest] 같은 키가 두 줄이면 단언하고 먼저 온 줄을 남긴다
 * @details 맵의 초기화 리스트 생성은 겹친 줄을 조용히 버린다. 표를 만드는 자리에서 잡아야 뒤 줄이 사라진 것을 안다.
 */
SW_TEST_CASE( MapUtilTest, DuplicateKeyAsserts )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    sw::test::ScopedAssertCapture assertCapture;

    const sw::map<uint32, const utf8*> mapCodeName = sw::MapUtil::makeUniqueKeyMap<sw::map<uint32, const utf8*>>( {
        {200,    "OK"},
        {200, "Again"},
    } );
    SW_EXPECT_EQUAL( size_t( 1 ), mapCodeName.size() );
    SW_EXPECT_TRUE( sw::string_view( *sw::MapUtil::findValue( mapCodeName, 200u ) ) == "OK" );
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}
