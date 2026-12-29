#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/File/PlatformFileSystem.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/ScopedEnvironmentVariable.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/File/PlatformFileUtilTestAccess.h"

#include <type_traits>

#if defined( SW_PLATFORM_LINUX )
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace sw
{
    /** @struct FileWritePolicyTestAccess @brief `FileWritePolicy` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FileWritePolicyTestAccess
    {
        static FileWritePolicy::CheckoutRuleSuspension suspendCheckoutRule() { return FileWritePolicy::suspendCheckoutRule(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestFile )

// 파일 도우미 — 경로 문자열(이름 · 폴더 · 확장자 · 절대 판정), 읽기 · 쓰기(대소문자 · 한글 경로 · 원자적 바꿔 끼우기 · 실패 · 범위),
// 폴더 만들기 · 막힌 폴더, 스탬프, 수집 · 순회, 읽기 전용, 대소문자 무시 풀기, 덧붙이기, 쓰기 게이트.

namespace
{
    /** @brief 모든 쓰기를 거절하는 쓰기 게이트입니다(`FileWritePolicy::registerWriteFilter`). */
    sw::expected<void> rejectEveryWrite( const sw::FileWriteTarget& target )
    {
        return sw::unexpected( sw::Error{ sw::ErrorType::Unsupported, "test gate refuses every write", target.getPath().str() } );
    }

    // 경로 구간 판정은 접은 형식만 받는다 — 범용 글(`toLower` 결과 · 키에서 꺼낸 `str()`)이 들어가면 컴파일 오류여야 한다(리눅스에서 대소문자만 다른 바깥 폴더를 안으로 봤다).
    template <typename TPath, typename TComponent, typename = void>
    struct IsComponentCheckCallable : std::false_type
    {
    };
    template <typename TPath, typename TComponent>
    struct IsComponentCheckCallable<TPath, TComponent, std::void_t<decltype( std::declval<TPath>().isAtOrUnderComponent( std::declval<TComponent>() ) )>> : std::true_type
    {
    };
    static_assert( IsComponentCheckCallable<sw::string, sw::string_view>::value == false, "a plain string must not reach the path component check" );
    static_assert( IsComponentCheckCallable<sw::ComparableDiskPath, sw::string>::value == false, "a disk path compares only with a disk path folded the same way" );
    static_assert( IsComponentCheckCallable<sw::PathKey, sw::ComparableDiskPath>::value == false, "a resource key and a disk path do not mix" );
    static_assert( IsComponentCheckCallable<sw::ComparableDiskPath, sw::ComparableDiskPath>::value, "disk paths folded by the OS rule compare" );
    static_assert( IsComponentCheckCallable<sw::PathKey, sw::string_view>::value, "a resource key compares with an id component" );

    void ignoreDeviceReadForTest( void*, size_t )
    {
    }
    void ignoreFileOpenedForTest( void*, const sw::DiskPath&, size_t )
    {
    }
    void ignoreFileWrittenForTest( void*, const sw::AbsolutePath& )
    {
    }
    /** @brief 아무것도 하지 않는 읽기 · 쓰기 관찰자입니다(칸의 주인만 본다 — 케이스는 사본마다 주소가 다른 것을 쓴다). */
    constexpr sw::FileReadListener  kSilentReadObserverForTest{ nullptr, &ignoreDeviceReadForTest, &ignoreFileOpenedForTest };
    constexpr sw::FileWriteListener kSilentWriteObserverForTest{ nullptr, &ignoreFileWrittenForTest };

    sw::expected<void> allowEveryWriteForTest( const sw::FileWriteTarget& )
    {
        return {};
    }

    /** @brief 모든 자리를 버전 관리 트리로 보는 체크아웃 규칙입니다. */
    bool lockEveryPathForTest( sw::string_view )
    {
        return true;
    }

    /** @brief 어떤 자리도 버전 관리 트리로 보지 않는 체크아웃 규칙입니다. */
    bool lockNoPathForTest( sw::string_view )
    {
        return false;
    }
} // namespace

/**
 * @brief [FileTest] FileUtil 경로 동작
 */
SW_TEST_CASE( FileTest, FileUtilPathOperations )
{
    sw::string fullPath = "Projects/Sample/TestFile.txt";
    sw::string fileName{ sw::PathUtil::getFileNamePart( fullPath ) };
    SW_EXPECT_EQUAL( sw::string( "TestFile.txt" ), fileName );

    sw::string dirName{ sw::PathUtil::getFolderPart( fullPath ) };
    SW_EXPECT_FALSE( dirName.empty() );
    SW_EXPECT_TRUE( dirName.find( "Sample" ) != sw::string::npos );

    sw::string noExt{ sw::PathUtil::removeExtension( fullPath ) };
    SW_EXPECT_EQUAL( sw::string( "Projects/Sample/TestFile" ), noExt );

    sw::string newExt = sw::PathUtil::replaceExtension( fullPath, "bin" );
    SW_EXPECT_EQUAL( sw::string( "Projects/Sample/TestFile.bin" ), newExt );

    SW_EXPECT_EQUAL( sw::string( "Foo/Bar" ), sw::PathUtil::normalizeSeparators( "Foo\\Bar" ) );
    SW_EXPECT_EQUAL( sw::string( "foo/bar" ), sw::PathUtil::normalizePath( "Foo\\Bar" ).str() );
    sw::string reused = "a much longer earlier key";
    sw::PathUtil::normalizePathInto( "Foo\\Bar", reused ); // 앞 글을 덮어 같은 접기를 쓴다
    SW_EXPECT_EQUAL( sw::string( "foo/bar" ), reused );
    SW_EXPECT_TRUE( sw::PathUtil::isSameDiskPath( "Foo/Bar/", "Foo\\Bar" ) );

    SW_EXPECT_TRUE( sw::PathUtil::isAbsolutePath( "C:/Projects/Sample/TestFile.txt" ) );
    SW_EXPECT_TRUE( sw::PathUtil::isAbsolutePath( "c:\\projects\\sample\\testfile.txt" ) );
    SW_EXPECT_TRUE( sw::PathUtil::isAbsolutePath( "/home/runner/work/scene.xml" ) );
    SW_EXPECT_TRUE( sw::PathUtil::isAbsolutePath( "\\\\server\\share\\file.txt" ) );
    SW_EXPECT_FALSE( sw::PathUtil::isAbsolutePath( "Projects/Sample/TestFile.txt" ) );
    SW_EXPECT_FALSE( sw::PathUtil::isAbsolutePath( "TestFile.txt" ) );
    SW_EXPECT_FALSE( sw::PathUtil::isAbsolutePath( "" ) );
}

/**
 * @brief [FileTest] 끝 구분자는 한 규칙으로 뗀다 — 루트(`/` · `C:/` · `C:\`)는 남기고, 여러 구분자는 모두 떼며, 빈 글은 빈 글이다.
 *        `getFolderPart` 도 같은 규칙이라 드라이브 루트를 `C:`(그 드라이브의 현재 폴더)로 망치지 않는다
 * @details 변이: 드라이브 루트 멈춤을 지우면 `C:/` 가 `C:` 가 되어 진다. 예전 내부 규칙(`a//` 를 남김)으로 돌리면 여러 슬래시 줄이 진다.
 */
SW_TEST_CASE( FileTest, TrimTrailingSlashesKeepsRoots )
{
    SW_EXPECT_EQUAL( sw::string( "" ), sw::PathUtil::trimTrailingSlashes( "" ) );
    SW_EXPECT_EQUAL( sw::string( "/" ), sw::PathUtil::trimTrailingSlashes( "/" ) );
    SW_EXPECT_EQUAL( sw::string( "/" ), sw::PathUtil::trimTrailingSlashes( "///" ) );
    // 드라이브 루트는 Windows 에만 있다(`PathRules::getRootLength`). POSIX 에서 `C:` 는 이름 한 구간이라 끝 구분자를 뗀다.
#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_EQUAL( sw::string( "C:/" ), sw::PathUtil::trimTrailingSlashes( "C:/" ) );
    SW_EXPECT_EQUAL( sw::string( "C:\\" ), sw::PathUtil::trimTrailingSlashes( "C:\\" ) );
    SW_EXPECT_EQUAL( sw::string( "C:/" ), sw::PathUtil::trimTrailingSlashes( "C://" ) );
    SW_EXPECT_EQUAL( sw::string( "C:/" ), sw::PathUtil::getFolderPart( "C:/Games/" ) );
#elif defined( SW_PLATFORM_POSIX )
    SW_EXPECT_EQUAL( sw::string( "C:" ), sw::PathUtil::trimTrailingSlashes( "C:/" ) );
    SW_EXPECT_EQUAL( sw::string( "C:" ), sw::PathUtil::trimTrailingSlashes( "C:\\" ) );
    SW_EXPECT_EQUAL( sw::string( "C:" ), sw::PathUtil::trimTrailingSlashes( "C://" ) );
    SW_EXPECT_EQUAL( sw::string( "C:" ), sw::PathUtil::getFolderPart( "C:/Games/" ) );
#else
    #error "Unsupported platform"
#endif
    SW_EXPECT_EQUAL( sw::string( "C:" ), sw::PathUtil::trimTrailingSlashes( "C:" ) );
    SW_EXPECT_EQUAL( sw::string( "C:/Games" ), sw::PathUtil::trimTrailingSlashes( "C:/Games/" ) );
    SW_EXPECT_EQUAL( sw::string( "a" ), sw::PathUtil::trimTrailingSlashes( "a//" ) );
    SW_EXPECT_EQUAL( sw::string( "a/b" ), sw::PathUtil::trimTrailingSlashes( "a/b/\\/" ) );
    SW_EXPECT_EQUAL( sw::string( "//server/share" ), sw::PathUtil::trimTrailingSlashes( "//server/share/" ) );
    SW_EXPECT_EQUAL( sw::string( "\\\\server\\share" ), sw::PathUtil::trimTrailingSlashes( "\\\\server\\share\\\\" ) );

    SW_EXPECT_EQUAL( sw::string( "engine/x" ), sw::PathUtil::joinPath( "engine\\", "/x" ) );
    SW_EXPECT_EQUAL( sw::string( "engine" ), sw::PathUtil::joinPath( "engine/", "" ) );
    SW_EXPECT_LOG( "File.JoinDiskPath" ); // 디스크 경로는 `AbsolutePath::join` 이 잇는다
    SW_EXPECT_TRUE( sw::PathUtil::joinPath( sw::test::TestRunner::makeScratchPath( "root" ).str(), "x" ).empty() );

    SW_EXPECT_EQUAL( sw::string( "/" ), sw::PathUtil::getFolderPart( "/home" ) );
    SW_EXPECT_EQUAL( sw::string( "C:/Games" ), sw::PathUtil::getFolderPart( "C:/Games/a.txt" ) );
    SW_EXPECT_TRUE( sw::PathUtil::getFolderPart( "C:/" ).empty() ); // 루트의 부모는 없다 — 위로 오르는 걸음이 여기서 멈춘다
    SW_EXPECT_TRUE( sw::PathUtil::getFolderPart( "/" ).empty() );
}

