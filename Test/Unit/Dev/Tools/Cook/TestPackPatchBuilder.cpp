#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"

#include "Dev/Tools/Cook/PackPatchBuilder.h"

#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"

#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Cook/PackPatchBuilderTestAccess.h"
#include "Unit/Engine/Data/Content/Pack/PackManagerTestAccess.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"

SW_TEST_FILE_BEGIN( TestPackPatchBuilder )

using namespace sw;

// 패치 서명 개인 키는 비밀 형식이다: 서명자를 복사 · 옮기기로 키 사본을 늘리지 못하고(옮기기도 키를 복사한다), 글로 바꿔 로그 서식에 넘기지 못한다
static_assert( std::is_copy_constructible_v<PackPatchSigner> == false && std::is_copy_assignable_v<PackPatchSigner> == false );
static_assert( std::is_move_constructible_v<PackPatchSigner> == false && std::is_move_assignable_v<PackPatchSigner> == false );
static_assert( std::is_same_v<decltype( std::declval<const PackPatchSigner&>().getPrivateKeyPEM() ), const SecretText&> );
// 제공자 없는 서명자는 만들 수 없다 — "서명 안 함" 은 담는 쪽의 빈 optional 하나다
static_assert( std::is_default_constructible_v<PackPatchSigner> == false );

namespace
{
    struct PackPatchBuilderTestUtil
    {
        /** @brief 팩 폴더 @p folder 의 도메인 폴더에 도메인 팩 하나를 씁니다. */
        static bool writePack( const AbsolutePath& folder, string_view fileName, string_view domain, const vector<pair<string, string>>& listEntry )
        {
            return PackTestUtil::writeTextPack( folder.join( PackFolderLayout::findDomainFolder( domain ) ).join( fileName ), domain, listEntry );
        }

        /** @brief 서명 없는 입력입니다. 서명자는 옮길 수 없어 prvalue 로 돌려준다(C++17 복사 생략). */
        static PackPatchBuilder::BuildParams makeParams( const AbsolutePath& newPacks, const AbsolutePath& record, const AbsolutePath& output, string_view build )
        {
            return PackPatchBuilder::BuildParams{ {}, newPacks, record, string{ build }, output, PackTestUtil::makeDesc( "" ) };
        }

        static string read( const PackManager& packs, string_view path )
        {
            string text;
            if ( packs.readTextFile( path, text ) == false )
                text = string{ "<missing>" };
            return text;
        }
    };
    using Util = PackPatchBuilderTestUtil;
} // namespace

/** @brief [PackPatchBuilderTest] 차이는 런타임 팩 조회처럼 대소문자만 다른 경로를 한 경로로 본다. 한 목록에 대소문자만 다른 경로가 둘이면 같은 해시 항목 둘이 되므로 오류다 */
SW_TEST_CASE( PackPatchBuilderTest, DeltaFoldsPathCase )
{
    PackDelta delta;
    SW_REQUIRE_TRUE( PackDelta::tryCompute( {
                                                { "game/Data/A.xml", 1 }
    },
                                            { { "game/data/a.xml", 1 }, { "game/data/b.xml", 2 } }, delta ) );
    SW_EXPECT_TRUE( delta._listChangedPath == ( vector<string>{ "game/data/b.xml" } ) );
    SW_EXPECT_TRUE( delta._listRemovedPath.empty() );

    SW_EXPECT_LOG( "PackPatch.PackBuildRecordLists" );
    SW_EXPECT_FALSE( PackDelta::tryCompute( {
    },
                                            { { "game/data/A.xml", 1 }, { "game/data/a.xml", 2 } }, delta ) );
}

/** @brief [PackPatchBuilderTest] 빌드 번호는 파일 이름에 들어간다 — 경로 글자를 받지 않는다 */
SW_TEST_CASE( PackPatchBuilderTest, BuildNameIsFileNameSafe )
{
    SW_EXPECT_TRUE( PackPatchBuilder::isValidBuildName( "1.2.3-rc_1" ) );
    SW_EXPECT_FALSE( PackPatchBuilder::isValidBuildName( "" ) );
    SW_EXPECT_FALSE( PackPatchBuilder::isValidBuildName( "../up" ) );
    SW_EXPECT_FALSE( PackPatchBuilder::isValidBuildName( "a b" ) );
    SW_EXPECT_FALSE( PackPatchBuilder::isValidBuildName( "a\\b" ) );
    SW_EXPECT_EQUAL( string( "patch_7.pack" ), PackPatchBuilderTestAccess::makePatchPackFileName( "7" ) );
    SW_EXPECT_EQUAL( string( "patch_7.packpatch" ), PackPatchBuilderTestAccess::makeManifestFileName( "7" ) );
}

