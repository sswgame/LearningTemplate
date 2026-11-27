// PathRules — 경로 글 규칙의 몸통: 뿌리 길이, 끝 구분자, 부모, 확장자 점. 형식 경로(DiskPath)와 경로 글(PathText)이 이 하나를 쓴다.
#include "pch.h"

#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"
#include "Core/TestFramework/TestCaseRegistration.h"

using namespace sw;

/** @brief [PathRulesTest] 부모는 끝 구분자를 무시하고, 부모가 뿌리면 뿌리를 남기며, 뿌리 · 한 구간은 부모가 없다 */
SW_TEST_CASE( PathRulesTest, ParentKeepsRootAndStopsThere )
{
    SW_EXPECT_EQUAL( size_t{ 1 }, PathRules::findParentLength( "/a" ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, PathRules::findParentLength( "/a/b/" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, PathRules::findParentLength( "a/b" ) );
    SW_EXPECT_TRUE( PathRules::findParentLength( "/" ) == string_view::npos );
    SW_EXPECT_TRUE( PathRules::findParentLength( "a" ) == string_view::npos );
    SW_EXPECT_TRUE( PathRules::findParentLength( "" ) == string_view::npos );
#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_EQUAL( size_t{ 3 }, PathRules::findParentLength( "C:/a" ) );
    SW_EXPECT_TRUE( PathRules::findParentLength( "C:\\" ) == string_view::npos );
    SW_EXPECT_EQUAL( size_t{ 9 }, PathRules::findParentLength( "//server/share" ) ); // UNC 뿌리 `//server/`
#endif
}

/** @brief [PathRulesTest] 끝 구분자는 모두 떼되 뿌리는 남기고, 확장자 점은 파일 이름 안의 마지막 점이다 */
SW_TEST_CASE( PathRulesTest, TrimAndExtensionDot )
{
    SW_EXPECT_TRUE( PathRules::trimTrailingSlashes( "a//" ) == "a" );
    SW_EXPECT_TRUE( PathRules::trimTrailingSlashes( "/" ) == "/" );
    SW_EXPECT_EQUAL( size_t{ 7 }, PathRules::findExtensionDot( "dir/a.b.json" ) );
    SW_EXPECT_TRUE( PathRules::findExtensionDot( "dir.x/name" ) == string_view::npos ); // 폴더 이름의 점은 확장자가 아니다
    SW_EXPECT_EQUAL( size_t{ 4 }, PathRules::findExtensionDot( "dir/.gitignore" ) );    // 점으로 시작하는 이름은 이름 전체가 확장자다
}

/** @brief [PathRulesTest] 형식 경로의 부모 · 확장자 떼기가 같은 규칙을 따른다 */
SW_TEST_CASE( PathRulesTest, DiskPathFollowsTheSameRules )
{
#if defined( SW_PLATFORM_WINDOWS )
    const optional<AbsolutePath> path = AbsolutePath::tryMake( "C:/dir/name.txt" );
#elif defined( SW_PLATFORM_POSIX )
    const optional<AbsolutePath> path = AbsolutePath::tryMake( "/dir/name.txt" );
#else
    #error "Unsupported platform"
#endif
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_TRUE( path->getParent().str() == path->str().substr( 0, PathRules::findParentLength( path->str() ) ) );
    SW_EXPECT_TRUE( path->removeExtension().str() == path->str().substr( 0, PathRules::findExtensionDot( path->str() ) ) );
    SW_EXPECT_TRUE( path->getParent().getParent().getParent().empty() ); // 뿌리의 부모는 빈 경로다
}
