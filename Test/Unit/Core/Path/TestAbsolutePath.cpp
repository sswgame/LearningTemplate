#include "pch.h"

#include "Core/File/PathText.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAbsolutePath )

// 엄격한 절대 경로 판정: 드라이브 상대 · 드라이브 없는 루트 · 상대 경로는 거절한다.

using namespace sw;

SW_TEST_CASE( AbsolutePathTest, RejectsRelativeAndHalfAbsolute )
{
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "Saved/x" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "./x" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "C:foo" ) );
    SW_EXPECT_FALSE( AbsolutePath::tryMake( "x/y" ).has_value() );
}

#if defined( SW_PLATFORM_WINDOWS )
SW_TEST_CASE( AbsolutePathTest, WindowsShapes )
{
    SW_EXPECT_TRUE( AbsolutePath::isStrictAbsolute( "C:/a" ) );
    SW_EXPECT_TRUE( AbsolutePath::isStrictAbsolute( "d:\\a" ) );
    SW_EXPECT_TRUE( AbsolutePath::isStrictAbsolute( "//server/share" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "\\foo" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "///x" ) );
    // 장치 이름 공간은 파일 경로가 아니다(원시 디스크가 쓰기 문까지 가지 않게). 이름이 `.` 으로 시작하는 서버는 받는다.
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "//./PhysicalDrive0" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "\\\\.\\PhysicalDrive0" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "//?/C:/x" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "//." ) );
    SW_EXPECT_TRUE( AbsolutePath::isStrictAbsolute( "//.hidden/share" ) );

    const optional<AbsolutePath> path = AbsolutePath::tryMake( "C:\\Work\\Out" );
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_EQUAL( string( "C:/Work/Out" ), path->str() ); // 구분자를 맞추고 대소문자는 그대로
    const optional<AbsolutePath> serverPath = AbsolutePath::tryMake( "\\\\server\\share\\\\a\\.\\b\\" );
    SW_REQUIRE_TRUE( serverPath.has_value() );
    SW_EXPECT_EQUAL( string( "//server/share/a/b" ), serverPath->str() ); // UNC 뿌리는 남기고 뒤만 정규화한다
}
#elif defined( SW_PLATFORM_POSIX )
SW_TEST_CASE( AbsolutePathTest, PosixShapes )
{
    SW_EXPECT_TRUE( AbsolutePath::isStrictAbsolute( "/a" ) );
    SW_EXPECT_FALSE( AbsolutePath::isStrictAbsolute( "C:/a" ) );
}
#else
    #error "Unsupported platform"
#endif

SW_TEST_CASE( AbsolutePathTest, ResolveJoinsRelativeToTheGivenBase )
{
#if defined( SW_PLATFORM_POSIX )
    const optional<AbsolutePath> base     = AbsolutePath::tryMake( "/work" );
    const string                 expected = "/work/out/a.log";
#elif defined( SW_PLATFORM_WINDOWS )
    const optional<AbsolutePath> base     = AbsolutePath::tryMake( "C:/work" );
    const string                 expected = "C:/work/out/a.log";
#else
    #error "Unsupported platform"
#endif
    SW_REQUIRE_TRUE( base.has_value() );
    const optional<AbsolutePath> relative = AbsolutePath::tryResolve( "out/a.log", *base );
    SW_REQUIRE_TRUE( relative.has_value() );
    SW_EXPECT_EQUAL( expected, relative->str() );
    SW_EXPECT_TRUE( AbsolutePath::tryResolve( base->str(), *base ) == base ); // 절대면 그대로
    SW_EXPECT_FALSE( AbsolutePath::tryResolve( "", *base ).has_value() );
#if defined( SW_PLATFORM_POSIX )
    const optional<AbsolutePath> colonName = AbsolutePath::tryResolve( "C:foo", *base ); // POSIX 에는 드라이브가 없어 `:` 가 든 이름이다
    SW_REQUIRE_TRUE( colonName.has_value() );
    SW_EXPECT_EQUAL( string( "/work/C:foo" ), colonName->str() );
#elif defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_FALSE( AbsolutePath::tryResolve( "C:foo", *base ).has_value() ); // 드라이브 상대
#else
    #error "Unsupported platform"
#endif
}