/** @brief [PackPatchBuilderTest] 내용 목록은 전체 가상 경로 사전순이고 내용 해시를 담는다 */
SW_TEST_CASE( PackPatchBuilderTest, CollectsFullPathsInOrder )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "Base" );
    SW_REQUIRE_TRUE( Util::writePack( folder, "game.pack", "game", {
                                                                       {"z.txt", "zz"},
                                                                       {"a.txt", "aa"}
    } ) );
    SW_REQUIRE_TRUE( Util::writePack( folder, "engine.pack", "engine", {
                                                                           { "b.txt", "bb" }
    } ) );

    vector<PackContentEntry> listEntry;
    SW_REQUIRE_TRUE( PackPatchBuilderTestAccess::collectBuildEntries( folder, listEntry ) );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( listEntry.size() ) );
    SW_EXPECT_EQUAL( string( "engine/b.txt" ), listEntry[0]._path );
    SW_EXPECT_EQUAL( string( "game/a.txt" ), listEntry[1]._path );
    SW_EXPECT_EQUAL( string( "game/z.txt" ), listEntry[2]._path );
    const string text = "bb";
    SW_EXPECT_EQUAL( Hash::compute( text.data(), text.size() ), listEntry[0]._contentHash );
}

/** @brief [PackPatchBuilderTest] DLC 팩(AppID > 0)의 파일은 빌드 내용에 들지 않고, 뒤따르는 본편 팩은 그대로 센다 — 패치 팩에 담기면 사지 않은 플레이어에게도 붙는다 */
SW_TEST_CASE( PackPatchBuilderTest, DLCPacksStayOutOfTheBuild )
{
    const AbsolutePath folder    = test::TestRunner::makeScratchPath( "WithDLC" );
    const AbsolutePath dlcFolder = folder.join( PackFolderLayout::findDomainFolder( "dlc/winter" ) );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( dlcFolder ).has_value() );
    PackWriterDesc desc = PackTestUtil::makeDesc( "dlc/winter" );
    desc._dlcAppID      = 4242;
    SW_REQUIRE_TRUE( PackTestUtil::writePack( dlcFolder.join( "dlc_winter.pack" ), desc, {
                                                                                             { "a.txt", vector<uint8>{ 'd' } }
    } ) );
    SW_REQUIRE_TRUE( Util::writePack( folder, "game.pack", "game", {
                                                                       { "a.txt", "1" }
    } ) );
    vector<PackContentEntry> listEntry;
    SW_REQUIRE_TRUE( PackPatchBuilderTestAccess::collectBuildEntries( folder, listEntry ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( listEntry.size() ) );
    SW_EXPECT_EQUAL( string( "game/a.txt" ), listEntry[0]._path );
}

/** @brief [PackPatchBuilderTest] AppID 가 빠진 DLC 팩이 있는 폴더로는 만들지 않는다 — 본편 팩으로 세면 유료 파일이 패치에 담긴다 */
SW_TEST_CASE( PackPatchBuilderTest, DLCPackWithoutAnAppIDStopsTheBuild )
{
    SW_EXPECT_LOG( "PackReader.DLCAppIDMismatch" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    SW_EXPECT_LOG( "PackPatchBuilder.PackCouldNotOpened" );
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "WithUnmarkedDLC" );
    SW_REQUIRE_TRUE( Util::writePack( folder, "dlc_winter.pack", "dlc/winter", {
                                                                                   { "a.txt", "d" }
    } ) );
    vector<PackContentEntry> listEntry;
    SW_EXPECT_FALSE( PackPatchBuilderTestAccess::collectBuildEntries( folder, listEntry ) );
}

/** @brief [PackPatchBuilderTest] 같은 전체 경로가 두 팩에 있으면 어느 쪽이 배포되는지 정할 수 없어 오류다 */
SW_TEST_CASE( PackPatchBuilderTest, SamePathInTwoPacksIsRejected )
{
    SW_EXPECT_LOG( "PackPatchBuilder.PathMoreOnePack" );
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "Dup" );
    SW_REQUIRE_TRUE( Util::writePack( folder, "one.pack", "game", {
                                                                      { "a.txt", "1" }
    } ) );
    SW_REQUIRE_TRUE( Util::writePack( folder, "two.pack", "game", {
                                                                      { "a.txt", "2" }
    } ) );
    vector<PackContentEntry> listEntry;
    SW_EXPECT_FALSE( PackPatchBuilderTestAccess::collectBuildEntries( folder, listEntry ) );
}