/**
 * @brief [FileTest] 디스크 경로의 포함 판정은 OS 대소문자 규칙을 따른다 — Windows 는 대소문자만 다른 폴더를 같은 폴더로, POSIX 는 다른(바깥) 폴더로 본다.
 *        이름만 겹치는 옆 폴더 · 구분자 차이 · 끝 구분자는 OS 와 무관하고, 돌려주는 상대 경로는 원래 철자다
 * @details 변이: 비교를 소문자로 접으면(예전 `normalizePath` · `bIgnoreCase=true`) POSIX 에서 대문자 `SCRATCH` 폴더가 `scratch` 아래로 보여 이 시험이 진다.
 */
SW_TEST_CASE( FileTest, PathContainmentFollowsTheOSCaseRule )
{
#if defined( SW_PLATFORM_WINDOWS )
    const sw::string root       = "C:/Proj/Content/scratch";
    const bool       bCaseFolds = true;
#elif defined( SW_PLATFORM_POSIX )
    const sw::string root       = "/proj/Content/scratch";
    const bool       bCaseFolds = false;
#else
    #error "Unsupported platform"
#endif
    sw::fixed_string<sw::constant::buffer::kMax256> otherCased;
    formatstring( otherCased, "%#/SCRATCH/a.txt", sw::PathUtil::getFolderPart( root ) );
    sw::fixed_string<sw::constant::buffer::kMax256> rootWithSlash;
    formatstring( rootWithSlash, "%#/", root );
    sw::fixed_string<sw::constant::buffer::kMax256> path;

    formatstring( path, "%#/a.txt", root );
    SW_EXPECT_TRUE( sw::PathUtil::isPathUnderRoot( root, path.view(), sw::RootInclusion::ExcludeRoot ) );
    formatstring( path, "%#\\sub\\a.txt", root );
    SW_EXPECT_TRUE( sw::PathUtil::isPathUnderRoot( rootWithSlash.view(), path.view(), sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_FALSE( sw::PathUtil::isPathUnderRoot( root, root, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( sw::PathUtil::isPathUnderRoot( root, rootWithSlash.view(), sw::RootInclusion::IncludeRoot ) );
    formatstring( path, "%#2/a.txt", root );
    SW_EXPECT_FALSE( sw::PathUtil::isPathUnderRoot( root, path.view(), sw::RootInclusion::IncludeRoot ) );

    formatstring( path, "%#/SCRATCH", sw::PathUtil::getFolderPart( root ) );
    SW_EXPECT_EQUAL( bCaseFolds, sw::PathUtil::isSameDiskPath( root, path.view() ) );
    SW_EXPECT_EQUAL( bCaseFolds, sw::PathUtil::isPathUnderRoot( root, otherCased.view(), sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_EQUAL( bCaseFolds, sw::PathUtil::isPathUnderRoot( root, otherCased.view(), sw::RootInclusion::IncludeRoot ) );
    SW_EXPECT_EQUAL( bCaseFolds, sw::PathUtil::makeComparableDiskPath( otherCased.view() ).isAtOrUnderComponent( sw::PathUtil::makeComparableDiskPath( root ) ) );

    // 에셋 id 는 늘 소문자로 접은 키라 대소문자와 무관하게 구간을 가른다. 구간 경계 — `scratchpad` 는 `scratch` 아래가 아니다
    SW_EXPECT_TRUE( sw::PathUtil::normalizePath( "Scratch\\Copy/A.xml" ).isAtOrUnderComponent( "scratch" ) );
    SW_EXPECT_FALSE( sw::PathUtil::normalizePath( "scratchpad/a.xml" ).isAtOrUnderComponent( "scratch" ) );
    SW_EXPECT_EQUAL( sw::string( "copy/a.xml" ), sw::PathUtil::normalizePath( "Scratch/Copy/A.xml" ).getSuffixAfterComponent( "scratch" ) );

    sw::string relative;
    formatstring( path, "%#/Sub/A.txt", root );
    SW_EXPECT_TRUE( sw::PathUtil::tryMakePathUnderRoot( root, path.view(), relative ) );
    SW_EXPECT_EQUAL( sw::string( "Sub/A.txt" ), relative ); // 원래 철자
    // 구분자로 끝나는 루트(`/` · `C:/`)도 아래를 안으로 보고, 아래 부분의 첫 글자를 잃지 않는다
    SW_EXPECT_TRUE( sw::PathUtil::tryMakePathUnderRoot( "/", "/Sub/A.txt", relative ) );
    SW_EXPECT_EQUAL( sw::string( "Sub/A.txt" ), relative );
    SW_EXPECT_TRUE( sw::PathUtil::tryMakePathUnderRoot( "C:/", "C:/Sub/A.txt", relative ) );
    SW_EXPECT_EQUAL( sw::string( "Sub/A.txt" ), relative );

    // `..` 구간은 글로 안에 있어 보여도 밖이다(감사 C-18). 이름에 점이 든 구간은 그대로 안이다
    formatstring( path, "%#/../outside.txt", root );
    SW_EXPECT_FALSE( sw::PathUtil::isPathUnderRoot( root, path.view(), sw::RootInclusion::ExcludeRoot ) );
    formatstring( path, "%#\\sub\\..\\..\\x", root );
    SW_EXPECT_FALSE( sw::PathUtil::isPathUnderRoot( root, path.view(), sw::RootInclusion::IncludeRoot ) );
    formatstring( path, "%#/a/../../b", root );
    SW_EXPECT_FALSE( sw::PathUtil::tryMakePathUnderRoot( root, path.view(), relative ) );
    formatstring( path, "%#/..hidden/a..b.txt", root );
    SW_EXPECT_TRUE( sw::PathUtil::isPathUnderRoot( root, path.view(), sw::RootInclusion::ExcludeRoot ) );
}

/**
 * @brief [FileTest] hasExtension 은 한 단계 확장자와 두 단계 접미사를 모두 맞춘다
 */
SW_TEST_CASE( FileTest, HasExtensionMatchesCompoundSuffix )
{
    SW_EXPECT_TRUE( sw::PathUtil::hasExtension( "a/b/Hull.mesh", ".mesh" ) );
    SW_EXPECT_TRUE( sw::PathUtil::hasExtension( "a/b/Hull.MESH", "mesh" ) );
    SW_EXPECT_FALSE( sw::PathUtil::hasExtension( "a/b.dir/Hull", ".mesh" ) );
    // 두 단계 접미사 — 마지막 점 뒤만 보면 영영 맞지 않던 경우
    SW_EXPECT_TRUE( sw::PathUtil::hasExtension( "a/b/Hull.modifiers.json", ".modifiers.json" ) );
    SW_EXPECT_TRUE( sw::PathUtil::hasExtension( "a\\b\\Hull.Modifiers.JSON", "modifiers.json" ) );
    SW_EXPECT_TRUE( sw::PathUtil::hasExtension( "Hull.v2.modifiers.json", ".modifiers.json" ) );
    SW_EXPECT_FALSE( sw::PathUtil::hasExtension( "a/b/Hull.json", ".modifiers.json" ) );
    SW_EXPECT_FALSE( sw::PathUtil::hasExtension( "a/b/Hullmodifiers.json", ".modifiers.json" ) );
    SW_EXPECT_FALSE( sw::PathUtil::hasExtension( "a.modifiers/Hull.json", ".modifiers.json" ) );
    SW_EXPECT_FALSE( sw::PathUtil::hasExtension( "modifiers.json", ".modifiers.json" ) ); // 이름이 접미사 자체뿐이면 확장자가 아니다
    SW_EXPECT_TRUE( sw::PathUtil::hasAnyExtension( "x.prefab.xml", { ".png", ".prefab.xml" } ) );
}

/**
 * @brief [FileTest] 바깥 값으로 짓는 파일 이름은 폴더 바로 아래 한 칸이다 — 빈 글 · `.` · `..` · 구분자 · 드라이브 표지 · NUL 은 거절하고, 점이 든 이름은 받는다
 */
SW_TEST_CASE( FileTest, PlainFileNameStaysInItsFolder )
{
    SW_EXPECT_TRUE( sw::PathUtil::isPlainFileName( "dark" ) );
    SW_EXPECT_TRUE( sw::PathUtil::isPlainFileName( "a..b.tokens.json" ) );
    SW_EXPECT_TRUE( sw::PathUtil::isPlainFileName( ".hidden" ) );
    const sw::string_view arrRefused[] = {
        "", ".", "..", "../dark", "a/b", "a\\b", "C:dark", sw::string_view{ "a\0b", 3 }
    };
    for ( const sw::string_view name : arrRefused )
    {
        SW_EXPECT_FALSE( sw::PathUtil::isPlainFileName( name ) );
    }
}

/**
 * @brief [FileTest] `tryStripFolderPrefix` 는 폴더 자신이면 빈 글, 구간 경계 아래면 나머지를 주고, 이름만 겹치거나 대소문자가 다르면 밖이다
 * @details 묶음 · 메모리 콘텐츠 소스가 함께 쓰는 판정이다. 변이: 경계 `/` 를 보지 않으면 `packs2/x` 가 안으로, 대소문자를 접으면 `Packs/x` 가 안으로 들어온다.
 */
SW_TEST_CASE( FileTest, StripFolderPrefixKeepsComponentBoundaryAndCase )
{
    sw::string_view rest;
    SW_EXPECT_TRUE( sw::PathUtil::tryStripFolderPrefix( "packs", "packs", rest ) );
    SW_EXPECT_TRUE( rest.empty() );
    SW_EXPECT_TRUE( sw::PathUtil::tryStripFolderPrefix( "packs/sub/a.pak", "packs", rest ) );
    SW_EXPECT_EQUAL( sw::string_view{ "sub/a.pak" }, rest );
    SW_EXPECT_FALSE( sw::PathUtil::tryStripFolderPrefix( "packs2/a.pak", "packs", rest ) );
    SW_EXPECT_FALSE( sw::PathUtil::tryStripFolderPrefix( "Packs/a.pak", "packs", rest ) );
    SW_EXPECT_FALSE( sw::PathUtil::tryStripFolderPrefix( "pa", "packs", rest ) );
}

/**
 * @brief [FileTest] 할당 없는 `isSameDiskPath` 는 접은 글(`makeComparableDiskPath`) 둘을 견준 답과 같다 — 끝 구분자 · 구분자 · 대소문자 · 루트 · 빈 글
 * @details 변이: 비교에서 끝 구분자를 떼지 않거나 `\` 를 접지 않거나 대소문자를 OS 규칙과 다르게 접으면 짝 하나가 갈려 진다.
 */
SW_TEST_CASE( FileTest, SameDiskPathMatchesComparableKeys )
{
    const sw::string_view arrPair[][2] = {
        {"C:/Proj/A.txt",   "c:\\proj\\a.txt"},
        {"C:/Proj/A.txt",    "C:/Proj/A.txt/"},
        {"C:/Proj/A.txt", "C:/Proj/A.txt\\\\"},
        {   "/proj/Data",        "/proj/data"},
        {   "/proj/data",       "/proj/data2"},
        {            "/",               "///"},
        {            "/",                  ""},
        {          "C:/",                "C:"},
        {          "C:/",              "c:\\"},
        {             "",                  ""},
        {          "a/b",               "a/c"},
    };
    for ( const auto& pair : arrPair )
    {
        const bool bByKeys = sw::PathUtil::makeComparableDiskPath( pair[0] ) == sw::PathUtil::makeComparableDiskPath( pair[1] );
        SW_EXPECT_EQUAL( bByKeys, sw::PathUtil::isSameDiskPath( pair[0], pair[1] ) );
        SW_EXPECT_EQUAL( bByKeys, sw::PathUtil::isSameDiskPath( pair[1], pair[0] ) );
        // 고정 쪽을 한 번 접어 둔 키 비교(반복문 밖으로 올린 꼴)도 같은 답이다
        SW_EXPECT_EQUAL( bByKeys, sw::PathUtil::isSameDiskPath( sw::PathUtil::makeComparableDiskPath( pair[0] ), pair[1] ) );
        SW_EXPECT_EQUAL( bByKeys, sw::PathUtil::isSameDiskPath( sw::PathUtil::makeComparableDiskPath( pair[1] ), pair[0] ) );
    }
    SW_EXPECT_EQUAL( sw::PathRules::kPathsAreCaseInsensitive, sw::PathUtil::isSameDiskPath( "/proj/Data", "/proj/data" ) );
}

/**
 * @brief [FileTest] 에셋 id 비교는 OS 와 무관하게 대소문자 · 구분자를 접는다 — 디스크 규칙으로 견주면 Linux 에서만 대소문자가 갈렸다
 * @details 변이: 디스크 규칙(`foldDiskPathChar`)으로 되돌리면 POSIX 에서 대소문자 짝이 진다. 길이 검사를 빼면 앞이 같은 짝이 진다.
 */
SW_TEST_CASE( FileTest, SameAssetIDFoldsCaseOnEveryPlatform )
{
    SW_EXPECT_TRUE( sw::PathUtil::isSameAssetID( "game/hub/Scenes/Title.scene.xml", "game/hub/scenes/title.scene.xml" ) );
    SW_EXPECT_TRUE( sw::PathUtil::isSameAssetID( "game\\hub\\a.prefab.xml", "game/hub/a.prefab.xml" ) );
    SW_EXPECT_TRUE( sw::PathUtil::isSameAssetID( "", "" ) );
    SW_EXPECT_FALSE( sw::PathUtil::isSameAssetID( "game/hub/a.xml", "game/hub/a.xml2" ) );
    SW_EXPECT_FALSE( sw::PathUtil::isSameAssetID( "game/hub/a.xml", "game/hub/b.xml" ) );
    SW_EXPECT_FALSE( sw::PathUtil::isSameAssetID( "game/hub/a.xml", "" ) );
    // 에셋 id 의 정본(`normalizePath`)이 같으면 같다고 본다
    const sw::string_view left  = "Engine/Materials\\Base.mat";
    const sw::string_view right = "engine/materials/base.MAT";
    SW_EXPECT_EQUAL( sw::PathUtil::normalizePath( left ) == sw::PathUtil::normalizePath( right ), sw::PathUtil::isSameAssetID( left, right ) );
}

/**
 * @brief [FileTest] 읽기/쓰기가 경로 대소문자 유지
 */
SW_TEST_CASE( FileTest, ReadWritePreservesPathCase )
{
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwPathCaseTestDir" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    const sw::AbsolutePath pathString = dir.join( "MixedCaseFile.bin" );
    const sw::string       content    = "case-sensitive-io";

    SW_EXPECT_TRUE( sw::FileUtil::writeFile( pathString, reinterpret_cast<const uint8*>( content.data() ), content.size() ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::exists( pathString ) );

    sw::vector<uint8> readBuffer;
    SW_EXPECT_TRUE( sw::FileUtil::readFile( pathString, readBuffer ).has_value() );
    SW_EXPECT_EQUAL( content, sw::string( readBuffer.begin(), readBuffer.end() ) );
}

/**
 * @brief [FileTest] ensureParentFolderExists 는 없는 상위 폴더를 여러 단 만들고, 폴더가 없는 파일 이름에는 아무것도 하지 않는다
 * @details `FileUtil` 의 쓰기 입구가 모두 이것을 지난다.
 *          구분자가 섞여 있어도(`\\` · `/`) 만든다 — `ensureFolderExists` 와 같은 정규화를 거친다.
 */
SW_TEST_CASE( FileTest, CreateParentDirectoryMakesNestedFolders )
{
    const sw::AbsolutePath                           root = sw::test::TestRunner::makeScratchPath( "SwParentDirTest" );
    sw::fixed_string<sw::constant::buffer::kMax1024> filePath;
    formatstring( filePath, "%#/a\\b/c/leaf.txt", root.str() );
    SW_EXPECT_TRUE( sw::FileUtil::ensureParentFolderExists( sw::FileUtil::toDiskPath( filePath.view() ) ).has_value() );
    sw::fixed_string<sw::constant::buffer::kMax1024> leafFolder;
    formatstring( leafFolder, "%#/a/b/c", root.str() );
    SW_EXPECT_TRUE( sw::FileUtil::isFolder( sw::FileUtil::toDiskPath( leafFolder.view() ) ) );
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( sw::FileUtil::toDiskPath( filePath.view() ), "leaf" ).has_value() );

    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( root ).has_value() );
}

/** @brief [FileTest] 쓰기 입구는 없는 부모 폴더를 스스로 만든다 — 덮어쓰기 · 덧붙이기 · 스트리밍 쓰기 */
SW_TEST_CASE( FileTest, WritesMakeTheirParentFolder )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "SwWriteParentTest" );
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( root.join( "text/a/leaf.txt" ), "x" ).has_value() );
    const uint8 byte = 1;
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( root.join( "bytes/a/leaf.bin" ), &byte, 1 ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( root.join( "append/a/leaf.txt" ), "x", sw::FileWriteParams{ sw::FileWriteMode::Append } ).has_value() );
    sw::AtomicFileWriter writer;
    SW_REQUIRE_TRUE( writer.open( root.join( "stream/a/leaf.bin" ) ).has_value() );
    SW_EXPECT_TRUE( writer.append( &byte, 1 ).has_value() );
    SW_EXPECT_TRUE( writer.commit().has_value() );
    for ( const utf8* pPath : { "text/a/leaf.txt", "bytes/a/leaf.bin", "append/a/leaf.txt", "stream/a/leaf.bin" } )
    {
        SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( root.join( pPath ) ) );
    }
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [FileTest] 폴더를 만들지 못하면 false 이고 어느 폴더인지 알린다 — 길을 파일이 막고 있을 때
 * @details 실패를 돌려주지 않으면 뒤따르는 쓰기가 "임시 파일을 열 수 없다" 로만 실패해 막힌 폴더를 알 수 없다.
 */
SW_TEST_CASE( FileTest, DirectoryThatCannotBeCreatedSaysSo )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "SwBlockedDirTest" );
    const sw::AbsolutePath blocker = root.join( "blocker" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( blocker, "a file, not a folder" ).has_value() );

    SW_EXPECT_LOG( "File.CreateDirectoryFailed" ); // 어느 폴더를 만들지 못했는지 남긴다
    SW_EXPECT_FALSE( sw::FileUtil::ensureFolderExists( blocker.join( "child" ) ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::ensureParentFolderExists( blocker.join( "child/leaf.txt" ) ).has_value() );
}

/**
 * @brief [FileTest] 파일 스탬프(크기 · 쓰기 시각)은 파일을 열지 않고 바뀜을 알린다
 * @details 내용에서 뽑은 값(셰이더 소스 해시)을 캐시하고 "그 뒤로 바뀌었나" 만 볼 때 쓴다. 크기가 달라지면 스탬프가 달라야 하고,
 *          없는 파일 · 폴더는 스탬프가 없다(false). 같은 크기의 재쓰기는 쓰기 시각에 달렸는데 그 시각의 눈금은 시스템 시계(~1 ~ 16 ms)라
 *          여기서는 크기가 다른 재쓰기로 본다.
 */
SW_TEST_CASE( FileTest, FileStatReportsSizeAndDetectsChanges )
{
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwFileStatTestDir" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    const sw::AbsolutePath path = dir.join( "Stamp.txt" );

    const sw::string shortText = "0123456789";
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, reinterpret_cast<const uint8*>( shortText.data() ), shortText.size() ).has_value() );
    sw::FileStat first{};
    SW_REQUIRE_TRUE( sw::FileUtil::tryGetFileStat( path, first ) );
    SW_EXPECT_EQUAL( uint64( 10 ), first._sizeBytes );
    SW_EXPECT_TRUE( first._writeTime != 0u );

    sw::FileStat again{};
    SW_REQUIRE_TRUE( sw::FileUtil::tryGetFileStat( path, again ) );
    SW_EXPECT_TRUE( first == again );

    const sw::string longText = "0123456789abcdefghij";
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, reinterpret_cast<const uint8*>( longText.data() ), longText.size() ).has_value() );
    sw::FileStat second{};
    SW_REQUIRE_TRUE( sw::FileUtil::tryGetFileStat( path, second ) );
    SW_EXPECT_EQUAL( uint64( 20 ), second._sizeBytes );
    SW_EXPECT_TRUE( first != second );

    sw::FileStat none{};
    SW_EXPECT_FALSE( sw::FileUtil::tryGetFileStat( dir.join( "Missing.txt" ), none ) );
    SW_EXPECT_FALSE( sw::FileUtil::tryGetFileStat( dir, none ) );
}