SW_TEST_CASE( AbsolutePathTest, ResolveCollapsesDotSegments )
{
#if defined( SW_PLATFORM_POSIX )
    const optional<AbsolutePath> base        = AbsolutePath::tryMake( "/work/bin" );
    const string                 expected    = "/work/cooked/engine";
    const string                 absoluteDot = "/work/bin/../cooked/./engine";
#elif defined( SW_PLATFORM_WINDOWS )
    const optional<AbsolutePath> base        = AbsolutePath::tryMake( "C:/work/bin" );
    const string                 expected    = "C:/work/cooked/engine";
    const string                 absoluteDot = "C:\\work\\bin\\..\\cooked\\.\\engine";
#else
    #error "Unsupported platform"
#endif
    SW_REQUIRE_TRUE( base.has_value() );
    // `--cooked-dir=../Cooked` 가 `..` 를 단 채 남으면 포함 판정이 스테이징 파일을 모두 밖으로 봐 팩에서 뺐다.
    const optional<AbsolutePath> relative = AbsolutePath::tryResolve( "../cooked/./engine/", *base );
    SW_REQUIRE_TRUE( relative.has_value() );
    SW_EXPECT_EQUAL( expected, relative->str() );
    const optional<AbsolutePath> absolute = AbsolutePath::tryResolve( absoluteDot, *base );
    SW_REQUIRE_TRUE( absolute.has_value() );
    SW_EXPECT_EQUAL( expected, absolute->str() );
    SW_EXPECT_FALSE( AbsolutePath::tryResolve( "../../../x", *base ).has_value() ); // 뿌리 위
}

namespace
{
    /** @brief 기대 경로 글을 잇습니다(`string` 의 `+` 는 지웠다). */
    string concat( const string& head, string_view tail )
    {
        string text = head;
        text.append( tail.data(), tail.size() );
        return text;
    }
} // namespace

// 만드는 자리에서 정규화한다 - 같은 파일을 가리키는 글은 같은 값이다(`==` · 포함 판정). 대소문자는 바꾸지 않는다(POSIX · 팩은 가린다).
SW_TEST_CASE( AbsolutePathTest, MakeNormalizesSeparatorsDotSegmentsAndSlashes )
{
#if defined( SW_PLATFORM_POSIX )
    const string root = "/";
#elif defined( SW_PLATFORM_WINDOWS )
    const string root = "C:/";
#else
    #error "Unsupported platform"
#endif
    struct Row
    {
        string_view _input;
        string_view _expected; ///< 뿌리 뒤 기대 글
    };
    const Row arrRow[] = {
        {            "Work/Out", "Work/Out"}, // 이미 정규형
        {           "Work//Out", "Work/Out"}, // 중복 구분자
        {           "Work/Out/", "Work/Out"}, // 끝 구분자
        {        "Work/./Out/.", "Work/Out"}, // `.` 구간
        {"Work/Tmp/../Out/x/..", "Work/Out"}, // `..` 구간
        {         "Work\\Out\\", "Work/Out"}, // 역슬래시
        {                    "",         ""}, // 뿌리뿐
        {                "a/..",         ""}, // 뿌리로 돌아온다
    };
    for ( const Row& row : arrRow )
    {
        const optional<AbsolutePath> path = AbsolutePath::tryMake( concat( root, row._input ) );
        SW_REQUIRE_TRUE( path.has_value() );
        SW_EXPECT_EQUAL( concat( root, row._expected ), path->str() );
    }
    SW_EXPECT_FALSE( AbsolutePath::tryMake( concat( root, ".." ) ).has_value() );      // 뿌리 위
    SW_EXPECT_FALSE( AbsolutePath::tryMake( concat( root, "a/../.." ) ).has_value() ); // 뿌리 위
}

