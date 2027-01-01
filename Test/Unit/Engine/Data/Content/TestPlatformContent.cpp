// PlatformContentTest — 플랫폼 전용 파일(`Content/<도메인 폴더>/platform/<플랫폼>/…`)이 같은 에셋 id 의 기본 파일을 그 플랫폼에서만 덮는지: 쿠킹 목록 · 내용 경로 · 개발 실행의 느슨한 읽기(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedPlatformFiles.h"

SW_TEST_FILE_BEGIN( TestPlatformContent )

using namespace sw;

/** @brief [PlatformContentTest] 전용 파일은 기본 파일과 같은 id 로 그 플랫폼에서만 나온다. 배포 · 개발 전용 · DLC 도메인이 같은 규칙이고, 콘텐츠 훑기에는 들지 않는다 */
SW_TEST_CASE( PlatformContentTest, FileCoversTheSameAssetIDOnItsPlatformOnly )
{
    struct Place
    {
        const utf8* _pDomain;
        const utf8* _pAssetID;
        const utf8* _pBase;     ///< 콘텐츠 뿌리 기준
        const utf8* _pPlatform; ///< 콘텐츠 뿌리 기준
    };
    const Place arrPlace[]{
        {    "engine",     "engine/textures/a.dds",              "engine/resource/textures/a.dds",              "engine/platform/android/resource/textures/a.dds"},
        {"dev/engine", "dev/engine/textures/a.dds",                   "engine/dev/textures/a.dds",                   "engine/platform/android/dev/textures/a.dds"},
        {      "game",       "game/textures/a.dds",            "game/hub/resource/textures/a.dds",            "game/hub/platform/android/resource/textures/a.dds"},
        {"dlc/winter", "dlc/winter/textures/a.dds", "game/hub/dlc/winter/resource/textures/a.dds", "game/hub/dlc/winter/platform/android/resource/textures/a.dds"},
    };
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Content" );
    for ( const Place& place : arrPlace )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( place._pBase ), "base" ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( place._pPlatform ), "platform" ).has_value() );
    }
    for ( const Place& place : arrPlace )
    {
        vector<AssetPaths::PlatformFile> listFile;
        SW_REQUIRE_TRUE( AssetPaths::collectPlatformFiles( root, "android", place._pDomain, listFile ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listFile.size() );
        SW_EXPECT_EQUAL( string( place._pAssetID ), listFile[0]._assetID );
        SW_EXPECT_TRUE_MSG( listFile[0]._path.isSamePath( root.join( place._pPlatform ) ), place._pAssetID );
        SW_EXPECT_TRUE_MSG( AssetPaths::findPlatformContentPath( root, "android", place._pAssetID ).isSamePath( root.join( place._pPlatform ) ), place._pAssetID );

        SW_REQUIRE_TRUE( AssetPaths::collectPlatformFiles( root, "windows", place._pDomain, listFile ) );
        SW_EXPECT_TRUE( listFile.empty() );
        SW_EXPECT_TRUE_MSG( AssetPaths::findPlatformContentPath( root, "windows", place._pAssetID ).isSamePath( root.join( place._pBase ) ), place._pAssetID );
        SW_EXPECT_TRUE( AssetPaths::toContentAssetID( root, root.join( place._pPlatform ).str() ).empty() );
    }
    vector<AbsolutePath> listContentFile;
    SW_REQUIRE_TRUE( AssetPaths::collectContentFiles( root, ".dds", listContentFile ) );
    SW_EXPECT_EQUAL( SW_COUNT_OF( arrPlace ), listContentFile.size() );
}

/** @brief [PlatformContentTest] 같은 도메인에 기본 파일이 없는 전용 파일은 쿠킹 오류이고 내용 경로로도 고르지 않는다. 다른 도메인의 같은 상대 경로는 기본 파일이 아니다 */
SW_TEST_CASE( PlatformContentTest, FileWithoutABaseIsAnError )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/hub/resource/a.txt" ), "base" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/hub/dlc/winter/platform/android/resource/a.txt" ), "platform" ).has_value() );

    SW_EXPECT_LOG( "AssetPaths.PlatformFileWithoutBase" );
    vector<AssetPaths::PlatformFile> listFile;
    SW_EXPECT_FALSE( AssetPaths::collectPlatformFiles( root, "android", "dlc/winter", listFile ) );
    SW_EXPECT_TRUE( AssetPaths::findPlatformContentPath( root, "android", "dlc/winter/a.txt" ).isSamePath( AssetPaths::joinContentPath( root, "dlc/winter/a.txt" ) ) );
    SW_EXPECT_TRUE( AssetPaths::collectPlatformFiles( root, "windows", "dlc/winter", listFile ) );
}

/** @brief [PlatformContentTest] 개발 실행의 느슨한 읽기는 이 플랫폼의 전용 파일을 읽고, 쓰는 자리는 기본 파일이다. 대상 플랫폼이 다르면 기본 파일을 읽는다 */
SW_TEST_CASE( PlatformContentTest, LooseReadUsesTheFileOfTheTargetPlatform )
{
    using Files = test::ScopedPlatformFiles;
    const Files files;
    AssetPaths& paths = files.getPaths();

    for ( const utf8* const pID : { Files::kAssetID, Files::kRelative } ) // 도메인 없는 키도 같다
    {
        string text;
        SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ pID }, text ) );
        SW_EXPECT_EQUAL( string( "platform" ), text );
    }
    const optional<DiskPath> found = paths.findLooseFile( Files::kAssetID );
    SW_REQUIRE_TRUE( found.has_value() );
    SW_EXPECT_TRUE( found->isSamePath( files.getPlatformPath() ) );
    SW_EXPECT_EQUAL( string( Files::kAssetID ), paths.toAssetID( *found ) );
    const optional<DiskPath> writePath = paths.toDiskPath( Files::kAssetID );
    SW_REQUIRE_TRUE( writePath.has_value() );
    SW_EXPECT_TRUE( writePath->isSamePath( files.getBasePath() ) );
    SW_EXPECT_FALSE( paths.findLooseFile( Files::kNoBaseID ).has_value() );

    paths.setTargetPlatform( "otherplatform" ); // 표에 없는 이름이라 어느 빌드의 플랫폼과도 겹치지 않는다. 픽스처가 되돌린다
    const optional<DiskPath> other = paths.findLooseFile( Files::kAssetID );
    SW_REQUIRE_TRUE( other.has_value() );
    SW_EXPECT_TRUE( other->isSamePath( files.getBasePath() ) );
    SW_EXPECT_TRUE( paths.toAssetID( *found ).empty() );
}

SW_TEST_FILE_END()
