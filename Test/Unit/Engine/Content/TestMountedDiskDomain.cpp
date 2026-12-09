// 붙인 디스크 도메인(`AssetPaths::mountDiskDomain`) — 쓰기 자리의 디스크 표기, 경로 캐시의 낡은 답, 에셋 입구의 OS 경로 거절, 떼기(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/ContentSource.h"
#include "Engine/Content/CookJob.h"
#include "Engine/Content/Pack/PackManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Content/ScopedScratchDomain.h"

using namespace sw;
using sw::test::ScopedScratchDomain;

namespace
{
    /** @brief 콘텐츠 정책을 바꿨다가 소멸자에서 되돌리는 가드입니다(정책은 프로세스 전역 팩 매니저의 값이다). */
    struct ScopedContentSource
    {

        PackManager&  _packs;
        ContentSource _previous;
        explicit ScopedContentSource( PackManager& packs )
            : _packs{ packs }
            , _previous{ packs.getContentSource() }
        {
        }
        ~ScopedContentSource() { _packs.setContentSource( _previous ); }
        ScopedContentSource( const ScopedContentSource& )            = delete;
        ScopedContentSource& operator=( const ScopedContentSource& ) = delete;
    };

    optional<DiskPath> findLoose( string_view id )
    {
        return engine::getSubsystem<AssetPaths>().findLooseFile( id );
    }
} // namespace

/**
 * @brief [MountedDiskDomainTest] 붙인 디스크 도메인에 id 로 쓰는 경로는 이미 있는 폴더의 디스크 표기를 쓰고, 없는 폴더부터는 id 의 표기를 쓴다
 * @details 소문자 id 를 그대로 이으면 대소문자를 구분하는 파일 시스템(Linux)에서 `Saved/Automation` 옆에 `saved/automation` 이 새로 생긴다. Windows 는 소문자로 이어도 같은 폴더다.
 */
SW_TEST_CASE( MountedDiskDomainTest, WritePathKeepsTheDiskSpellingOfExistingFolders )
{
    const ScopedScratchDomain                domain;
    const AssetPaths&                        paths     = engine::getSubsystem<AssetPaths>();
    const AbsolutePath                       directory = domain.getFolder();
    StringBuilder<constant::buffer::kMax512> automationFolder;
    automationFolder.appendFormat( "%#/Saved/Automation", directory.str() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( FileUtil::toDiskPath( automationFolder.view() ) ).has_value() );
    StringBuilder<constant::buffer::kMax512> diskFileBuilder;
    diskFileBuilder.appendFormat( "%#/Saved/Automation/Out.txt", directory.str() );
    const AbsolutePath diskFile = FileUtil::toDiskPath( diskFileBuilder.view() );
    const string       diskID   = ScopedScratchDomain::toID( diskFile ).str();
    SW_REQUIRE_TRUE( diskID.empty() == false );

    // 소문자 id: 있는 폴더 둘은 디스크 표기이고 아직 없는 파일 이름은 id 의 표기다.
    const string             lowerID   = PathText::normalizePath( diskID ).str();
    const optional<DiskPath> writePath = paths.toDiskPath( lowerID );
    SW_REQUIRE_TRUE( writePath.has_value() );
    // 기대 경로는 대소문자를 구분하는 표기로 적는다 — isSameDiskPath 는 Linux 에서 정확히 같아야, Windows 에서는 같은 파일이면 참이다.
    StringBuilder<constant::buffer::kMax512> expectedWritePath;
    expectedWritePath.appendFormat( "%#/Saved/Automation/out.txt", directory.str() );
    SW_EXPECT_TRUE( PathText::isSameDiskPath( expectedWritePath.view(), writePath->str() ) );

    // 없는 폴더부터는 id 의 표기를 쓴다 — 에셋 id 는 소문자로 접히므로(`normalizeAssetID`) 새 성분은 소문자다. Windows 는 대소문자를 가리지 않아 같은 폴더다.
    const optional<DiskPath> freshPath = paths.toDiskPath( ScopedScratchDomain::makeID( "Saved/Fresh/Deep/New.txt" ).str() );
    SW_REQUIRE_TRUE( freshPath.has_value() );
    StringBuilder<constant::buffer::kMax512> expectedFreshPath;
    expectedFreshPath.appendFormat( "%#/Saved/fresh/deep/new.txt", directory.str() );
    SW_EXPECT_TRUE( PathText::isSameDiskPath( expectedFreshPath.view(), freshPath->str() ) );

    // 쓴 뒤에는 같은 id 를 대소문자만 다르게 물어도 같은 파일이다(둘째 쓰기가 옆 폴더를 만들지 않는다).
    SW_REQUIRE_TRUE( FileUtil::writeFile( FileUtil::toDiskPath( writePath->str() ), "first" ).has_value() );
    const optional<DiskPath> again = paths.toDiskPath( diskID );
    SW_REQUIRE_TRUE( again.has_value() );
    SW_EXPECT_TRUE( PathText::isSameDiskPath( writePath->str(), again->str() ) );
}