/** @brief [PackPatchBuilderTest] 없는 폴더 · 패치 목록이 있는 폴더(이미 패치된 설치본)에서는 만들지 않는다 */
SW_TEST_CASE( PackPatchBuilderTest, RefusesFoldersThatAreNotABaseBuild )
{
    SW_EXPECT_LOG( "PackPatchBuilder.PackFolderDoesNot" );
    SW_EXPECT_LOG( "PackPatchBuilder.PackFolderHoldsPatch" );
    vector<PackContentEntry> listEntry;
    SW_EXPECT_FALSE( PackPatchBuilderTestAccess::collectBuildEntries( test::TestRunner::makeScratchPath( "NoSuchFolder" ), listEntry ) );

    const AbsolutePath folder = test::TestRunner::makeScratchPath( "Patched" );
    SW_REQUIRE_TRUE( Util::writePack( folder, "game.pack", "game", {
                                                                       { "a.txt", "1" }
    } ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( PackPatchBuilderTestAccess::makeManifestFileName( "2" ) ), "x" ).has_value() );
    SW_EXPECT_FALSE( PackPatchBuilderTestAccess::collectBuildEntries( folder, listEntry ) );
}

/** @brief [PackPatchBuilderTest] 두 빌드의 차이가 패치가 되고, 기본 팩에 얹으면 새 빌드의 내용이 보인다 */
SW_TEST_CASE( PackPatchBuilderTest, PatchTurnsTheOldBuildIntoTheNewOne )
{
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "Chain" );
    const AbsolutePath oldFolder  = root.join( "old" );
    const AbsolutePath newFolder  = root.join( "new" );
    const AbsolutePath output     = root.join( "out" );
    const AbsolutePath recordPath = root.join( "1.packbuild" );
    SW_REQUIRE_TRUE( Util::writePack( oldFolder, "game.pack", "game", {
                                                                          {"keep.txt", "same"},
                                                                          {"edit.txt",  "old"},
                                                                          {"gone.txt",  "bye"}
    } ) );
    SW_REQUIRE_TRUE( Util::writePack( newFolder, "game.pack", "game", {
                                                                          {"keep.txt", "same"},
                                                                          {"edit.txt",  "new"},
                                                                          {"made.txt",   "hi"}
    } ) );
    SW_REQUIRE_TRUE( PackPatchBuilder::writeBuildRecord( oldFolder, "1", recordPath ) );

    SW_REQUIRE_TRUE( PackPatchBuilder::makePatch( Util::makeParams( newFolder, recordPath, output, "2" ) ) );

    vector<uint8> manifestBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( output.join( PackPatchBuilderTestAccess::makeManifestFileName( "2" ) ), manifestBytes ).has_value() );
    PackPatchManifest manifest;
    SW_REQUIRE_TRUE( manifest.readFromBytes( manifestBytes.data(), manifestBytes.size(), "manifest" ) );
    SW_EXPECT_EQUAL( string( "1" ), manifest._fromBuild );
    SW_EXPECT_EQUAL( string( "2" ), manifest._toBuild );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( manifest._listRemovedPath.size() ) );
    SW_EXPECT_EQUAL( string( "game/gone.txt" ), manifest._listRemovedPath[0] );
    SW_EXPECT_TRUE( manifest._signatureHex.empty() ); // 서명 제공자가 없으면 서명하지 않는다

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, oldFolder.join( "game" ).join( "game.pack" ), 1 ) );
    SW_REQUIRE_TRUE( packs.mountPatchPack( output.join( manifest._packFileName ), 100, manifest._listRemovedPath ) );
    SW_EXPECT_EQUAL( string( "same" ), Util::read( packs, "game/keep.txt" ) );
    SW_EXPECT_EQUAL( string( "new" ), Util::read( packs, "game/edit.txt" ) );
    SW_EXPECT_EQUAL( string( "hi" ), Util::read( packs, "game/made.txt" ) );
    SW_EXPECT_FALSE( packs.hasFile( "game/gone.txt" ) );

    // 함께 쓴 새 내용 목록은 다음 패치의 이전 기록이다
    vector<uint8> recordBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( output.join( "2.packbuild" ), recordBytes ).has_value() );
    PackBuildRecord record;
    SW_REQUIRE_TRUE( record.readFromBytes( recordBytes.data(), recordBytes.size(), "record" ) );
    SW_EXPECT_EQUAL( string( "2" ), record._build );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( record._listEntry.size() ) );
}

