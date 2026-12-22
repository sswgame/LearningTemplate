#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWriteID )

// 쓰기 입구(`AssetPaths::toDiskPath`)는 에셋 id 만 받는다 — 전역 id 는 그 도메인 루트 아래(없는 파일도), 상대 키는 읽기가 고른 있는 파일이다.

using namespace sw;

/**
 * @brief [WriteIDTest] 에셋 id 글자 · 도메인 판정은 대소문자를 접고, 도메인 이름뿐인 글이나 이름이 이어지는 글(`engines/`)은 도메인 아래가 아니다
 * @details 글 안 참조를 찾는 에디터 색인과 참조 칸 뽑기가 이 판정 하나를 쓴다. 한쪽만 대소문자를 가리면 한쪽이 찾은 참조를 다른 쪽이 고치지 못한다.
 */
SW_TEST_CASE( WriteIDTest, AssetIDCharAndDomainFoldCase )
{
    SW_EXPECT_TRUE( AssetPaths::isAssetIDChar( 'A' ) && AssetPaths::isAssetIDChar( '/' ) && AssetPaths::isAssetIDChar( '-' ) );
    SW_EXPECT_FALSE( AssetPaths::isAssetIDChar( ':' ) || AssetPaths::isAssetIDChar( '#' ) || AssetPaths::isAssetIDChar( ' ' ) );
    const vector<string> listDomain{ "engine", "game/hub" };
    SW_EXPECT_TRUE( AssetPaths::startsWithDomain( "Engine/shaders/lit.hlsl", listDomain ) );
    SW_EXPECT_TRUE( AssetPaths::startsWithDomain( "game/hub/maps/a.scene.xml", listDomain ) );
    SW_EXPECT_FALSE( AssetPaths::startsWithDomain( "engine", listDomain ) );
    SW_EXPECT_FALSE( AssetPaths::startsWithDomain( "engines/x", listDomain ) );
}

SW_TEST_CASE( WriteIDTest, GlobalIDKeepsItsDomain )
{
    const optional<DiskPath> path = engine::getSubsystem<AssetPaths>().toDiskPath( "common/materials/new_not_yet.material" );
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_EQUAL( engine::getSubsystem<AssetPaths>().toAssetID( *path ), string( "common/materials/new_not_yet.material" ) );
}

/**
 * @brief [WriteIDTest] 콘텐츠 트리에 쓰는 자리는 모든 플랫폼에서 소문자다 — 대문자가 섞인 id 를 풀어도 도메인 루트 아래 부분은 소문자이고, `toAssetID` 왕복도 소문자 id 다
 * @details 사용자 규칙("에셋 경로 아래에 저장할 때는 무조건 소문자")의 그물. 비교 자리를 OS 대소문자 규칙으로 바꿔도 쓰는 자리는 이 규칙을 지킨다.
 *          변이: `toDiskPath` 가 id 를 접지 않고(`normalizeAssetID` 를 건너뛰고) 이으면 리눅스 · Windows 모두 `Test/MixedCase.XML` 이 남아 진다.
 */
SW_TEST_CASE( WriteIDTest, MixedCaseIDWritesLowercaseInTheContentTree )
{
    const AssetPaths&        assetPaths = engine::getSubsystem<AssetPaths>();
    const optional<DiskPath> domainRoot = assetPaths.toDiskPath( "engine" );
    const optional<DiskPath> path       = assetPaths.toDiskPath( "engine/Write_ID_Test_Not_Yet/MixedCase.XML" );
    SW_REQUIRE_TRUE( domainRoot.has_value() && path.has_value() );
    string relative;
    SW_REQUIRE_TRUE( PathText::tryMakePathUnderRoot( domainRoot->str(), path->str(), relative ) );
    SW_EXPECT_EQUAL( string( "write_id_test_not_yet/mixedcase.xml" ), relative ); // 원래 철자를 돌려주는 판정이라 대소문자가 그대로 보인다
    SW_EXPECT_EQUAL( string( "engine/write_id_test_not_yet/mixedcase.xml" ), assetPaths.toAssetID( *path ) );
}