/**
 * @brief [MountedDiskDomainTest] 경로 캐시는 이 프로세스가 만들거나 지운 파일 · 폴더를 낡은 답으로 돌려주지 않는다
 * @details "없음" 은 파일이 생기면(`FileUtil::getCreationEpoch`), "있음" 은 파일이 지워지면(`getRemovalEpoch`) 버린다. 폴더도 같다.
 */
SW_TEST_CASE( MountedDiskDomainTest, PathCacheDropsAnswersWhenThisProcessCreatesOrRemovesFiles )
{
    const ScopedScratchDomain domain;
    const AbsolutePath        filePath   = domain.makeDiskPath( "Late.txt" );
    const AbsolutePath        folderPath = domain.makeDiskPath( "LateFolder" );
    const string              fileID     = ScopedScratchDomain::makeID( "late.txt" ).str();
    const string              folderID   = ScopedScratchDomain::makeID( "latefolder" ).str();

    SW_EXPECT_FALSE( findLoose( fileID ).has_value() ); // "없음" 을 기억한다
    SW_EXPECT_FALSE( findLoose( folderID ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, "late" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folderPath ).has_value() );
    SW_EXPECT_TRUE( findLoose( fileID ).has_value() );
    SW_EXPECT_TRUE( findLoose( folderID ).has_value() );

    SW_REQUIRE_TRUE( FileUtil::removeFile( filePath ).has_value() ); // "있음" 을 기억한 칸이 낡는다
    SW_REQUIRE_TRUE( FileUtil::removeFolder( folderPath ).has_value() );
    SW_EXPECT_FALSE( findLoose( fileID ).has_value() );
    SW_EXPECT_FALSE( findLoose( folderID ).has_value() );
}

/**
 * @brief [MountedDiskDomainTest] 에셋 입구는 OS 경로를 콘텐츠 정책과 무관하게 거절하고, 디스크 파일은 디스크 입구 · 붙인 디스크 도메인으로 읽는다
 * @details 예전에는 OS 절대 경로를 디스크에서 바로 읽고 팩 전용 모드만 루트 안 경로를 거절해, 잘못 넣은 호출이 Dev 를 지나 배포 테스트에서야
 *          드러났다. 이제 두 정책 모두 거절하고, 루트 밖 파일은 `readTextFile` 이나 `mountDiskDomain` 의 id 로 읽는다.
 */