/**
 * @brief [FileTest] 디렉터리 수집이 경로 대소문자 유지
 * @details collectFiles/collectFolders 는 실제 파일시스템을 훑어 경로를 만든다. 그래서 돌려준 경로는
 *          그대로 열 수 있어야 한다. 결과를 normalizePath 로 통째 소문자화하면, 대소문자를 가리는
 *          파일시스템(리눅스 CI)에서는 상위 디렉터리 이름(`/home/runner/work/LearningTemplate/.../Resource`)
 *          까지 소문자가 되어 열거한 파일이 곧바로 "File not found" 가 된다. 윈도우에서는 파일이
 *          그냥 열려서 드러나지 않으므로, 여기서는 문자열이 만든 그대로인지를 본다.
 */
SW_TEST_CASE( FileTest, CollectPreservesPathCase )
{
    const sw::AbsolutePath rootDir = sw::test::TestRunner::makeScratchPath( "SwCollectCaseRoot" );
    const sw::AbsolutePath subDir  = rootDir.join( "MixedCaseSub" );
    SW_EXPECT_TRUE( sw::FileUtil::ensureFolderExists( subDir ).has_value() );

    const sw::AbsolutePath filePath = subDir.join( "MixedCaseAsset.Bin" );
    const sw::string       content  = "collect-case";
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( filePath, reinterpret_cast<const uint8*>( content.data() ), content.size() ).has_value() );

    sw::vector<sw::AbsolutePath> listFolder;
    SW_EXPECT_TRUE( sw::FileUtil::collectFolders( rootDir, listFolder, sw::ScanDepth::TopOnly ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listFolder.size() ) );
    if ( listFolder.empty() == false )
        SW_EXPECT_EQUAL( subDir.str(), listFolder[0].str() );

    sw::vector<sw::AbsolutePath> listFile;
    SW_EXPECT_TRUE( sw::FileUtil::collectFiles( rootDir, ".bin", listFile, sw::ScanDepth::Recursive ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listFile.size() ) );
    if ( listFile.empty() == false )
    {
        // 수집한 경로를 가공 없이 다시 열 수 있어야 한다 — 이게 이 함수의 계약이다.
        SW_EXPECT_EQUAL( filePath.str(), listFile[0].str() );
        sw::vector<uint8> readBuffer;
        SW_EXPECT_TRUE( sw::FileUtil::readFile( listFile[0], readBuffer ).has_value() );
        SW_EXPECT_EQUAL( content, sw::string( readBuffer.begin(), readBuffer.end() ) );
    }
}