/**
 * @brief [WriteIDTest] 콘텐츠 트리에 새로 생기는 이름은 쓰기 경로가 막는다 — 대문자가 든 새 자리는 거절, 소문자 · 트리 밖은 통과. 입구가 이름을 접지 않아도 대문자 파일이 생기지 않는다
 * @details 변이: 규칙을 걸지 않거나(`AssetPaths::initialize`) 상대 부분이 아닌 전체 경로를 보면(`Content` 의 C) 첫 · 둘째 단언이 진다.
 */
SW_TEST_CASE( WriteIDTest, NewNamesUnderContentMustBeLowercase )
{
    const AbsolutePath                       content = ProcessRoots::get()._content;
    StringBuilder<constant::buffer::kMax512> engineUpper;
    engineUpper.appendFormat( "%#/engine/write_id_test_not_yet/Upper.txt", content.str() );
    SW_EXPECT_FALSE( AssetPaths::validateLowercaseAssetName( engineUpper.view() ).has_value() );
    StringBuilder<constant::buffer::kMax512> engineLower;
    engineLower.appendFormat( "%#/engine/write_id_test_not_yet/lower.txt", content.str() );
    SW_EXPECT_TRUE( AssetPaths::validateLowercaseAssetName( engineLower.view() ).has_value() );
    StringBuilder<constant::buffer::kMax512> savedUpper;
    savedUpper.appendFormat( "%#/Automation/Upper.txt", ProcessRoots::get()._saved.str() );
    SW_EXPECT_TRUE( AssetPaths::validateLowercaseAssetName( savedUpper.view() ).has_value() );

    // 쓰기 경로가 그 규칙을 지난다(엔진이 선 프로세스는 규칙이 걸려 있다) — 파일이 생기지 않는다.
    StringBuilder<constant::buffer::kMax512> upperFileBuilder;
    upperFileBuilder.appendFormat( "%#/scratch/write_id_test_not_yet/Upper.txt", content.str() );
    const AbsolutePath upperFile = FileUtil::toDiskPath( upperFileBuilder.view() );
    SW_EXPECT_LOG( "File.CreateRefused" );
    SW_EXPECT_FALSE( FileUtil::writeFile( upperFile, "x" ).has_value() );
    SW_EXPECT_FALSE( FileUtil::exists( upperFile ) );

    // 폴더를 만드는 입구도 같은 규칙이다 — 대문자 이름의 빈 폴더가 생기지 않는다. 소문자 폴더는 만든다.
    StringBuilder<constant::buffer::kMax512> upperFolderBuilder;
    upperFolderBuilder.appendFormat( "%#/scratch/write_id_test_not_yet/UpperFolder", content.str() );
    const AbsolutePath upperFolder = FileUtil::toDiskPath( upperFolderBuilder.view() );
    SW_EXPECT_LOG( "File.CreateRefused" );
    SW_EXPECT_FALSE( FileUtil::ensureFolderExists( upperFolder ).has_value() );
    SW_EXPECT_FALSE( FileUtil::isFolder( upperFolder ) );
    StringBuilder<constant::buffer::kMax512> lowerFolder;
    lowerFolder.appendFormat( "%#/scratch/write_id_test_not_yet/lower_folder", content.str() );
    SW_EXPECT_TRUE( FileUtil::ensureFolderExists( FileUtil::toDiskPath( lowerFolder.view() ) ).has_value() );
    StringBuilder<constant::buffer::kMax512> testFolder;
    testFolder.appendFormat( "%#/scratch/write_id_test_not_yet", content.str() );
    (void)FileUtil::removeFolder( FileUtil::toDiskPath( testFolder.view() ) ); // 못 지우면 경고만 남는다 — 다음 실행이 같은 이름을 다시 쓴다
}