SW_TEST_CASE( AbsolutePathTest, JoinNormalizesAndRejectsEscapingAboveTheBase )
{
#if defined( SW_PLATFORM_POSIX )
    const optional<AbsolutePath> base     = AbsolutePath::tryMake( "/work/out/" );
    const string                 root     = "/";
    const string                 baseText = "/work";
#elif defined( SW_PLATFORM_WINDOWS )
    const optional<AbsolutePath> base     = AbsolutePath::tryMake( "C:\\work\\out\\" );
    const string                 root     = "C:/";
    const string                 baseText = "C:/work";
#else
    #error "Unsupported platform"
#endif
    SW_REQUIRE_TRUE( base.has_value() );
    // 구분자 · 끝 구분자 · 앞 구분자 · 빈 구간 · `.` 는 맞추고, 이은 부분 안의 `..` 는 푼다
    SW_EXPECT_EQUAL( concat( baseText, "/out/a/b.txt" ), base->join( "a\\b.txt" ).str() );
    SW_EXPECT_EQUAL( concat( baseText, "/out/a/c" ), base->join( "/a//./b/../c/" ).str() );
    SW_EXPECT_EQUAL( concat( baseText, "/out" ), base->join( "" ).str() );
    SW_EXPECT_EQUAL( concat( baseText, "/out/x/y" ), base->join( "x" ).join( "y" ).str() );
    // 이 경로 위로 올라가면 빈 경로이고, 그 값을 받은 I/O 는 실패한다
    SW_EXPECT_TRUE( base->join( ".." ).empty() );
    SW_EXPECT_TRUE( base->join( "a/../../b" ).empty() );
    SW_EXPECT_TRUE( base->join( "a/../.." ).empty() );
    SW_EXPECT_TRUE( base->join( string_view( "a\0b", 3 ) ).empty() );
    SW_EXPECT_TRUE( base->join( "" ).join( ".." ).empty() );
    // 뿌리에 잇기 · 뿌리에서 `..` 는 뿌리 밑으로 내려가지 않는다
    const optional<AbsolutePath> rootPath = AbsolutePath::tryMake( root );
    SW_REQUIRE_TRUE( rootPath.has_value() );
    SW_EXPECT_EQUAL( concat( root, "a" ), rootPath->join( "a" ).str() );
    SW_EXPECT_EQUAL( root, rootPath->join( "a/.." ).str() );
    SW_EXPECT_TRUE( rootPath->join( ".." ).empty() );
}

SW_TEST_CASE( AbsolutePathTest, ParentFollowsDirectoryPartRules )
{
#if defined( SW_PLATFORM_POSIX )
    const string root = "/";
#elif defined( SW_PLATFORM_WINDOWS )
    const string root = "C:/";
#else
    #error "Unsupported platform"
#endif
    const optional<AbsolutePath> file = AbsolutePath::tryMake( concat( root, "baseText/out/a.txt" ) );
    SW_REQUIRE_TRUE( file.has_value() );
    SW_EXPECT_EQUAL( concat( root, "baseText/out" ), file->getParent().str() );
    SW_EXPECT_EQUAL( concat( root, "baseText" ), file->getParent().getParent().str() );
    SW_EXPECT_EQUAL( root, file->getParent().getParent().getParent().str() );        // 부모가 뿌리면 뿌리
    SW_EXPECT_TRUE( file->getParent().getParent().getParent().getParent().empty() ); // 뿌리의 부모는 없다
    const optional<AbsolutePath> folder = AbsolutePath::tryMake( concat( root, "baseText/out/" ) );
    SW_REQUIRE_TRUE( folder.has_value() );
    SW_EXPECT_EQUAL( concat( root, "baseText" ), folder->getParent().str() ); // 끝 구분자는 무시한다
}