/**
 * @brief [FileTest] 파일 쓰기와 읽기
 */
SW_TEST_CASE( FileTest, WriteAndReadFile )
{
    sw::AbsolutePath testPath    = sw::test::TestRunner::makeScratchPath( "test_output_temp.bin" );
    sw::string       testContent = "Hello C++ Workspace!";

    bool bWriteOk = sw::FileUtil::writeFile( testPath, reinterpret_cast<const uint8*>( testContent.data() ), testContent.size() ).has_value();
    SW_EXPECT_TRUE( bWriteOk );
    SW_EXPECT_TRUE( sw::FileUtil::exists( testPath ) );

    sw::vector<uint8> readBuffer;
    bool              bReadOk = sw::FileUtil::readFile( testPath, readBuffer ).has_value();
    SW_EXPECT_TRUE( bReadOk );

    sw::string readContent( readBuffer.begin(), readBuffer.end() );
    SW_EXPECT_EQUAL( testContent, readContent );
}

/**
 * @brief [FileTest] 실행 파일 경로는 실제로 있는 파일을 가리킨다
 * @details 윈도우의 `GetModuleFileNameW` 는 버퍼가 모자라면 잘라서 돌려주고 그 사실을
 *          반환값으로만 알린다. 260자 고정 버퍼에 담고 반환값을 보지 않으면 그보다
 *          깊은 경로에 설치될 때 exe 위치가 조용히 틀려지고, 그 자리를 기준으로 찾는 모듈 DLL ·
 *          RHI 백엔드 · 셰이더 · 리소스가 전부 "없다" 가 된다. 원인은 어디에도 남지 않는다.
 *
 *          260자를 넘는 설치 경로를 여기서 만들어 낼 수는 없으므로, 이 검사는 **정상 경로가
 *          여전히 온전한지**를 본다(잘림 처리를 잘못 넣으면 여기서 빈 문자열이나 깨진 경로가
 *          나온다). 실제로 이 저장소의 테스트 상당수가 이 함수로 Bin 폴더를 찾으므로, 망가지면
 *          그쪽이 먼저 무너진다.
 */
SW_TEST_CASE( FileTest, ExecutablePathPointsAtARealFile )
{
    const sw::AbsolutePath executablePath = sw::FileUtil::getExecutablePath();

    SW_REQUIRE_TRUE( executablePath.empty() == false );
    SW_EXPECT_TRUE_MSG( sw::FileUtil::exists( executablePath ), "the executable path names a missing file - it was cut or broken" );
    SW_EXPECT_TRUE_MSG( sw::PathUtil::isAbsolutePath( executablePath.str() ), "the executable path is not absolute" );

    // 디렉터리 부분도 실제로 있어야 한다 — 엔진이 리소스·모듈을 찾는 기준점이다.
    const sw::AbsolutePath executableFolder = executablePath.getParent();
    SW_EXPECT_TRUE_MSG( sw::FileUtil::isFolder( executableFolder ), "the executable directory does not exist" );

    // 두 번 물어도 같은 답이어야 한다(버퍼를 키우는 루프가 상태를 남기지 않는다).
    SW_EXPECT_TRUE( sw::FileUtil::getExecutablePath().str() == executablePath.str() );
}

/**
 * @brief [FileTest] 디렉터리 순회가 재귀·비재귀 모두 같은 규칙으로 걷는지 검증
 * @details `collectFiles` · `collectFolders` 는 네 경우(파일/폴더 × 재귀/비재귀)를 헬퍼 하나로 걷는다.
 *          순회자를 `std::error_code` 없이 만들면 권한이 없는 폴더나 순회 중 지워진 폴더에서 예외를 던지고,
 *          `bool` 로 실패를 알리는 두 함수의 호출부를 뚫고 나간다. 여기서는 네 경우가 모두 같은 규칙으로 걷는지 본다.
 */
SW_TEST_CASE( FileTest, DirectoryWalkCollectsFilesAndFolders )
{
    const sw::AbsolutePath rootDir = sw::test::TestRunner::makeScratchPath( "sw_walk_root" );
    const sw::AbsolutePath subDir  = rootDir.join( "nested" );
    SW_EXPECT_TRUE( sw::FileUtil::ensureFolderExists( subDir ).has_value() );

    const sw::AbsolutePath topFile    = rootDir.join( "top.txt" );
    const sw::AbsolutePath nestedFile = subDir.join( "deep.txt" );
    const sw::AbsolutePath otherFile  = rootDir.join( "skip.bin" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( topFile, "a" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( nestedFile, "b" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( otherFile, "c" ).has_value() );

    BLOCK( "비재귀 파일 — 바로 아래만, 확장자 필터가 걸린다" )
    {
        sw::vector<sw::AbsolutePath> listFile;
        SW_EXPECT_TRUE( sw::FileUtil::collectFiles( rootDir, ".txt", listFile, sw::ScanDepth::TopOnly ) );
        SW_EXPECT_EQUAL( size_t( 1 ), listFile.size() );
    }

    BLOCK( "재귀 파일 — 하위까지 본다" )
    {
        sw::vector<sw::AbsolutePath> listFile;
        SW_EXPECT_TRUE( sw::FileUtil::collectFiles( rootDir, ".txt", listFile, sw::ScanDepth::Recursive ) );
        SW_EXPECT_EQUAL( size_t( 2 ), listFile.size() );
    }

    BLOCK( "필터가 비면 전부" )
    {
        sw::vector<sw::AbsolutePath> listFile;
        SW_EXPECT_TRUE( sw::FileUtil::collectFiles( rootDir, "", listFile, sw::ScanDepth::Recursive ) );
        SW_EXPECT_EQUAL( size_t( 3 ), listFile.size() );
    }

    BLOCK( "폴더 — 비재귀와 재귀" )
    {
        sw::vector<sw::AbsolutePath> listFolder;
        SW_EXPECT_TRUE( sw::FileUtil::collectFolders( rootDir, listFolder, sw::ScanDepth::TopOnly ) );
        SW_EXPECT_EQUAL( size_t( 1 ), listFolder.size() );

        listFolder.clear();
        SW_EXPECT_TRUE( sw::FileUtil::collectFolders( rootDir, listFolder, sw::ScanDepth::Recursive ) );
        SW_EXPECT_EQUAL( size_t( 1 ), listFolder.size() );
    }

    BLOCK( "없는 디렉터리는 false — 던지지 않는다" )
    {
        sw::vector<sw::AbsolutePath> listFile;
        SW_EXPECT_FALSE( sw::FileUtil::collectFiles( rootDir.join( "nope" ), "", listFile, sw::ScanDepth::Recursive ) );
        SW_EXPECT_TRUE( listFile.empty() );
    }
}

/**
 * @brief [FileTest] 모은 파일 · 폴더는 바이트 순이다 — 훑는 순서(NTFS 이름 순, ext4 해시 순)에 기대지 않는다.
 * @details 정렬하지 않으면 Linux 에서 `scratch/…` 사본이 `engine/…` 원본보다 먼저 나와 Quick Open 이 사본을 골랐다(editor.sequencer_keys).
 */
SW_TEST_CASE( FileTest, CollectedPathsAreSortedOnEveryPlatform )
{
    const sw::AbsolutePath rootDir = sw::test::TestRunner::makeScratchPath( "sw_walk_sorted" );
    for ( const char* pFolder : { "scratch", "engine", "common", "game", "editor" } )
    {
        const sw::AbsolutePath folder = rootDir.join( pFolder );
        SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( folder ).has_value() );
        SW_REQUIRE_TRUE( sw::FileUtil::writeFile( folder.join( "same.txt" ), "a" ).has_value() );
    }

    const sw::AbsolutePath       keptPath = rootDir.join( "keep-first" );
    sw::vector<sw::AbsolutePath> listFile{ keptPath }; // 부른 쪽이 넣어 둔 항목은 건드리지 않는다
    SW_EXPECT_TRUE( sw::FileUtil::collectFiles( rootDir, ".txt", listFile, sw::ScanDepth::Recursive ) );
    SW_REQUIRE_EQUAL( size_t( 6 ), listFile.size() );
    SW_EXPECT_TRUE( listFile[0] == keptPath );
    SW_EXPECT_TRUE( std::is_sorted( listFile.begin() + 1, listFile.end() ) );

    sw::vector<sw::AbsolutePath> listFolder;
    SW_EXPECT_TRUE( sw::FileUtil::collectFolders( rootDir, listFolder, sw::ScanDepth::Recursive ) );
    SW_EXPECT_EQUAL( size_t( 5 ), listFolder.size() );
    SW_EXPECT_TRUE( std::is_sorted( listFolder.begin(), listFolder.end() ) );
}

/**
 * @brief [FileTest] 쓰기는 원자적이다: 다 쓴 뒤 바꿔 끼우고, 같은 폴더에 임시 파일을 남기지 않는다.
 * @details 원본을 "wb" 로 열어 그 자리에 쓰면 도중에 실패할 때 원본이 빈 파일로 남는다.
 */
SW_TEST_CASE( FileTest, WriteReplacesAtomicallyAndLeavesNoTemporaryFile )
{
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwAtomicWriteTest" );
    SW_EXPECT_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    const sw::AbsolutePath filePath = dir.join( "scene.xml" );

    SW_EXPECT_TRUE( sw::FileUtil::writeFile( filePath, "first" ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( filePath, "second-longer" ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( filePath, "3" ).has_value() );

    sw::string text;
    SW_EXPECT_TRUE( sw::FileUtil::readTextFile( filePath, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "3" ), text );

    sw::vector<sw::AbsolutePath> listFile;
    SW_EXPECT_TRUE( sw::FileUtil::collectFiles( dir, "", listFile, sw::ScanDepth::TopOnly ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listFile.size() ) );

    // 빈 글자도 빈 파일로 쓴다.
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( filePath, "" ).has_value() );
    sw::FileStat emptyStat{ 1, 0 };
    SW_EXPECT_TRUE( sw::FileUtil::tryGetFileStat( filePath, emptyStat ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, emptyStat._sizeBytes );

    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( dir ).has_value() );
}

/**
 * @brief [FileTest] 쓰기가 실패하면 false 이고 원본은 그대로다.
 * @details 대상 자리에 폴더가 있으면 바꿔 끼울 수 없다 — 그 실패가 true 로 돌아오면 안 된다.
 */
SW_TEST_CASE( FileTest, FailedWriteReportsFalseAndKeepsOriginal )
{
    SW_EXPECT_LOG( "File.WriteFailed" ); // 실패한 쓰기는 원본을 두고 오류를 남긴다(바꿔 끼우기 · 임시 파일 열기)
    const sw::AbsolutePath dir         = sw::test::TestRunner::makeScratchPath( "SwFailedWriteTest" );
    const sw::AbsolutePath blockedPath = dir.join( "blocked" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( blockedPath.join( "child" ) ).has_value() );

    SW_EXPECT_FALSE( sw::FileUtil::writeFile( blockedPath, "must-not-land" ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::isFolder( blockedPath.join( "child" ) ) );

    // 폴더 안에 임시 파일을 남기지 않는다.
    sw::vector<sw::AbsolutePath> listFile;
    SW_EXPECT_TRUE( sw::FileUtil::collectFiles( dir, "", listFile, sw::ScanDepth::TopOnly ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listFile.size() ) );

    // 길을 파일이 막아 부모 폴더를 만들 수 없으면 false 다.
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( dir.join( "blocker" ), "a file" ).has_value() );
    SW_EXPECT_LOG( "File.CreateDirectoryFailed" );
    SW_EXPECT_FALSE( sw::FileUtil::writeFile( dir.join( "blocker/leaf.txt" ), "x" ).has_value() );

    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( dir ).has_value() );
}

/**
 * @brief [FileTest] 한글이 들어간 경로도 쓰기 · 읽기 · 존재 확인 · 폴더 훑기가 같은 파일을 본다.
 * @details Windows 에서 좁은 문자 경로는 실행 파일 매니페스트(activeCodePage=UTF-8)가 없으면 ANSI 코드 페이지(CP949)로 해석된다. 경로 API 마다
 *          해석이 다르면 사용자 폴더 이름이 한글일 때 `exists` 는 있다고 하는데 읽기는 "File not found" 가 된다.
 */
SW_TEST_CASE( FileTest, NonASCIIPathRoundTrips )
{
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwUnicodePath_한글폴더" );
    SW_EXPECT_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::isFolder( dir ) );

    const sw::AbsolutePath filePath = dir.join( "세이브_1.txt" );
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( filePath, "저장됨" ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::exists( filePath ) );

    sw::string text;
    SW_EXPECT_TRUE( sw::FileUtil::readTextFile( filePath, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "저장됨" ), text );

    sw::vector<sw::AbsolutePath> listFile;
    SW_EXPECT_TRUE( sw::FileUtil::collectFiles( dir, "txt", listFile, sw::ScanDepth::TopOnly ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listFile.size() ) );
    SW_EXPECT_TRUE( sw::PathUtil::getFileNamePart( listFile[0].str() ) == "세이브_1.txt" );

    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( dir ).has_value() );
}