SW_TEST_CASE( WriteIDTest, RelativeKeyWritesTheFileReadingPicked )
{
    // engine 에만 있는 상대 키 — 읽기가 고른 그 파일에 쓴다(검색 순서의 앞 도메인에 새로 만들지 않는다).
    const optional<DiskPath> path = engine::getSubsystem<AssetPaths>().toDiskPath( "shaders/forward_lit.hlsl" );
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_EQUAL( engine::getSubsystem<AssetPaths>().toAssetID( *path ), string( "engine/shaders/forward_lit.hlsl" ) );
}

// 작업 도메인은 폴더가 아직 없어도 도메인이다(빈 트리의 첫 쓰기) — 상대 키로 거절하지 않는다.
SW_TEST_CASE( WriteIDTest, ScratchDomainNeedsNoFolderYet )
{
    const optional<DiskPath> path = engine::getSubsystem<AssetPaths>().toDiskPath( "scratch/write_id_test_not_yet/new.appearance.xml" );
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_EQUAL( engine::getSubsystem<AssetPaths>().toAssetID( *path ), string( "scratch/write_id_test_not_yet/new.appearance.xml" ) );
}

SW_TEST_CASE( WriteIDTest, MissingRelativeKeyHasNoDomain )
{
    SW_EXPECT_LOG( "AssetPaths.WriteRelativeKeyMissing" );
    SW_EXPECT_FALSE( engine::getSubsystem<AssetPaths>().toDiskPath( "materials/no_such_file_anywhere.material" ).has_value() ); // 작업 폴더로 물러나지 않는다
}

SW_TEST_CASE( WriteIDTest, ParentComponentLeavesTheTree )
{
    SW_EXPECT_LOG( "AssetPaths.WriteNotAssetID" );
    SW_EXPECT_FALSE( engine::getSubsystem<AssetPaths>().toDiskPath( "engine/../../x.txt" ).has_value() );
}

SW_TEST_CASE( WriteIDTest, DiskPathIsNotAnAssetID )
{
    // 디스크 경로는 쓰기 입구에 들어오지 않는다 — 디스크에 쓰는 쪽은 `save*(AbsolutePath)` 를 바로 부른다.
    SW_EXPECT_LOG( "AssetPaths.WriteNotAssetID" );
    SW_EXPECT_FALSE( engine::getSubsystem<AssetPaths>().toDiskPath( ProcessRoots::get()._content.join( "engine/x.txt" ).str() ).has_value() );
    SW_EXPECT_TRUE( AssetPaths::normalizeAssetID( ProcessRoots::get()._content.str() ).empty() );
}

/**
 * @brief [WriteIDTest] `:` · NUL 이 든 글은 에셋 id 가 아니다. 받으면 Windows 에서 `engine/x.xml:stream` 이 대체 데이터 스트림으로 풀리고 NUL 은 OS 호출에서 글을 자른다
 */
SW_TEST_CASE( WriteIDTest, ColonOrNulIsNotAnAssetID )
{
    const AssetPaths& assetPaths = engine::getSubsystem<AssetPaths>();
    SW_EXPECT_TRUE( AssetPaths::normalizeAssetID( "engine/x.xml:stream" ).empty() );
    SW_EXPECT_TRUE( AssetPaths::normalizeAssetID( string_view( "engine/x\0.xml", 13 ) ).empty() );
    SW_EXPECT_FALSE( assetPaths.findLooseFile( "engine:x" ).has_value() );
    SW_EXPECT_LOG( "AssetPaths.WriteNotAssetID" );
    SW_EXPECT_FALSE( assetPaths.toDiskPath( "engine/x.xml:stream" ).has_value() );
}

namespace
{
    template <typename T, typename = void>
    struct CanCloseCookSession : std::false_type
    {
    };
    template <typename T>
    struct CanCloseCookSession<T, std::void_t<decltype( std::declval<T&>().closeCookSession() )>> : std::true_type
    {
    };
} // namespace