/** @brief [PackPatchBuilderTest] 패치 팩을 쓴 뒤 목록을 쓰지 못하면 팩을 지운다 — 목록 없는 patch_ 팩이 출력 폴더에 남지 않는다 */
SW_TEST_CASE( PackPatchBuilderTest, FailedListWriteRemovesThePatchPack )
{
    SW_EXPECT_LOG( "File.WriteFailed" );
    SW_EXPECT_LOG( "PackPatchBuilder.PatchFilesCouldNot" );
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "ListBlocked" );
    const AbsolutePath oldFolder  = root.join( "old" );
    const AbsolutePath newFolder  = root.join( "new" );
    const AbsolutePath output     = root.join( "out" );
    const AbsolutePath recordPath = root.join( "1.packbuild" );
    SW_REQUIRE_TRUE( Util::writePack( oldFolder, "game.pack", "game", {
                                                                          { "a.txt", "old" }
    } ) );
    SW_REQUIRE_TRUE( Util::writePack( newFolder, "game.pack", "game", {
                                                                          { "a.txt", "new" }
    } ) );
    SW_REQUIRE_TRUE( PackPatchBuilder::writeBuildRecord( oldFolder, "1", recordPath ) );
    // 목록 자리에 폴더를 두어 목록 쓰기만 실패하게 한다(팩 쓰기는 끝난 뒤다).
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( output.join( PackPatchBuilderTestAccess::makeManifestFileName( "2" ) ).join( "child" ) ).has_value() );

    SW_EXPECT_FALSE( PackPatchBuilder::makePatch( Util::makeParams( newFolder, recordPath, output, "2" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( output.join( PackPatchBuilderTestAccess::makePatchPackFileName( "2" ) ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( output.join( "2.packbuild" ) ) );
}

/** @brief [PackPatchBuilderTest] 내용이 같으면 패치를 만들지 않는다 — 빈 패치는 배포할 이유가 없다 */
SW_TEST_CASE( PackPatchBuilderTest, SameContentIsRejected )
{
    SW_EXPECT_LOG( "PackPatchBuilder.BuildsSameContentNothing" );
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "Same" );
    const AbsolutePath folder     = root.join( "packs" );
    const AbsolutePath recordPath = root.join( "1.packbuild" );
    SW_REQUIRE_TRUE( Util::writePack( folder, "game.pack", "game", {
                                                                       { "a.txt", "1" }
    } ) );
    SW_REQUIRE_TRUE( PackPatchBuilder::writeBuildRecord( folder, "1", recordPath ) );
    SW_EXPECT_FALSE( PackPatchBuilder::makePatch( Util::makeParams( folder, recordPath, root.join( "out" ), "2" ) ) );
}

/** @brief [PackPatchBuilderTest] 입력이 어긋나면 만들지 않는다: 같은 빌드 번호, 쓸 수 없는 이름, 없는 기록, 패치를 쓰지 않는 빌드 */
SW_TEST_CASE( PackPatchBuilderTest, BadInputIsRejected )
{
    SW_EXPECT_LOG( "PackPatchBuilder.NewBuildSamePrevious" );
    SW_EXPECT_LOG( "PackPatchBuilder.BuildNameNotUsable" );
    SW_EXPECT_LOG( "PackPatchBuilder.PreviousBuildRecordCould" );
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "PackPatchBuilder.PreviousBuildRecordSays" );
    SW_EXPECT_LOG( "PackPatchBuilder.MakingPatchNeedsNew" );
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "Bad" );
    const AbsolutePath folder     = root.join( "packs" );
    const AbsolutePath output     = root.join( "out" );
    const AbsolutePath recordPath = root.join( "1.packbuild" );
    const AbsolutePath noPatching = root.join( "none.packbuild" );
    SW_REQUIRE_TRUE( Util::writePack( folder, "game.pack", "game", {
                                                                       { "a.txt", "1" }
    } ) );
    SW_REQUIRE_TRUE( PackPatchBuilder::writeBuildRecord( folder, "1", recordPath ) );
    SW_REQUIRE_TRUE( PackPatchBuilder::writeNoPatchingRecord( noPatching ) );

    SW_EXPECT_FALSE( PackPatchBuilder::makePatch( Util::makeParams( folder, recordPath, output, "1" ) ) );
    SW_EXPECT_FALSE( PackPatchBuilder::makePatch( Util::makeParams( folder, recordPath, output, "../2" ) ) );
    SW_EXPECT_FALSE( PackPatchBuilder::makePatch( Util::makeParams( folder, root.join( "absent.packbuild" ), output, "2" ) ) );
    SW_EXPECT_FALSE( PackPatchBuilder::makePatch( Util::makeParams( folder, noPatching, output, "2" ) ) );
    SW_EXPECT_FALSE( PackPatchBuilder::makePatch( Util::makeParams( {}, recordPath, output, "2" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( output ) ); // 실패한 입력은 아무것도 쓰지 않는다
}

SW_TEST_FILE_END()