/**
 * @brief [FileTest] 범위 읽기의 오프셋 · 길이는 64 비트다(uint32 면 4 GB 이상 파일이 조용히 잘린다). 파일 끝을 넘는 구간은 짧게 읽어 주지 않고 실패다(비동기 읽기와 같은 판정).
 */
SW_TEST_CASE( FileTest, ReadRangeRespectsOffsetAndRejectsPastEnd )
{
    SW_EXPECT_LOG( "File.ReadPastEnd" ); // 끝을 넘는 구간은 거절하며 남긴다
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwReadRangeTest" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    const sw::AbsolutePath filePath = dir.join( "range.bin" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, "0123456789" ).has_value() );

    sw::vector<uint8> bytes;
    SW_EXPECT_TRUE( sw::FileUtil::readFile( filePath, bytes, sw::ByteRange{ 3, 4 } ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "3456" ), sw::string( bytes.begin(), bytes.end() ) );

    SW_EXPECT_TRUE( sw::FileUtil::readFile( filePath, bytes, sw::ByteRange{ 8, sw::ByteRange::kToEnd } ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "89" ), sw::string( bytes.begin(), bytes.end() ) );

    SW_EXPECT_TRUE( sw::FileUtil::readFile( filePath, bytes, sw::ByteRange{ 10, 0 } ).has_value() ); // 끝에서 빈 구간은 된다
    SW_EXPECT_TRUE( bytes.empty() );

    SW_EXPECT_FALSE( sw::FileUtil::readFile( filePath, bytes, sw::ByteRange{ 8, 4 } ).has_value() ); // 끝을 넘는 길이
    SW_EXPECT_FALSE( sw::FileUtil::readFile( filePath, bytes, sw::ByteRange{ 11, sw::ByteRange::kToEnd } ).has_value() );

    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( dir ).has_value() );
}

#if defined( SW_PLATFORM_WEB )
/**
 * @brief [FileTest] wasm32 에서 `size_t` 에 담기지 않는 읽기 크기(4 GiB 넘는 파일)는 구간 판정에서 진다 — 잘린 크기로 버퍼를 잡고 성공하지 않는다
 */
SW_TEST_CASE( FileTest, ReadRangeRejectsSizeBeyondSizeT )
{
    static_assert( sizeof( size_t ) < sizeof( uint64 ), "wasm32 를 가정한다" );
    const uint64 kPastSizeT = static_cast<uint64>( static_cast<size_t>( -1 ) ) + 1;
    uint64       size       = 0;
    SW_EXPECT_FALSE( sw::ByteRange::whole().tryResolveSize( kPastSizeT, size ) );
    SW_EXPECT_TRUE( sw::ByteRange{ kPastSizeT - 16, 16 }.tryResolveSize( kPastSizeT, size ) ); // 큰 파일의 작은 구간은 된다
    SW_EXPECT_EQUAL( uint64{ 16 }, size );
}
#endif

/**
 * @brief [FileTest] 덮지 않는 이름 바꾸기 원시(`renameChild` 의 `bReplace` 거짓)는 대상이 있으면 지고 대상 내용을 그대로 둔다. `renamePath` 는 따로 있는지 보지 않고 이 한 호출로 막는다
 */
SW_TEST_CASE( FileTest, RenameWithoutReplaceKeepsExistingTarget )
{
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwRenameNoReplaceTest" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    const sw::AbsolutePath source = dir.join( "source.txt" );
    const sw::AbsolutePath target = dir.join( "target.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( source, "new" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( target, "kept" ).has_value() );
    const auto renameWithoutReplace = []( const sw::AbsolutePath& from, const sw::AbsolutePath& to )
    {
        const sw::expected<sw::FileWriteTarget> fromTarget = sw::FileWriteTarget::open( from );
        const sw::expected<sw::FileWriteTarget> toTarget   = sw::FileWriteTarget::open( to );
        return fromTarget.has_value() && toTarget.has_value() &&
               sw::PlatformFileSystem::renameChild( fromTarget->getFolder(), fromTarget->getName(), toTarget->getFolder(), toTarget->getName(), false );
    };

    SW_EXPECT_FALSE( renameWithoutReplace( source, target ) );
    SW_EXPECT_FALSE( sw::FileUtil::renamePath( source, target ).has_value() );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( target, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "kept" ), text );
    SW_EXPECT_TRUE( sw::FileUtil::exists( source ) );

    const sw::AbsolutePath moved = dir.join( "moved.txt" );
    SW_EXPECT_TRUE( renameWithoutReplace( source, moved ) ); // 없는 이름으로는 옮긴다
    SW_EXPECT_FALSE( sw::FileUtil::exists( source ) );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( dir ).has_value() );
}

/**
 * @brief [FileTest] 없는 부모 폴더를 여는 동안 다른 스레드가 그 폴더를 만들어도 열기는 성공한다 — 병렬 임포트 · 쿠킹이 같은 산출물 폴더를 함께 만든다
 * @details 변이: `FileWriteTarget::open` 에서 열기 실패 뒤 조회가 평범한 폴더를 보면 한 번 더 열지 않고 바로 오류로 돌리면, 다른 스레드가 열기와 조회 사이에 만든 폴더를
 *          열 수 없는 항목으로 오판해 진다(`Import.assets` 의 `File.CreateDirectoryFailed`). 여는 스레드들이 쉬지 않고 열어, 만드는 순간이 판마다 누군가의 열기 안에 떨어진다.
 */
SW_TEST_CASE( FileTest, ConcurrentWriteTargetsShareMissingParents )
{
    constexpr int32        kOpenerCount = 6;
    constexpr int32        kRoundCount  = 50; // 판마다 경쟁 구간이 독립으로 열린다. 200 판은 혼자 돌아도 20 초를 넘어 시한 30 초에 붙었다
    const sw::AbsolutePath root         = sw::test::TestRunner::makeScratchPath( "SwConcurrentParentsTest" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    sw::atomic<int32> failCount{ 0 };
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        sw::atomic<int32> openCount{ 0 };
        sw::atomic<bool>  bCreated{ false };
        {
            sw::vector<sw::thread> listThread;
            for ( int32 index = 0; index < kOpenerCount; ++index )
            {
                listThread.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&root, &openCount, &bCreated, &failCount]
                {
                    for ( bool bLast = false; bLast == false; )
                    {
                        bLast = bCreated.load( std::memory_order_acquire ); // 만든 뒤에 한 번 더 열고 끝낸다
                        if ( sw::FileWriteTarget::open( root.join( "a/leaf.txt" ) ).has_value() == false )
                            failCount.fetch_add( 1, std::memory_order_relaxed );
                        openCount.fetch_add( 1, std::memory_order_release );
                        sw::ThreadUtil::yield(); // 쉬지 않고 열면 코어가 모자랄 때 폴더를 만드는 메인 스레드가 굶어 판이 길어진다
                    }
                } );
            }
            while ( openCount.load( std::memory_order_acquire ) < kOpenerCount * 4 )
            {
                sw::ThreadUtil::yield(); // 여는 스레드가 모두 돌기 시작한 뒤에 만든다
            }
            SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root.join( "a" ) ).has_value() );
            bCreated.store( true, std::memory_order_release );
        }
        SW_REQUIRE_TRUE( sw::FileUtil::removeFolder( root.join( "a" ) ).has_value() ); // 다음 판에 다시 없는 부모에서 시작한다
    }
    SW_EXPECT_EQUAL( 0, failCount.load( std::memory_order_relaxed ) );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [FileTest] 덮지 않는 복사는 이미 있는 대상을 그대로 두고 지며, 없던 자리에는 복사한다
 */
