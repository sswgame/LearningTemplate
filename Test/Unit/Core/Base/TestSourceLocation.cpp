// SourceLocationTest — `sw::source_location` 이 기본 인자로 부른 자리를 담는지, 모르는 자리가 줄 0 인지 본다. std 구성(`SW_ENABLE_STL_SOURCE_LOCATION`)에서도 같은 테스트가 돈다.
#include "pch.h"

#include "Core/Base/source_location.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSourceLocation )

using namespace sw;

namespace
{
    static_assert( source_location{}.line() == 0 && source_location{}.column() == 0, "기본 생성한 자리는 모르는 자리다" );
    static_assert( source_location::current().line() > 0, "상수식에서도 자리를 담는다" );

    /** @brief 기본 인자로 부른 자리를 받아 그대로 돌려줍니다. */
    source_location findCaller( source_location location = source_location::current() ) { return location; }

    /** @brief 이름이 자리에 담기는지 보려고 둔 호출자입니다. */
    source_location callFromNamedFunction() { return findCaller(); }
} // namespace

/** @brief [SourceLocationTest] 기본 인자의 `current()` 는 받는 함수가 아닌 부른 줄 · 파일을 담는다 */
SW_TEST_CASE( SourceLocationTest, DefaultArgumentCarriesTheCaller )
{
    const source_location here   = source_location::current();
    const source_location caller = findCaller();
    SW_EXPECT_EQUAL( here.line() + 1, caller.line() );
    SW_EXPECT_TRUE( caller.column() > 0 );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( caller.file_name(), "TestSourceLocation.cpp" ), caller.file_name() );
}

/** @brief [SourceLocationTest] 함수 이름은 부른 함수의 것이다. 글의 꼴은 구현이 정하므로 든 이름만 본다 */
SW_TEST_CASE( SourceLocationTest, FunctionNameIsTheCallingFunction )
{
    const source_location location = callFromNamedFunction();
    SW_EXPECT_TRUE_MSG( StringUtil::contains( location.function_name(), "callFromNamedFunction" ), location.function_name() );
}

/** @brief [SourceLocationTest] 모르는 자리의 글은 널이 아닌 빈 글이라 받는 쪽이 널을 거르지 않아도 된다 */
SW_TEST_CASE( SourceLocationTest, UnknownSiteHasEmptyText )
{
    const source_location unknown;
    SW_REQUIRE_NOT_NULL( unknown.file_name() );
    SW_REQUIRE_NOT_NULL( unknown.function_name() );
    SW_EXPECT_TRUE( string_view( unknown.file_name() ).empty() );
    SW_EXPECT_TRUE( string_view( unknown.function_name() ).empty() );
}

SW_TEST_FILE_END()