SW_TEST_CASE( MountedDiskDomainTest, AssetEntryRefusesOSPathsInEveryContentSource )
{
    const ScopedScratchDomain domain;
    PackManager*              pPacks = engine::findSubsystem<PackManager>(); // 테스트 호스트는 에셋 매니저가 팩 매니저를 건다
    SW_REQUIRE_NOT_NULL( pPacks );
    const ScopedContentSource contentSource{ *pPacks };
    AssetPaths&               paths = engine::getSubsystem<AssetPaths>();

    const AbsolutePath insideRoot  = paths.getRootFolderPath().join( "game/playground/testbed/maps/editortest.scene.xml" );
    const AbsolutePath outsideRoot = domain.makeDiskPath( "outside.txt" );
    SW_REQUIRE_TRUE( FileUtil::exists( insideRoot ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( outsideRoot, "OUTSIDE" ).has_value() );
    const AssetID outsideID = ScopedScratchDomain::makeID( "outside.txt" );

    SW_EXPECT_LOG( "AssetIO.OSPathRejected" );
    string content;
    for ( const ContentSource source : { ContentSource::Cooked, ContentSource::Source } )
    {
        contentSource._packs.setContentSource( source );
        SW_EXPECT_FALSE( AssetIO::readTextAsset( AssetID{ insideRoot.str() }, content ) );
        SW_EXPECT_FALSE( AssetIO::readTextAsset( AssetID{ outsideRoot.str() }, content ) );
        SW_EXPECT_FALSE( AssetIO::hasAsset( AssetID{ outsideRoot.str() } ) );
        // 붙인 디스크 도메인은 쿠킹본 정책에서도 디스크에서 읽는다.
        content.clear();
        SW_EXPECT_TRUE( AssetIO::readTextAsset( outsideID, content ) );
        SW_EXPECT_EQUAL( string( "OUTSIDE" ), content );
        SW_EXPECT_TRUE( AssetIO::hasAsset( outsideID ) );
    }
    content.clear();
    SW_EXPECT_TRUE( AssetIO::readTextFile( outsideRoot, content ) );
    SW_EXPECT_EQUAL( string( "OUTSIDE" ), content );

    // 콘텐츠 루트 안 폴더는 붙일 수 없다 — 팩 전용 규칙을 지나 낱개 에셋을 읽는 길이 된다.
    SW_EXPECT_LOG( "AssetPaths.MountInsideContentRoot" );
    SW_EXPECT_FALSE( paths.mountDiskDomain( "insideroot", paths.getRootFolderPath().join( "game" ) ) );
}

/**
 * @brief [MountedDiskDomainTest] 원본 · 파생 뿌리(`raw` · `imported`)는 붙인 도메인이어도 낱개 파일 정책을 따른다. 팩만 읽는 정책에서는 디스크의 산출물을 읽지 않는다
 * @details 디스크만 보는 도메인으로 치면 소스 트리에서 띄운 배포본(shipping-check)이 팩에 든 펼친 한 벌 대신 `Derived/Imported` 의 `_base` 가 남은
 *          머티리얼 · 스켈레톤 변형을 읽어 `DataInheritance.NotFlattened` 로 진다. 음성 대조: 파생 뿌리를 디스크 전용으로 두면 쿠킹본 정책의 읽기가 참이 된다.
 */
SW_TEST_CASE( MountedDiskDomainTest, ContentSiblingRootsFollowTheLooseFilePolicy )
{
    PackManager* pPacks = engine::findSubsystem<PackManager>();
    SW_REQUIRE_NOT_NULL( pPacks );
    const ScopedContentSource contentSource{ *pPacks };
    AssetPaths&               paths = engine::getSubsystem<AssetPaths>();
    vector<string>            listDomain;
    paths.collectMountedDiskDomains( listDomain );
    bool bDerivedMounted = false;
    for ( const string& domain : listDomain )
    {
        bDerivedMounted = bDerivedMounted || string_view( domain ) == AssetPaths::kImportedDomain;
    }
    SW_REQUIRE_TRUE( bDerivedMounted ); // 소스 트리의 테스트 호스트는 파생 뿌리를 붙인다(`AssetPaths::initialize`)

    const AssetID      probeID{ "imported/unittest_loosepolicy/probe.txt" };
    const AbsolutePath probeDisk = AssetPaths::joinContentPath( paths.getRootFolderPath(), probeID.view() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( probeDisk.getParent() ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( probeDisk, "DERIVED" ).has_value() );
    SW_EXPECT_FALSE( paths.isMountedDiskDomainID( probeID.view() ) );
    SW_EXPECT_FALSE( paths.isMountedDiskDomainID( "raw/common/models/probe.gltf" ) );

    string content;
    contentSource._packs.setContentSource( ContentSource::Source );
    SW_EXPECT_TRUE( AssetIO::readTextAsset( probeID, content ) );
    SW_EXPECT_EQUAL( string( "DERIVED" ), content );
    contentSource._packs.setContentSource( ContentSource::Cooked );
    SW_EXPECT_FALSE( AssetIO::readTextAsset( probeID, content ) );
    SW_EXPECT_FALSE( AssetIO::hasAsset( probeID ) );

    SW_EXPECT_TRUE( FileUtil::removeFile( probeDisk ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( probeDisk.getParent() ).has_value() );
}

/**
 * @brief [MountedDiskDomainTest] 뗀 도메인의 id 는 더 풀리지 않고, 같은 이름을 다른 폴더에 다시 붙일 수 있다 — 붙지 않은 이름을 떼면 오류다
 * @details 떼기가 없으면 케이스마다 다른 폴더를 같은 이름으로 붙일 수 없어(겹침 거절) 테스트가 프로세스 폴더 하나를 떼지 않고 나눠 썼다.
 */
SW_TEST_CASE( MountedDiskDomainTest, UnmountedDomainNoLongerResolves )
{
    AssetPaths&        paths  = engine::getSubsystem<AssetPaths>();
    const AbsolutePath first  = sw::test::makeScratchPath( "first" );
    const AbsolutePath second = sw::test::makeScratchPath( "second" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( first ).has_value() && FileUtil::ensureFolderExists( second ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( first.join( "a.txt" ), "A" ).has_value() );

    SW_REQUIRE_TRUE( paths.mountDiskDomain( "unmounttest", first ) );
    SW_EXPECT_TRUE( findLoose( "unmounttest/a.txt" ).has_value() );
    SW_EXPECT_LOG( "AssetPaths.MountConflict" );
    SW_EXPECT_FALSE( paths.mountDiskDomain( "unmounttest", second ) );

    SW_REQUIRE_TRUE( paths.unmountDiskDomain( "unmounttest" ) );
    SW_EXPECT_FALSE( paths.isMountedDiskDomainID( "unmounttest/a.txt" ) );
    SW_EXPECT_FALSE( findLoose( "unmounttest/a.txt" ).has_value() );

    SW_REQUIRE_TRUE( paths.mountDiskDomain( "unmounttest", second ) );
    SW_EXPECT_TRUE( paths.unmountDiskDomain( "unmounttest" ) );

    SW_EXPECT_LOG( "AssetPaths.DomainNotMounted" );
    SW_EXPECT_FALSE( paths.unmountDiskDomain( "unmounttest" ) );
}

/**
 * @brief [MountedDiskDomainTest] 쿠킹 세션은 쿠킹 폴더를 콘텐츠 루트 위에 읽기 전용으로 덮는다. 같은 id 는 쿠킹 폴더의 파일이 이기고, 쓰는 자리는 원본이며, 세션을 닫으면 원본으로 돌아간다
 * @details 덮는 층이 없으면 쿠킹본이 적은 산출물 id(`<씬>.cooked.heightfield`)를 쿠킹 프로세스가 콘텐츠 루트에서만 찾아, 검증 짓기가 그 파일을 읽지 못한다.
 */
SW_TEST_CASE( MountedDiskDomainTest, CookSessionOverlaysTheCookedFolder )
{
    AssetPaths&        paths      = engine::getSubsystem<AssetPaths>();
    const AbsolutePath cooked     = sw::test::makeScratchPath( "cookedoverlay" );
    const string       sourceID   = "game/playground/testbed/maps/editortest.scene.xml";
    const string       cookedID   = "game/playground/testbed/maps/editortest.scene.overlaytest.bin";
    const AbsolutePath sourceDisk = paths.getRootFolderPath().join( sourceID );
    SW_REQUIRE_TRUE( FileUtil::exists( sourceDisk ) );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( cooked.join( "game/playground/testbed/maps" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( cooked.join( sourceID ), "COOKED" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( cooked.join( cookedID ), "ONLY COOKED" ).has_value() );
    SW_EXPECT_FALSE( findLoose( cookedID ).has_value() ); // 세션 밖에서는 "없음" 을 기억한다

    {
        const CookSession session{ paths, cooked };
        SW_REQUIRE_TRUE( session.isOpen() );
        const optional<DiskPath> cookedHit = findLoose( sourceID );
        SW_REQUIRE_TRUE( cookedHit.has_value() );
        SW_EXPECT_TRUE( PathText::isSameDiskPath( cooked.join( sourceID ).str(), cookedHit->str() ) );
        SW_EXPECT_TRUE( findLoose( cookedID ).has_value() );
        // 덮는 층은 읽기 전용이다. 쓰는 자리는 원본이다.
        const optional<DiskPath> writePath = paths.toDiskPath( sourceID );
        SW_REQUIRE_TRUE( writePath.has_value() );
        SW_EXPECT_TRUE( PathText::isSameDiskPath( sourceDisk.str(), writePath->str() ) );
        // 폴더 id 는 덮지 않는다(쿠킹 폴더에도 같은 폴더가 있다).
        const optional<DiskPath> folder = findLoose( "game/playground/testbed/maps" );
        SW_REQUIRE_TRUE( folder.has_value() );
        SW_EXPECT_TRUE( PathText::isPathUnderRoot( paths.getRootFolderPath().str(), folder->str(), RootInclusion::IncludeRoot ) );
        // 열린 세션이 다른 폴더를 덮을 수는 없다.
        SW_EXPECT_LOG( "AssetPaths.CookedFolderConflict" );
        const CookSession other{ paths, sw::test::makeScratchPath( "othercooked" ) };
        SW_EXPECT_FALSE( other.isOpen() );
    }

    const optional<DiskPath> restored = findLoose( sourceID );
    SW_REQUIRE_TRUE( restored.has_value() );
    SW_EXPECT_TRUE( PathText::isSameDiskPath( sourceDisk.str(), restored->str() ) );
    SW_EXPECT_FALSE( findLoose( cookedID ).has_value() );

    // 콘텐츠 루트 안의 쿠킹 폴더는 덮지 않는다.
    SW_EXPECT_LOG( "AssetPaths.CookedFolderInsideContentRoot" );
    const CookSession inside{ paths, paths.getRootFolderPath().join( "game" ) };
    SW_EXPECT_FALSE( inside.isOpen() );
}

/**
 * @brief [MountedDiskDomainTest] 도메인 이름만인 id 는 붙인 폴더 자신으로 풀린다 — 콘텐츠 트리의 도메인(`engine` · `game/<팩>`)이 뿌리를 가리키는 것과 같다
 * @details 도메인 전체를 훑는 읽기(머티리얼 태그 색인의 소스 갈래)가 도메인 뿌리를 `collectLooseFolders` 로 푼다. 음성 대조: 붙인 도메인을 `<도메인>/…` 꼴로만 받으면
 *          폴더 목록이 비어 첫 단언이 지고, 쓰기 자리(`toDiskPath`)는 상대 키로 보아 `AssetPaths.WriteRelativeKeyMissing` 오류를 남긴다(MaterialTagIndexTest.SourceIndexWalksTheWholeDomain 이 그렇게 졌다).
 */
SW_TEST_CASE( MountedDiskDomainTest, BareDomainIDResolvesToTheMountedFolder )
{
    const ScopedScratchDomain domain;
    vector<DiskPath>          listFolder;
    engine::getSubsystem<AssetPaths>().collectLooseFolders( ScopedScratchDomain::kDomain, listFolder );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listFolder.size() );
    SW_EXPECT_TRUE( listFolder[0].str() == domain.getFolder().str() );
    const optional<DiskPath> writePath = engine::getSubsystem<AssetPaths>().toDiskPath( ScopedScratchDomain::kDomain );
    SW_REQUIRE_TRUE( writePath.has_value() );
    SW_EXPECT_TRUE( writePath->str() == domain.getFolder().str() );
}