SW_TEST_CASE( FileTest, CopyFileWithoutOverwriteKeepsExistingTarget )
{
    SW_EXPECT_LOG( "FileUtil.CopyFileFailed" );
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwCopyNoOverwriteTest" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    const sw::AbsolutePath source = dir.join( "source.txt" );
    const sw::AbsolutePath target = dir.join( "target.txt" );
    const sw::AbsolutePath fresh  = dir.join( "fresh.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( source, "new" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( target, "kept" ).has_value() );

    SW_EXPECT_FALSE( sw::FileUtil::copyFileWithoutOverwrite( source, target ).has_value() );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( target, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "kept" ), text );

    SW_EXPECT_TRUE( sw::FileUtil::copyFileWithoutOverwrite( source, fresh ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( fresh, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "new" ), text );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( dir ).has_value() );
}

/**
 * @brief [FileTest] 같은 파일로 복사하면 지고 원본은 그대로다 — POSIX 가 대상을 O_TRUNC 로 열면 원본이 0 바이트가 됐다(Windows `CopyFileW` 는 진다)
 */
SW_TEST_CASE( FileTest, CopyFileOntoItselfFailsAndKeepsContent )
{
    SW_EXPECT_LOG( "FileUtil.CopyFileFailed" );
    const sw::AbsolutePath dir = sw::test::TestRunner::makeScratchPath( "SwCopySelfTest" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( dir ).has_value() );
    const sw::AbsolutePath filePath = dir.join( "self.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, "payload" ).has_value() );

    SW_EXPECT_FALSE( sw::FileUtil::copyFile( filePath, filePath ).has_value() );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( filePath, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "payload" ), text );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( dir ).has_value() );
}

/**
 * @brief [FileTest] 읽기 전용 파일을 읽기 전용이라고 답한다 — 없는 파일 · 폴더는 false
 * @details 에디터는 git LFS 잠금(잠그기 전까지 읽기 전용)을 이 답으로 보여 준다. 쓰기를 다시 허락하면 false 로 돌아온다.
 */
SW_TEST_CASE( FileTest, ReadOnlyFileIsReported )
{
    const sw::AbsolutePath root     = sw::test::TestRunner::makeScratchPath( "SwReadOnlyTest" );
    const sw::AbsolutePath filePath = root.join( "locked.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, "locked" ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::isReadOnlyFile( filePath ) );

    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( filePath, false ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::isReadOnlyFile( filePath ) );

    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( filePath, true ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::isReadOnlyFile( filePath ) );

    SW_EXPECT_FALSE( sw::FileUtil::isReadOnlyFile( root.join( "missing.txt" ) ) );
    SW_EXPECT_FALSE( sw::FileUtil::isReadOnlyFile( root ) );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [FileTest] 원자적 쓰기는 읽기 전용 파일을 바꿔 끼우지 않는다 — false 이고 내용 · 속성이 그대로다(POSIX `rename` 은 대상 권한을 보지 않아 잠금이 뚫렸다)
 */
SW_TEST_CASE( FileTest, WriteRefusesAReadOnlyFile )
{
    SW_EXPECT_LOG( "File.WriteReadOnly" );
    const sw::AbsolutePath filePath = sw::test::TestRunner::makeScratchPath( "locked.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, "kept" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( filePath, false ).has_value() );

    SW_EXPECT_FALSE( sw::FileUtil::writeFile( filePath, "overwritten" ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::isReadOnlyFile( filePath ) );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( filePath, text ).has_value() );
    SW_EXPECT_EQUAL( text, sw::string( "kept" ) );

    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( filePath, true ).has_value() ); // 케이스 폴더 정리가 Windows 에서 읽기 전용 파일을 지우지 못한다
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( filePath, "overwritten" ).has_value() );
}

/**
 * @brief [FileTest] 체크아웃 규칙 안의 읽기 전용 파일은 지우기 · 옮기기 · 덮는 복사가 모두 거절하고 남긴다 — 폴더는 그 아래 파일 하나로 막힌다. 규칙 밖의 읽기 전용은 정리가 지운다
 * @details POSIX 는 폴더 권한만으로, Windows 지우기는 속성을 풀고 지워 잠금(git LFS lockable)이 뚫렸다. 호스트 규칙은 케이스 동안 떼어 두고 끝에 되돌린다.
 */
SW_TEST_CASE( FileTest, CheckedInReadOnlyFileIsNotRemovedOrMoved )
{
    SW_EXPECT_LOG( "File.NotOpenForEdit" );
    const sw::AbsolutePath controlled = sw::test::TestRunner::makeScratchPath( "controlled" );
    const sw::AbsolutePath locked     = controlled.join( "deep/locked.txt" );
    const sw::AbsolutePath loose      = sw::test::TestRunner::makeScratchPath( "loose_copy.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( locked, "kept" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( loose, "copy" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( locked, false ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( loose, false ).has_value() );

    const sw::FileWritePolicy::CheckoutRuleSuspension hostRule = sw::FileWritePolicyTestAccess::suspendCheckoutRule(); // 엔진 호스트가 건 규칙(`AssetPaths`)은 케이스 동안 떼어 둔다
    sw::FileWritePolicy::CheckoutRuleSubscription     rule     = sw::FileWritePolicy::registerCheckoutRule( []( sw::string_view path )
    { return path.find( "/controlled/" ) != sw::string_view::npos; } );
    SW_REQUIRE_TRUE( rule.isActive() );
    const sw::optional<sw::AbsolutePath> found = sw::FileWritePolicy::findNotOpenForEdit( controlled );
    SW_EXPECT_TRUE( found.has_value() && *found == locked );
    SW_EXPECT_FALSE( sw::FileUtil::removeFile( locked ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::tryRemoveFile( locked ) );
    SW_EXPECT_FALSE( sw::FileUtil::removeFolder( controlled ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::renamePath( locked, controlled.join( "moved.txt" ) ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::copyFile( loose, locked ).has_value() );
    const sw::expected<void> lockedWrite = sw::FileWritePolicy::validateWriteAllowed( locked ); // 경로를 스스로 여는 서드파티 저장(DDS · SQLite)이 쓰기 전에 묻는 입구다
    SW_EXPECT_TRUE( lockedWrite.has_value() == false && lockedWrite.error().type() == sw::ErrorType::AccessDenied );
    SW_EXPECT_TRUE( sw::FileUtil::removeFile( loose ).has_value() ); // 규칙 밖의 읽기 전용(속성이 따라온 사본)은 정리가 지운다
    rule.reset();                                                    // 떼어 둔 호스트 규칙은 범위가 끝날 때 빈 칸에 돌아온다

    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( locked, text ).has_value() );
    SW_EXPECT_EQUAL( text, sw::string( "kept" ) );
    SW_EXPECT_TRUE( sw::FileUtil::isReadOnlyFile( locked ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( controlled.join( "moved.txt" ) ) );
    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( locked, true ).has_value() ); // 케이스 폴더 정리는 규칙과 무관하게 지운다 — 다른 케이스와 같게 둔다
}

/**
 * @brief [FileTest] 순회 콜백은 루트로 시작하는 `/` 경로와 디렉터리 여부를 주고, false 를 돌려주면 멈춘다
 */
SW_TEST_CASE( FileTest, DirectoryVisitorReportsEntriesAndStops )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "SwVisitorTest" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( root.join( "a.txt" ), "a" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root.join( "sub" ) ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( root.join( "sub/b.txt" ), "b" ).has_value() );

    uint32 fileCount{ 0 };
    uint32 folderCount{ 0 };
    bool   bAllUnderRoot = true;
    SW_EXPECT_TRUE( sw::FileUtil::forEachFolderEntry( root, sw::ScanDepth::Recursive, [&]( const sw::FolderEntry& entry )
    {
        bAllUnderRoot = bAllUnderRoot && sw::PathUtil::isPathUnderRoot( root.str(), entry._path, sw::RootInclusion::IncludeRoot ) && entry._path.find( '\\' ) == sw::string_view::npos;
        if ( entry._bFolder )
            ++folderCount;
        else
            ++fileCount;
        return true;
    } ) );
    SW_EXPECT_EQUAL( 2u, fileCount );
    SW_EXPECT_EQUAL( 1u, folderCount );
    SW_EXPECT_TRUE( bAllUnderRoot );

    uint32 visitedBeforeStop{ 0 };
    SW_EXPECT_TRUE( sw::FileUtil::forEachFolderEntry( root, sw::ScanDepth::Recursive, [&visitedBeforeStop]( const sw::FolderEntry& )
    {
        ++visitedBeforeStop;
        return false;
    } ) );
    SW_EXPECT_EQUAL( 1u, visitedBeforeStop );
    SW_EXPECT_FALSE( sw::FileUtil::forEachFolderEntry( root.join( "missing" ), sw::ScanDepth::Recursive, []( const sw::FolderEntry& )
    { return true; } ) );
}

/**
 * @brief [FileTest] isRegularFile 은 파일에만 true 이고, exists 는 파일과 폴더 모두에 true 다
 * @details 후보 경로를 차례로 보는 곳(설정 · 낱개 에셋 · 폰트)은 같은 이름의 폴더를 건너뛰어야 다음 후보로 간다.
 */
SW_TEST_CASE( FileTest, RegularFileExcludesDirectories )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "SwRegularFileTest" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    const sw::AbsolutePath filePath = root.join( "plain.txt" );
    const sw::AbsolutePath dirPath  = root.join( "folder.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, "plain" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( dirPath ).has_value() );

    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( filePath ) );
    SW_EXPECT_FALSE( sw::FileUtil::isRegularFile( dirPath ) );
    SW_EXPECT_FALSE( sw::FileUtil::isRegularFile( root.join( "missing.txt" ) ) );

    SW_EXPECT_TRUE( sw::FileUtil::exists( filePath ) );
    SW_EXPECT_TRUE( sw::FileUtil::exists( dirPath ) );
}

/**
 * @brief [FileTest] findPathIgnoringCase 는 소문자 키를 실제 디스크 표기로 풀고, 없으면 빈 문자열이다
 * @details 대소문자를 구분하는 파일 시스템(Linux)에서 소문자 id 로 기록한 입력을 다시 열려면 이 풀이가 필요하다.
 */
SW_TEST_CASE( FileTest, FindPathIgnoringCaseReturnsTheDiskSpelling )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "SwIgnoreCaseRoot" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root.join( "MixedDir/Sub" ) ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( root.join( "MixedDir/Sub/File.TXT" ), "x" ).has_value() );

    const sw::AbsolutePath found = sw::FileUtil::findPathIgnoringCase( root, "mixeddir/sub/file.txt" );
    SW_EXPECT_EQUAL( root.join( "MixedDir/Sub/File.TXT" ).str(), found.str() );
    SW_EXPECT_TRUE( sw::FileUtil::exists( found ) );
    SW_EXPECT_TRUE( sw::FileUtil::findPathIgnoringCase( root, "mixeddir/sub/missing.txt" ).empty() );
    SW_EXPECT_TRUE( sw::FileUtil::findPathIgnoringCase( root, "nodir/sub/file.txt" ).empty() );
}