SW_TEST_CASE( AbsolutePathTest, AppendSuffixNamesASidecarAndRejectsComponentChanges )
{
#if defined( SW_PLATFORM_POSIX )
    const string root = "/";
#elif defined( SW_PLATFORM_WINDOWS )
    const string root = "C:/";
#else
    #error "Unsupported platform"
#endif
    const optional<AbsolutePath> file = AbsolutePath::tryMake( concat( root, "baseText/hit.ogg" ) );
    SW_REQUIRE_TRUE( file.has_value() );
    SW_EXPECT_EQUAL( concat( root, "baseText/hit.ogg.meta" ), file->appendSuffix( ".meta" ).str() );
    SW_EXPECT_TRUE( file->appendSuffix( "" ) == *file );
    SW_EXPECT_TRUE( file->appendSuffix( "/x" ).empty() ); // 성분을 바꾸는 접미사는 join 의 일이다
    SW_EXPECT_TRUE( file->appendSuffix( "\\x" ).empty() );
    const optional<AbsolutePath> rootPath = AbsolutePath::tryMake( root );
    SW_REQUIRE_TRUE( rootPath.has_value() );
    SW_EXPECT_TRUE( rootPath->appendSuffix( ".meta" ).empty() ); // 뿌리는 이름이 없다

    // 확장자 떼기는 마지막 성분의 점만 본다. 폴더 이름의 점은 확장자가 아니고, 점으로 시작하는 이름은 이름 전체가 확장자다(PathRules · 언리얼 FPaths::GetExtension).
    SW_EXPECT_EQUAL( concat( root, "baseText/hit" ), file->removeExtension().str() );
    const AbsolutePath dottedFolder = file->getParent().join( "v1.2/tool" );
    SW_EXPECT_TRUE( dottedFolder.removeExtension() == dottedFolder );
    const AbsolutePath hiddenName = file->getParent().join( ".clang-format" );
    SW_EXPECT_TRUE( hiddenName.removeExtension() == file->getParent() );
    SW_EXPECT_TRUE( file->removeExtension().appendSuffix( ".wav" ) == file->getParent().join( "hit.wav" ) );
}

/**
 * @brief 형식 비교 `isSamePath` 는 글 비교(`PathText::isSameDiskPath`)와 같은 답이다 — 대소문자는 OS 규칙, 길이 · 이름이 다르면 다르다, 뿌리.
 * @details 변이: 대소문자를 늘 접거나 늘 가리면 Windows · POSIX 가운데 한쪽에서 `Work/Out` 짝이 갈려 진다. 길이 검사를 빼면 `Work/Out` · `Work/Out2` 짝이 진다.
 */
SW_TEST_CASE( AbsolutePathTest, IsSamePathFollowsTheDiskRule )
{
#if defined( SW_PLATFORM_POSIX )
    const string root = "/";
#elif defined( SW_PLATFORM_WINDOWS )
    const string root = "C:/";
#else
    #error "Unsupported platform"
#endif
    const string_view arrPair[][2] = {
        { "Work/Out", "work/out" },
        { "Work/Out", "Work/Out/" },
        { "Work/Out", "Work\\Out" },
        { "Work/Out", "Work/Out2" },
        { "Work/Out", "Work/Ouu" },
        {         "",        "a/.." },
    };
    for ( const auto& pair : arrPair )
    {
        const optional<AbsolutePath> left  = AbsolutePath::tryMake( concat( root, pair[0] ) );
        const optional<AbsolutePath> right = AbsolutePath::tryMake( concat( root, pair[1] ) );
        SW_REQUIRE_TRUE( left.has_value() && right.has_value() );
        const bool bByText = PathText::isSameDiskPath( left->str(), right->str() );
        SW_EXPECT_EQUAL( bByText, left->isSamePath( *right ) );
        SW_EXPECT_EQUAL( bByText, right->isSamePath( *left ) );
    }
    const optional<AbsolutePath> upper = AbsolutePath::tryMake( concat( root, "Work/Out" ) );
    const optional<AbsolutePath> lower = AbsolutePath::tryMake( concat( root, "work/out" ) );
    SW_REQUIRE_TRUE( upper.has_value() && lower.has_value() );
    SW_EXPECT_EQUAL( PathRules::kPathsAreCaseInsensitive, upper->isSamePath( *lower ) );
    SW_EXPECT_FALSE( *upper == *lower ); // `==` 는 정렬과 같은 바이트 비교로 남는다
}

SW_TEST_FILE_END()