/**
 * @brief [WriteIDTest] 쿠킹 세션은 `CookSession` 토큰으로만 열고 닫는다. 밖에서 짝 없이 닫으면 깊이가 -1 이 되어 다음에 연 세션이 닫힌 것으로 보인다
 */
SW_TEST_CASE( WriteIDTest, CookSessionClosesOnlyThroughItsToken )
{
    SW_EXPECT_FALSE( CanCloseCookSession<AssetPaths>::value );
}

SW_TEST_CASE( WriteIDTest, BareDomainIsTheDomainRoot )
{
    // 도메인 이름만인 id 는 그 도메인 루트다(에디터의 도메인 폴더 - 콘텐츠 브라우저 루트). `game` 은 팩 이름까지가 도메인이다.
    const optional<DiskPath> path = engine::getSubsystem<AssetPaths>().toDiskPath( "engine" );
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_TRUE( FileUtil::isFolder( *path ) );
    SW_EXPECT_EQUAL( ProcessRoots::get()._content.join( "engine" ).str(), path->str() );
}

/**
 * @brief [WriteIDTest] 도메인 가르기가 팩 머리 목록으로 두 마디 도메인을 고르고, 그 밖은 첫 마디를 도메인으로 보는지 검증
 * @details 음성 대조: 머리 목록 대신 `game` 만 보면 `dlc/winter/…` 가 한 마디 도메인 `dlc` 로 갈린다. 목록에 없는 `game` 은 한 마디 도메인이다(코드가 이름을 알지 않는다).
 */
SW_TEST_CASE( WriteIDTest, ParseDomainUsesPackHeadList )
{
    const vector<string> listPackDomain{ "game", "dlc" };

    const AssetDomainParts game = AssetPaths::parseDomain( "game/hub/maps/a.scene.xml", listPackDomain );
    SW_EXPECT_TRUE( game._kind == AssetDomainKind::Pack );
    SW_EXPECT_TRUE( game._head == "game" );
    SW_EXPECT_TRUE( game._domain == "game/hub" );
    SW_EXPECT_TRUE( game._relative == "maps/a.scene.xml" );

    const AssetDomainParts dlc = AssetPaths::parseDomain( "dlc/winter/b.mesh", listPackDomain );
    SW_EXPECT_TRUE( dlc._kind == AssetDomainKind::Pack );
    SW_EXPECT_TRUE( dlc._domain == "dlc/winter" );
    SW_EXPECT_TRUE( dlc._relative == "b.mesh" );

    const AssetDomainParts packOnly = AssetPaths::parseDomain( "game/hub", listPackDomain );
    SW_EXPECT_TRUE( packOnly._kind == AssetDomainKind::Pack );
    SW_EXPECT_TRUE( packOnly._domain == "game/hub" );
    SW_EXPECT_TRUE( packOnly._relative.empty() );

    const AssetDomainParts layer = AssetPaths::parseDomain( "common/prefabs/c.prefab.xml", listPackDomain );
    SW_EXPECT_TRUE( layer._kind == AssetDomainKind::Layer );
    SW_EXPECT_TRUE( layer._domain == "common" );
    SW_EXPECT_TRUE( layer._relative == "prefabs/c.prefab.xml" );

    const AssetDomainParts notListed = AssetPaths::parseDomain( "game/hub/a.xml", vector<string>{} );
    SW_EXPECT_TRUE( notListed._kind == AssetDomainKind::Layer );
    SW_EXPECT_TRUE( notListed._domain == "game" );

    const AssetDomainParts bare = AssetPaths::parseDomain( "redirects.xml", listPackDomain );
    SW_EXPECT_TRUE( bare._kind == AssetDomainKind::None );
    SW_EXPECT_TRUE( bare._domain.empty() );
    SW_EXPECT_TRUE( bare._relative == "redirects.xml" );

    const AssetDomainParts empty = AssetPaths::parseDomain( "", listPackDomain );
    SW_EXPECT_TRUE( empty._kind == AssetDomainKind::None );
    SW_EXPECT_TRUE( empty._relative.empty() );
}

SW_TEST_FILE_END()