/**
 * @brief [FileTest] makePathIgnoringCase 는 있는 성분은 디스크 표기로, 없는 성분부터는 받은 표기 그대로 잇는다
 * @details 쓰기용이다 — 소문자 id 를 그대로 이으면 대소문자를 구분하는 파일 시스템(Linux)에서 이미 있는 폴더 옆에 대소문자만 다른 새 폴더가 생긴다.
 */
SW_TEST_CASE( FileTest, MakePathIgnoringCaseKeepsExistingSpellingAndAppendsTheRest )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "SwMakePathCaseRoot" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root.join( "MixedDir/Sub" ) ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( root.join( "MixedDir/Sub/File.TXT" ), "x" ).has_value() );
    const sw::string base = sw::PathUtil::normalizeSeparators( root.str() );

    // 있는 파일: 디스크 표기로 풀려 같은 파일을 가리킨다(둘째 쓰기가 옆 파일을 만들지 않는다).
    SW_EXPECT_EQUAL( root.join( "MixedDir/Sub/File.TXT" ).str(), sw::FileUtil::makePathIgnoringCase( root, "mixeddir/sub/file.txt" ).str() );
    // 새 파일: 있는 폴더는 디스크 표기이고 파일 이름은 받은 표기다. 구분자는 `\` 도 받는다.
    SW_EXPECT_EQUAL( root.join( "MixedDir/Sub/New.Txt" ).str(), sw::FileUtil::makePathIgnoringCase( root, "MIXEDDIR\\sub/New.Txt" ).str() );
    // 새 폴더: 없는 성분부터는 받은 표기를 그대로 잇고 그 아래는 훑지 않는다.
    SW_EXPECT_EQUAL( root.join( "MixedDir/Fresh/Deep/x.txt" ).str(), sw::FileUtil::makePathIgnoringCase( root, "mixeddir/Fresh/Deep/x.txt" ).str() );
    SW_EXPECT_EQUAL( root.join( "NoDir/a.txt" ).str(), sw::FileUtil::makePathIgnoringCase( root, "NoDir/a.txt" ).str() );
    SW_EXPECT_EQUAL( base, sw::FileUtil::makePathIgnoringCase( root, "" ).str() );
}

/**
 * @brief [FileTest] 덧붙이기는 파일 끝에 쓰고 없는 파일은 만든다
 */
SW_TEST_CASE( FileTest, AppendTextFileAddsToTheEnd )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "SwAppendRoot" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    const sw::AbsolutePath path = root.join( "Spool.txt" );

    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "a\n", sw::FileWriteParams{ sw::FileWriteMode::Append } ).has_value() ); // 없는 파일은 만든다
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "b\n", sw::FileWriteParams{ sw::FileWriteMode::Append } ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::writeFile( path, "", sw::FileWriteParams{ sw::FileWriteMode::Append } ).has_value() ); // 빈 글은 아무것도 더하지 않고 성공이다
    const uint8 bytes[] = { 'c', '\n' };                                                                                 // 바이트 판도 같은 덧붙이기다
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, bytes, sizeof( bytes ), sw::FileWriteParams{ sw::FileWriteMode::Append, sw::FileSyncMode::Durable } ).has_value() );

    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "a\nb\nc\n" ), text );
}

/**
 * @brief [FileTest] 쓰기 게이트가 거절하면 덧붙이기 · 휴지통 · 쓰기 · 지우기가 모두 `AccessDenied` 이고 원본은 그대로다
 * @details 파일을 바꾸는 입구가 모두 `validateWriteAllowed` 를 지나고 결과가 `AccessDenied` 인지 본다. 휴지통은 거절하는 쪽만 본다(통과하면 실제로 휴지통에 간다).
 *          게이트는 프로세스 전역이라 단언이 중간에 끝내지 않도록 결과를 모은 뒤 걷고 판정한다.
 */
SW_TEST_CASE( FileTest, WriteFilterRefusesEveryMutatingEntry )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "SwWriteFilterRoot" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    const sw::AbsolutePath path = root.join( "Guarded.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "keep" ).has_value() );

    // 게이트 거절은 입구 결과의 종류로도 갈린다(OS 실패 `ExternalFailure` 와 다르다)
    const auto isDenied = []( const sw::expected<void>& result )
    { return result.has_value() == false && result.error().type() == sw::ErrorType::AccessDenied; };
    bool bWritten  = false;
    bool bAppended = false;
    bool bTrashed  = false;
    bool bRemoved  = false;
    {
        SW_EXPECT_LOG( "File.WriteRefused" ); // 게이트가 거절한 쓰기는 오류로 남는다
        sw::FileWritePolicy::WriteFilterSubscription filter = sw::FileWritePolicy::registerWriteFilter( &rejectEveryWrite );
        bWritten                                            = isDenied( sw::FileUtil::writeFile( path, "changed" ) );
        bAppended                                           = isDenied( sw::FileUtil::writeFile( path, "more", sw::FileWriteParams{ sw::FileWriteMode::Append } ) );
        bTrashed                                            = isDenied( sw::FileUtil::moveToRecycleBin( sw::vector<sw::AbsolutePath>{ path } ) );
        bRemoved                                            = isDenied( sw::FileUtil::removeFile( path ) );
        filter.reset();
    }

    SW_EXPECT_TRUE( bWritten );
    SW_EXPECT_TRUE( bAppended );
    SW_EXPECT_TRUE( bTrashed );
    SW_EXPECT_TRUE( bRemoved );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "keep" ), text );
}

/**
 * @brief [FileTest] 미리 푼 폴더(`ResolvedFolder`)의 가두기 · 막기 판정은 경로 판과 답이 같고, 풀리지 않은 폴더로는 어느 쪽도 참이 아니다
 * @details 쓰기 게이트가 지킬 폴더를 쓰기마다 다시 풀지 않게 세울 때 한 번 푼 값으로 판정한다. 링크가 낀 경우는 플랫폼 케이스(`TestFileWindows` · `TestFilePosix`)가 본다.
 */
SW_TEST_CASE( FileTest, ResolvedFolderJudgesLikeThePath )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "SwResolvedFolderRoot" );
    const sw::AbsolutePath guarded = root.join( "guarded" );
    const sw::AbsolutePath open    = root.join( "open" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( guarded ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( open ).has_value() );
    const sw::ResolvedFolder resolvedGuarded = sw::ResolvedFolder::resolve( guarded );
    SW_REQUIRE_FALSE( resolvedGuarded._realPath.empty() );

    // 아직 없는 하위 폴더 아래의 새 파일도 같은 답이다(있는 조상을 연다)
    const sw::expected<sw::FileWriteTarget> inside  = sw::FileWriteTarget::open( guarded.join( "new/file.txt" ) );
    const sw::expected<sw::FileWriteTarget> outside = sw::FileWriteTarget::open( open.join( "file.txt" ) );
    SW_REQUIRE_TRUE( inside.has_value() && outside.has_value() );
    for ( const sw::RootInclusion inclusion : { sw::RootInclusion::IncludeRoot, sw::RootInclusion::ExcludeRoot } )
    {
        SW_EXPECT_EQUAL( inside->canReach( guarded, inclusion ), inside->canReach( resolvedGuarded, inclusion ) );
        SW_EXPECT_EQUAL( inside->isUnder( guarded, inclusion ), inside->isUnder( resolvedGuarded, inclusion ) );
        SW_EXPECT_EQUAL( outside->canReach( guarded, inclusion ), outside->canReach( resolvedGuarded, inclusion ) );
        SW_EXPECT_EQUAL( outside->isUnder( guarded, inclusion ), outside->isUnder( resolvedGuarded, inclusion ) );
    }
    SW_EXPECT_TRUE( inside->canReach( resolvedGuarded, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( inside->isUnder( resolvedGuarded, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_FALSE( outside->canReach( resolvedGuarded, sw::RootInclusion::IncludeRoot ) );
    SW_EXPECT_FALSE( outside->isUnder( resolvedGuarded, sw::RootInclusion::IncludeRoot ) );

    const sw::ResolvedFolder unresolved{}; // 빈 폴더 — 지킬 것이 없다
    SW_EXPECT_FALSE( inside->canReach( unresolved, sw::RootInclusion::IncludeRoot ) );
    SW_EXPECT_FALSE( inside->isUnder( unresolved, sw::RootInclusion::IncludeRoot ) );
}

#if defined( SW_PLATFORM_LINUX )
/** @brief [FileTest] 휴지통: 파일이 files 로 옮겨지고 info 에 원래 경로가 인코딩되어 남는다. 같은 이름은 번호를 붙여 덮어쓰지 않는다. 없는 파일은 실패하고 정보 파일을 남기지 않는다 */
SW_TEST_CASE( FileTest, LinuxTrashFollowsFreedesktop )
{
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "TrashRoot" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    const sw::test::ScopedEnvironmentVariable dataHome{ "XDG_DATA_HOME", root.join( "data" ).str() };
    SW_EXPECT_TRUE( sw::PlatformFileUtil::hasRecycleBin() );

    const sw::AbsolutePath path = root.join( "my file.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "first" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::moveToRecycleBin( { path } ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::exists( path ) );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( root.join( "data/Trash/files/my file.txt" ), text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "first" ), text );
    sw::string info;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( root.join( "data/Trash/info/my file.txt.trashinfo" ), info ).has_value() );
    SW_EXPECT_TRUE( info.find( "[Trash Info]" ) == 0 );
    SW_EXPECT_TRUE( info.find( "my%20file.txt" ) != sw::string::npos );
    SW_EXPECT_TRUE( info.find( "DeletionDate=" ) != sw::string::npos );

    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "second" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::moveToRecycleBin( { path } ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( root.join( "data/Trash/files/my file.txt.1" ), text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "second" ), text );
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( root.join( "data/Trash/files/my file.txt" ), text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "first" ), text );

    SW_EXPECT_FALSE( sw::PlatformFileUtil::moveToRecycleBin( { root.join( "nothing.txt" ) } ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( root.join( "data/Trash/info/nothing.txt.trashinfo" ) ) );
}

/**
 * @brief [FileTest] 휴지통: 홈 휴지통과 다른 파일 시스템(`/dev/shm` tmpfs)의 파일은 그 파일 시스템 꼭대기의 `.Trash-<uid>` 로 간다.
 * @details 홈 휴지통 하나일 때는 다른 파일 시스템 사이 rename 이 실패해 버리지 못했다. `/dev/shm` 이 없거나 같은 장치인 환경에서는 볼 것이 없다.
 */
SW_TEST_CASE( FileTest, LinuxTrashUsesVolumeTrashAcrossFileSystems )
{
    struct stat            shmStat{};
    struct stat            scratchStat{};
    const sw::AbsolutePath root = sw::test::TestRunner::makeScratchPath( "VolumeTrashRoot" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( root ).has_value() );
    const bool bBothStatRead = ::stat( "/dev/shm", &shmStat ) == 0 && ::stat( root.c_str(), &scratchStat ) == 0;
    if ( bBothStatRead == false || shmStat.st_dev == scratchStat.st_dev )
        return;
    struct stat devStat{};
    if ( ::stat( "/dev", &devStat ) != 0 || devStat.st_dev == shmStat.st_dev )
        return; // 꼭대기가 /dev/shm 이 아니다

    const sw::test::ScopedEnvironmentVariable dataHome{ "XDG_DATA_HOME", root.join( "data" ).str() };

    sw::fixed_string<sw::constant::buffer::kMax64> name;
    formatstring( name, "sw_volume_trash_%#.txt", static_cast<uint64>( ::getpid() ) );
    const sw::AbsolutePath path = sw::FileUtil::toDiskPath( "/dev/shm" ).join( name.view() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "volume" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::moveToRecycleBin( { path } ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::exists( path ) );

    const uint64                                    uid = static_cast<uint64>( ::getuid() );
    sw::fixed_string<sw::constant::buffer::kMax256> trashedFile;
    formatstring( trashedFile, "/dev/shm/.Trash-%#/files/%#", uid, name.c_str() );
    sw::fixed_string<sw::constant::buffer::kMax256> trashInfo;
    formatstring( trashInfo, "/dev/shm/.Trash-%#/info/%#.trashinfo", uid, name.c_str() );
    sw::fixed_string<sw::constant::buffer::kMax1024> homeTrashedFile;
    formatstring( homeTrashedFile, "%#/data/Trash/files/%#", root.str(), name.c_str() );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( sw::FileUtil::toDiskPath( trashedFile.view() ), text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "volume" ), text );
    SW_EXPECT_TRUE( sw::FileUtil::exists( sw::FileUtil::toDiskPath( trashInfo.view() ) ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( sw::FileUtil::toDiskPath( homeTrashedFile.view() ) ) );

    SW_EXPECT_TRUE( sw::FileUtil::removeFile( sw::FileUtil::toDiskPath( trashedFile.view() ) ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::removeFile( sw::FileUtil::toDiskPath( trashInfo.view() ) ).has_value() );
}
#endif

/**
 * @brief [FileTest] 로그 없는 원자적 쓰기(`FailureLog::Quiet`)는 쓴 것 · 읽기 전용 대상 거절을 오류 종류로 돌려준다
 * @details DDC 처럼 같은 자리를 다투는 것이 정상인 캐시가 쓴다 — 교체에 진 것을 오류 로그 없이 받아 그 자리를 다시 본다.
 */
SW_TEST_CASE( FileTest, QuietWriteFileReportsTheResult )
{
    using namespace sw;
    const sw::AbsolutePath path = test::TestRunner::makeScratchPath( "TryWrite" ).join( "entry.bin" );
    const vector<uint8>    bytes{ 1, 2, 3 };
    const FileWriteParams  quiet{ FailureLog::Quiet };
    SW_EXPECT_TRUE( FileUtil::writeFile( path, bytes.data(), bytes.size(), quiet ).has_value() );
    vector<uint8> read;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, read ).has_value() );
    SW_EXPECT_TRUE( read == bytes );

    SW_REQUIRE_TRUE( FileUtil::setWritable( path, false ).has_value() );
    const vector<uint8>  changed{ 9 };
    const expected<void> refused = FileUtil::writeFile( path, changed.data(), changed.size(), quiet );
    SW_EXPECT_TRUE( refused.has_value() == false && refused.error().type() == ErrorType::AccessDenied );
    SW_REQUIRE_TRUE( FileUtil::readFile( path, read ).has_value() );
    SW_EXPECT_TRUE( read == bytes );
    SW_REQUIRE_TRUE( FileUtil::setWritable( path, true ).has_value() );
    const expected<void> empty = FileUtil::writeFile( path, nullptr, 0, quiet );
    SW_EXPECT_TRUE( empty.has_value() == false && empty.error().type() == ErrorType::ExternalFailure );
}

/**
 * @brief 파일 읽기 · 쓰기 관찰자와 쓰기 게이트는 칸마다 하나다 — 걸린 동안 둘째 등록은 단언하고 앞 것을 덮지 않으며, 토큰이 사라지면 떨어진다(호스트의 관찰자는 범위 동안 떼어 둔다)
 */
SW_TEST_CASE( FileTest, SecondFileObserverOrWriteFilterBindAsserts )
{
    const sw::PlatformFileUtil::ReadObserverSuspension  readSuspension  = sw::PlatformFileUtilTestAccess::suspendReadObserver();
    const sw::PlatformFileUtil::WriteObserverSuspension writeSuspension = sw::PlatformFileUtilTestAccess::suspendWriteObserver();
    const sw::FileReadListener                          firstRead       = kSilentReadObserverForTest;
    const sw::FileReadListener                          secondRead      = kSilentReadObserverForTest;
    const sw::FileWriteListener                         firstWrite      = kSilentWriteObserverForTest;
    const sw::FileWriteListener                         secondWrite     = kSilentWriteObserverForTest;

    sw::test::ScopedAssertCapture capture;
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 이중 등록 단언은 이 테스트가 보려는 대상이다
    {
        const sw::PlatformFileUtil::ReadObserverSubscription  read   = sw::PlatformFileUtil::registerReadObserver( &firstRead );
        const sw::PlatformFileUtil::WriteObserverSubscription write  = sw::PlatformFileUtil::registerWriteObserver( &firstWrite );
        const sw::FileWritePolicy::WriteFilterSubscription    filter = sw::FileWritePolicy::registerWriteFilter( &allowEveryWriteForTest );
        SW_EXPECT_TRUE( read.isActive() && write.isActive() && filter.isActive() );

        SW_EXPECT_FALSE( sw::PlatformFileUtil::registerReadObserver( &secondRead ).isActive() );
        SW_EXPECT_FALSE( sw::PlatformFileUtil::registerWriteObserver( &secondWrite ).isActive() );
        SW_EXPECT_FALSE( sw::FileWritePolicy::registerWriteFilter( &allowEveryWriteForTest ).isActive() );
        if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 3u, capture.getCount() );
    }
    // 토큰이 사라져 칸이 비었다 — 다시 걸린다(앞 등록이 남아 있으면 단언이 하나 더 센다)
    const sw::PlatformFileUtil::ReadObserverSubscription again = sw::PlatformFileUtil::registerReadObserver( &secondRead );
    SW_EXPECT_TRUE( again.isActive() );
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 3u, capture.getCount() );
}

/**
 * @brief 체크아웃 규칙은 칸 하나다 — 걸린 동안 둘째 등록은 단언하고 앞 규칙을 덮지 않으며, 토큰이 사라지면 규칙이 걷힌다
 */
SW_TEST_CASE( FileTest, SecondCheckoutRuleBindAssertsAndTokenReleasesRule )
{
    const sw::FileWritePolicy::CheckoutRuleSuspension hostRule = sw::FileWritePolicyTestAccess::suspendCheckoutRule();
    const sw::AbsolutePath                            locked   = sw::test::TestRunner::makeScratchPath( "rule/locked.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( locked, "kept" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( locked, false ).has_value() );

    sw::test::ScopedAssertCapture capture;
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 이중 등록 단언은 이 테스트가 보려는 대상이다
    {
        const sw::FileWritePolicy::CheckoutRuleSubscription first = sw::FileWritePolicy::registerCheckoutRule( &lockEveryPathForTest );
        SW_EXPECT_TRUE( first.isActive() );
        SW_EXPECT_FALSE( sw::FileWritePolicy::registerCheckoutRule( &lockNoPathForTest ).isActive() );
        SW_EXPECT_TRUE( sw::FileWritePolicy::findNotOpenForEdit( locked ).has_value() ); // 거절된 둘째 토큰이 사라져도 앞 규칙은 그대로다
        if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    SW_EXPECT_FALSE( sw::FileWritePolicy::findNotOpenForEdit( locked ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::setWritable( locked, true ).has_value() );
}

/**
 * @brief 바깥 프로세스가 끝났다는 알림은 만들기 · 지우기 세대를 모두 올린다 — 경로 캐시가 옛 "없음" 도 옛 "있음" 도 믿지 않게 한다
 */
SW_TEST_CASE( FileTest, ExternalChangesAdvanceBothEpochs )
{
    const uint64 creationEpoch = sw::FileUtil::getCreationEpoch();
    const uint64 removalEpoch  = sw::FileUtil::getRemovalEpoch();
    sw::FileUtil::recordExternalChanges();
    SW_EXPECT_TRUE( sw::FileUtil::getCreationEpoch() > creationEpoch );
    SW_EXPECT_TRUE( sw::FileUtil::getRemovalEpoch() > removalEpoch );
}

/**
 * @brief [FileTest] 폴더 바로 아래 한 칸의 파일 이름만 통과한다 — 바깥에서 온 이름(팩 장부 줄 · 파일 서버 목록)으로 폴더 밖을 지우거나 쓰지 않게 한다
 * @details 변이: 팩 쿠커는 장부 줄을 그대로 팩 폴더에 이어 지웠다(`../../x.pack` 이 폴더 밖 파일을 지운다).
 */
SW_TEST_CASE( FileTest, PlainFileNameRejectsEscapes )
{
    SW_EXPECT_TRUE( sw::PathUtil::isPlainFileName( "game.hub.pack" ) );
    for ( const sw::string_view name : { sw::string_view( "" ), sw::string_view( "." ), sw::string_view( ".." ), sw::string_view( "../x.pack" ), sw::string_view( "a/b.pack" ),
                                         sw::string_view( "a\\b.pack" ), sw::string_view( "C:x.pack" ), sw::string_view( "x\0.pack", 7 ) } )
    {
        SW_EXPECT_FALSE( sw::PathUtil::isPlainFileName( name ) );
    }
}

SW_TEST_FILE_END()
