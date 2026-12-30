#include "pch.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Data/Content/AssetSearchOrder.h"
#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/PackManagerTestAccess.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"
#include "Unit/Foundation/AsyncFile/MemoryContentFileSource.h"

SW_TEST_FILE_BEGIN( TestPackManager )

// 팩 가상 파일 시스템 — 도메인 팩은 도메인을 뗀 경로로, 패치 팩은 전체 경로로 담는다. 도메인이 붙은 키와 없는 키 모두에서 패치의 교체 · 지움이 보이고, dlc 팩도 찾는다.
// 도메인은 팩이 적은 마운트 도메인이다 — 파일 이름과 상관없다.

using namespace sw;

// 옮긴 관리자는 서명 신뢰 · 제공자 구독을 잃어 서명 없는 패치를 붙였다. 옮길 수 없어야 그 길이 없다.
static_assert( std::is_move_constructible_v<PackManager> == false && std::is_move_assignable_v<PackManager> == false, "PackManager carries the patch trust - it must not move" );

namespace
{
    struct PackManagerTestInternal
    {
        /** @brief @p packPath 에 항목들을 담은 팩을 씁니다. @p mountDomain 이 비면 패치 팩이다(항목이 전체 경로). */
        static bool writePack( const AbsolutePath& packPath, string_view mountDomain, const vector<pair<string, string>>& listEntry )
        {
            return PackTestUtil::writeTextPack( packPath, mountDomain, listEntry );
        }

        static string read( const PackManager& packs, string_view path )
        {
            string text;
            if ( packs.readTextFile( path, text ) == false )
                text = string{ "<missing>" };
            return text;
        }
    };
} // namespace

SW_TEST_CASE( PackManagerTest, PatchReplacesAndRemovesForDomainAndDomainlessKeys )
{
    using Internal           = PackManagerTestInternal;
    const AbsolutePath root  = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath base  = root.join( "engine.pack" );
    const AbsolutePath patch = root.join( "patch_1.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( base, "engine", {
                                                              {"textures/a.txt",  "old"},
                                                              {"textures/b.txt", "gone"},
                                                              {"textures/c.txt", "kept"}
    } ) );
    SW_REQUIRE_TRUE( Internal::writePack( patch, {
    },
                                          { { "engine/textures/a.txt", "new" } } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, base, 1 ) );
    SW_REQUIRE_TRUE( packs.mountPatchPack( patch, 100, { "engine/textures/b.txt" } ) );

    SW_EXPECT_EQUAL( string( "new" ), Internal::read( packs, "engine/textures/a.txt" ) );
    SW_EXPECT_EQUAL( string( "new" ), Internal::read( packs, "textures/a.txt" ) ); // 도메인 없는 키도 패치를 본다
    SW_EXPECT_FALSE( packs.hasFile( "engine/textures/b.txt" ) );
    SW_EXPECT_FALSE( packs.hasFile( "textures/b.txt" ) ); // 지움도 같다
    SW_EXPECT_EQUAL( string( "kept" ), Internal::read( packs, "textures/c.txt" ) );
}

SW_TEST_CASE( PackManagerTest, FindsDLCDomainPacks )
{
    using Internal          = PackManagerTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath dlc  = root.join( "seasonal.pack" ); // 이름은 도메인을 말하지 않는다
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    PackWriterDesc desc = PackTestUtil::makeDesc( "dlc/winter" );
    desc._dlcAppID      = 10;
    SW_REQUIRE_TRUE( PackTestUtil::writePack( dlc, desc, {
                                                             { "maps/snow.txt", vector<uint8>{ 's', 'n', 'o', 'w' } }
    } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    packs.setDLCEntitlementValidator( SW_DELEGATE_LAMBDA( DLCEntitlementDelegate, []( uint32 appID )
    { return appID == 10; } ) );
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, dlc, 1 ) );
    SW_EXPECT_EQUAL( string( "snow" ), Internal::read( packs, "dlc/winter/maps/snow.txt" ) );
}

/** @brief [PackManagerTest] 임포트 산출물은 원본과 같은 도메인 팩에 담기고, 소스 실행과 같은 id 로 읽히고 폴더로 나열된다 */
SW_TEST_CASE( PackManagerTest, ImportOutputsAreFoundInTheirDomainPack )
{
    using Internal          = PackManagerTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath game = root.join( "game_x.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( game, "game/x", {
                                                              { "maps/a.txt", "map" },
                                                              { "models/a.mesh", "mesh" }
    } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, game, 1 ) );
    SW_EXPECT_EQUAL( string( "map" ), Internal::read( packs, "game/x/maps/a.txt" ) );
    SW_EXPECT_EQUAL( string( "mesh" ), Internal::read( packs, "game/x/models/a.mesh" ) );
    vector<string> listEntry;
    packs.collectFolderEntries( "game/x/models", listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_EQUAL( string( "game/x/models/a.mesh" ), listEntry[0] );
}

SW_TEST_CASE( PackManagerTest, RejectsPackMountedAgainstItsDomain )
{
    // 도메인 팩을 패치로, 패치 팩을 도메인 팩으로 붙이면 항목 경로의 뜻이 어긋난다 — 붙이지 않는다.
    using Internal            = PackManagerTestInternal;
    const AbsolutePath root   = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath domain = root.join( "engine.pack" );
    const AbsolutePath patch  = root.join( "patch_1.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( domain, "engine", {
                                                                { "a.txt", "a" }
    } ) );
    SW_REQUIRE_TRUE( Internal::writePack( patch, {
    },
                                          { { "engine/a.txt", "b" } } ) );

    SW_EXPECT_LOG( "Pack.MountDomainMismatch" );
    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_EXPECT_FALSE( packs.mountPatchPack( domain, 100, {} ) );
    SW_EXPECT_FALSE( PackManagerTestAccess::mountPack( packs, patch, 1 ) );
}

// 팩은 콘텐츠 소스로만 읽는다 — 디스크에 없는 메모리 팩(웹이 내려받은 팩)도 같은 길로 훑고 마운트하고 읽는다.
SW_TEST_CASE( PackManagerTest, ScansAndReadsPacksThroughTheContentFileSource )
{
    using Internal              = PackManagerTestInternal;
    const AbsolutePath diskRoot = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath diskPack = diskRoot.join( "engine.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( diskRoot ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( diskPack, "engine", {
                                                                  { "data/a.txt", "from memory" }
    } ) );
    vector<uint8> packBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( diskPack, packBytes ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::removeFile( diskPack ).has_value() );

    test::MemoryContentFileSource memorySource;
    const AbsolutePath      fetchedFolder = test::TestRunner::makeScratchPath( "downloaded" ); // 메모리 원천의 자리 — 디스크에는 없다
    memorySource.addFile( fetchedFolder.join( "engine" ).join( "engine.pack" ), std::move( packBytes ) );
    PackManager    packs{ memorySource };
    PackManager::FolderScan folder;
    SW_EXPECT_TRUE( PackManager::FolderScan::readFolder( memorySource, fetchedFolder, folder ) && packs.mountPackFolder( folder ) );
    SW_EXPECT_TRUE( Internal::read( packs, "engine/data/a.txt" ) == "from memory" );
    // 신뢰 키처럼 설치본이 넣은 것만 받는 값은 팩 폴더 바로 아래 · 도메인 폴더 · `chunks/` 의 팩만 설치 팩으로 본다.
    SW_EXPECT_TRUE( packs.isInstalledPackPath( fetchedFolder.join( "engine" ).join( "engine.pack" ) ) );
    SW_EXPECT_TRUE( packs.isInstalledPackPath( fetchedFolder.join( "chunks" ).join( "game_x.a.0.pack" ) ) );
    SW_EXPECT_FALSE( packs.isInstalledPackPath( fetchedFolder.join( "mods" ).join( "mod.pack" ) ) );
    SW_EXPECT_FALSE( packs.isInstalledPackPath( diskRoot.join( "engine" ).join( "engine.pack" ) ) );
}

/**
 * @brief [PackManagerTest] 필수 도메인 둘 가운데 하나만 폴더에 있으면 마운트가 실패하고, 오류에 빠진 도메인이 실리고, 붙였던 팩도 내린다
 * @details 팩 하나만 붙어도 성공으로 보면 게임 팩 없이 엔진 팩만으로 기동한다.
 */
SW_TEST_CASE( PackManagerTest, MissingRequiredDomainFailsTheFolderMount )
{
    using Internal          = PackManagerTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Packs" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( root.join( "engine" ).join( "engine.pack" ), "engine", {
                                                                                                     { "data/a.txt", "a" }
    } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    PackManager::FolderScan     folder;
    SW_REQUIRE_TRUE( PackManager::FolderScan::readFolder( diskSource, root, folder ) );
    folder._listRequiredDomain = { "engine", "game/hub" };
    SW_EXPECT_LOG( "PackManager.RequiredPackDomainMissing" );
    const expected<void> result = packs.mountPackFolder( folder );
    SW_REQUIRE_FALSE( result.has_value() );
    SW_EXPECT_TRUE( result.error().detail() == "game/hub" );
    SW_EXPECT_EQUAL( size_t{ 0 }, PackManagerTestAccess::getMountedPackCount( packs ) );
    SW_EXPECT_TRUE( packs.getPacksFolder().empty() );
}

/**
 * @brief [PackManagerTest] 기본 우선순위는 팩 헤더 칸(쿠커가 검색 차례로 적는다 — `AssetSearchOrder`)이다 — 파일 이름 · 도메인 이름과 상관없고, 밝힌 우선순위가 칸을 이긴다. 패치 팩은 밝혀야 붙는다
 * @details 변이: 이름 판정(도메인을 검색 우선순위 토큰과 `_` · `/` 접두로 맞추기, `patch_<토큰>` 파일 이름 +500)으로 돌아가면 우선순위 단언과 패치 FALSE 단언이 진다.
 */
SW_TEST_CASE( PackManagerTest, DefaultPriorityComesFromThePackHeader )
{
    const AbsolutePath root     = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath extra    = root.join( "patch_engine.pack" ); // 이름은 패치처럼 보여도 도메인 팩이다
    const AbsolutePath patch    = root.join( "patch_game.pack" );
    PackWriterDesc     extraDesc = PackTestUtil::makeDesc( "engine_extra" );
    extraDesc._mountPriority     = 2500;
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( PackTestUtil::writePack( extra, extraDesc, { { "a.txt", vector<uint8>{ 'a' } } } ) );
    SW_REQUIRE_TRUE( PackTestUtil::writeTextPack( patch, {}, { { "game/hub/b.txt", "b" } } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, extra ) );
    SW_EXPECT_EQUAL( int32{ 2500 }, packs.getTopPriority() );
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, extra, 7 ) ); // 같은 팩을 밝힌 우선순위로 다시 붙이면 바꿔 끼운다
    SW_EXPECT_EQUAL( int32{ 7 }, packs.getTopPriority() );
    SW_EXPECT_LOG( "Pack.PatchNoPriority" );
    SW_EXPECT_FALSE( packs.mountPatchPack( patch, 0, {} ) );
}

/** @brief [PackManagerTest] 도메인 팩 쓰기는 마운트 우선순위가 없으면 지고, 패치 팩 쓰기는 우선순위가 있으면 진다 — 차례 없는 도메인 팩 · 차례를 스스로 정하는 패치 팩이 생기지 않는다 */
SW_TEST_CASE( PackManagerTest, PackWriterRequiresThePriorityOfItsType )
{
    const AbsolutePath root        = test::TestRunner::makeScratchPath( "Packs" );
    PackWriterDesc     domainDesc  = PackTestUtil::makeDesc( "dlc/winter" );
    domainDesc._mountPriority      = 0;
    PackWriterDesc     patchDesc   = PackTestUtil::makeDesc( "" );
    patchDesc._mountPriority       = 1;
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    PackStreamWriter domainWriter;
    SW_EXPECT_FALSE( domainWriter.open( root.join( "seasonal.pack" ), domainDesc ).has_value() );
    PackStreamWriter patchWriter;
    SW_EXPECT_FALSE( patchWriter.open( root.join( "fix.pack" ), patchDesc ).has_value() );
}

/** @brief [PackManagerTest] 팩 우선순위는 검색 목록의 차례다 — 앞이 크고, DLC 는 모두 `dlc` 칸이며, 목록 밖 도메인은 답이 없다. 비었거나 겹치거나 모르는 도메인을 적은 목록은 오류다 */
SW_TEST_CASE( PackManagerTest, SearchOrderGivesPackPriorities )
{
    const expected<AssetSearchOrder> order = AssetSearchOrder::make( { "dlc", "dev/dlc", "game", "common" } );
    SW_REQUIRE_TRUE( order.has_value() );
    SW_EXPECT_TRUE( order->findPriority( "dlc/winter" ) == optional<int32>{ AssetSearchOrder::kStep * 4 } );
    SW_EXPECT_TRUE( order->findPriority( "dev/dlc/winter" ) == optional<int32>{ AssetSearchOrder::kStep * 3 } );
    SW_EXPECT_TRUE( order->findPriority( "game" ) == optional<int32>{ AssetSearchOrder::kStep * 2 } );
    SW_EXPECT_TRUE( order->findPriority( "common" ) == optional<int32>{ AssetSearchOrder::kStep } );
    SW_EXPECT_FALSE( order->findPriority( "engine" ).has_value() );
    SW_EXPECT_FALSE( order->findPriority( "dev/game" ).has_value() );

    SW_EXPECT_FALSE( AssetSearchOrder::make( vector<string>{} ).has_value() );
    SW_EXPECT_FALSE( AssetSearchOrder::make( { "game", "common", "game" } ).has_value() );
    SW_EXPECT_FALSE( AssetSearchOrder::make( { "game", "gmae" } ).has_value() );
    SW_EXPECT_FALSE( AssetSearchOrder::make( { "dev" } ).has_value() );
}

// 도메인 팩이 하나도 없는 구성(소스 구성의 모드)에서도 패치 팩의 전체 경로 항목을 찾는다 — 예전에는 붙은 도메인 팩이 없는 도메인의 키를 도메인 없는 키로만 다뤄 놓쳤다.
SW_TEST_CASE( PackManagerTest, PatchPackAloneAnswersItsFullPaths )
{
    using Internal          = PackManagerTestInternal;
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath mod  = root.join( "mod.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( mod, {
    },
                                          { { "mods/lantern/data/lantern.xml", "lamp" }, { "game/definitions/hub/welcome.xml", "modded" } } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_EXPECT_FALSE( packs.hasPatchPacks() );
    SW_EXPECT_EQUAL( 0, packs.getTopPriority() );
    SW_REQUIRE_TRUE( packs.mountPatchPack( mod, 3000, {} ) );
    SW_EXPECT_TRUE( packs.hasPatchPacks() );
    SW_EXPECT_EQUAL( 3000, packs.getTopPriority() );
    SW_EXPECT_EQUAL( string( "lamp" ), Internal::read( packs, "mods/lantern/data/lantern.xml" ) );
    SW_EXPECT_EQUAL( string( "modded" ), Internal::read( packs, "game/definitions/hub/welcome.xml" ) );
    SW_EXPECT_TRUE( packs.hasPatchFile( "game/definitions/hub/welcome.xml" ) );
    SW_EXPECT_FALSE( packs.hasPatchFile( "definitions/hub/welcome.xml" ) ); // 패치 질의는 전체 경로만 본다
    vector<string> listEntry;
    packs.collectFolderEntries( "mods/lantern/data", listEntry );
    SW_EXPECT_EQUAL( size_t{ 1 }, listEntry.size() );

    SW_REQUIRE_TRUE( packs.unmountPack( mod ) );
    SW_EXPECT_FALSE( packs.hasPatchPacks() );
    SW_EXPECT_FALSE( packs.hasFile( "mods/lantern/data/lantern.xml" ) );
}

/**
 * @brief [PackManagerTest] DLC 팩(AppID > 0)은 소유권 검사기가 없으면 붙지 않고, 검사기가 소유를 답할 때만 붙는다
 * @details 예전에는 검사기가 없으면 확인을 건너뛰어 유료 DLC 팩이 누구에게나 붙었다.
 */
SW_TEST_CASE( PackManagerTest, DLCPackNeedsAnEntitlementValidator )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath dlc  = root.join( "paid.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    PackWriterDesc desc = PackTestUtil::makeDesc( "dlc/paid" );
    desc._dlcAppID      = 4242;
    SW_REQUIRE_TRUE( PackTestUtil::writePack( dlc, desc, {
                                                             { "maps/gold.txt", vector<uint8>{ 'g', 'o', 'l', 'd' } }
    } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    {
        SW_EXPECT_LOG( "PackManager.NoDLCValidator" );
        SW_EXPECT_FALSE( PackManagerTestAccess::mountPack( packs, dlc, 1 ) );
    }
    packs.setDLCEntitlementValidator( SW_DELEGATE_LAMBDA( DLCEntitlementDelegate, []( uint32 appID )
    { return appID != 4242; } ) );
    SW_EXPECT_FALSE( PackManagerTestAccess::mountPack( packs, dlc, 1 ) );
    packs.setDLCEntitlementValidator( SW_DELEGATE_LAMBDA( DLCEntitlementDelegate, []( uint32 appID )
    { return appID == 4242; } ) );
    SW_EXPECT_TRUE( PackManagerTestAccess::mountPack( packs, dlc, 1 ) );
    SW_EXPECT_EQUAL( string( "gold" ), PackManagerTestInternal::read( packs, "dlc/paid/maps/gold.txt" ) );
}

/**
 * @brief [PackManagerTest] 전용 서버는 설치된 DLC 팩을 모두 붙이고 클라이언트는 산 것만 붙인다. DLC 팩이 다른 도메인의 전체 경로로 실은 항목(본편 셰이더의 DLC 몫 변형)은 그 DLC 가 붙었을 때만 그 경로로 읽힌다
 * @details 음성 대조: 서버 판정이 소유 목록을 보면 서버의 마운트 단언이, 전체 경로 찾기가 그 도메인의 팩만 보면 변형 읽기 단언이 진다.
 */
SW_TEST_CASE( PackManagerTest, DedicatedServerMountsEveryInstalledDLC )
{
    const AbsolutePath root   = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath engine = root.join( "engine.pack" );
    const AbsolutePath dlc    = root.join( "paid.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( PackTestUtil::writePack( engine, PackTestUtil::makeDesc( "engine" ), {
                                                                                               { "shaders/bin/dx12/lit_ps.dxil", vector<uint8>{ 'b', 'a', 's', 'e' } }
    } ) );
    PackWriterDesc desc = PackTestUtil::makeDesc( "dlc/paid" );
    desc._dlcAppID      = 4242;
    SW_REQUIRE_TRUE( PackTestUtil::writePack( dlc, desc, {
                                                             { "maps/gold.txt", vector<uint8>{ 'g', 'o', 'l', 'd' } },
                                                             { "engine/shaders/bin/dx12/lit_ps_ice.dxil", vector<uint8>{ 'i', 'c', 'e' } }
    } ) );

    struct Param
    {
        BuildTarget    _hostTarget;
        vector<uint32> _listOwnedAppID;
        bool           _bMounted;
    };
    const DiskContentFileSource diskSource;
    for ( const Param& param : { Param{ BuildTarget::Client, {}, false }, Param{ BuildTarget::Client, { 4242 }, true }, Param{ BuildTarget::Server, {}, true } } )
    {
        PackManager packs{ diskSource };
        packs.setDLCEntitlementValidator( PackManager::makeStartupDLCValidator( param._hostTarget, param._listOwnedAppID ) );
        SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, engine, 1 ) );
        SW_EXPECT_EQUAL( param._bMounted, PackManagerTestAccess::mountPack( packs, dlc, 2 ) );
        SW_EXPECT_EQUAL( param._bMounted, packs.hasFile( "dlc/paid/maps/gold.txt" ) );
        SW_EXPECT_EQUAL( param._bMounted, packs.hasFile( "engine/shaders/bin/dx12/lit_ps_ice.dxil" ) );
        SW_EXPECT_EQUAL( string( "base" ), PackManagerTestInternal::read( packs, "engine/shaders/bin/dx12/lit_ps.dxil" ) );
        SW_EXPECT_EQUAL( string( param._bMounted ? "ice" : "<missing>" ), PackManagerTestInternal::read( packs, "engine/shaders/bin/dx12/lit_ps_ice.dxil" ) );
    }
}

/**
 * @brief [PackManagerTest] AppID 가 빠진 DLC 팩은 모두 소유했다고 답하는 검사기가 있어도 붙지 않는다. 그 DLC 의 개발 전용 팩은 AppID 없이 붙는다
 * @details 소유 확인은 AppID 로 DLC 를 가린다. 빠진 팩을 붙이면 사지 않은 플레이어도 유료 콘텐츠를 읽는다.
 */
SW_TEST_CASE( PackManagerTest, DLCPackWithoutAnAppIDIsNotMounted )
{
    using Internal                 = PackManagerTestInternal;
    const AbsolutePath root        = test::TestRunner::makeScratchPath( "Packs" );
    const AbsolutePath dlc         = root.join( "paid.pack" );
    const AbsolutePath development = root.join( "paid_dev.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( dlc, "dlc/paid", {
                                                               { "maps/gold.txt", "gold" }
    } ) );
    SW_REQUIRE_TRUE( Internal::writePack( development, "dev/dlc/paid", {
                                                                           { "maps/test.txt", "test" }
    } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    packs.setDLCEntitlementValidator( SW_DELEGATE_LAMBDA( DLCEntitlementDelegate, []( uint32 /*appID*/ )
    { return true; } ) );
    {
        SW_EXPECT_LOG( "PackReader.DLCAppIDMismatch" );
        SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
        SW_EXPECT_LOG( "PackManager.FailedOpenMountPack" );
        SW_EXPECT_FALSE( PackManagerTestAccess::mountPack( packs, dlc, 1 ) );
    }
    SW_EXPECT_FALSE( packs.hasFile( "dlc/paid/maps/gold.txt" ) );
    SW_EXPECT_TRUE( PackManagerTestAccess::mountPack( packs, development, 1 ) );
}

/**
 * @brief [PackManagerTest] 같은 도메인의 형제 팩(나눈 팩 · 청크)은 항목이 겹치면 붙지 않는다 — 어느 쪽이 이길지 조용히 정하지 않는다(뒤가 이기는 것은 패치뿐)
 * @details 겹치지 않는 형제는 함께 붙어 한 도메인으로 읽히고, 같은 파일을 다시 붙이는 것은 형제가 아니다.
 */
SW_TEST_CASE( PackManagerTest, SiblingPacksOverlapIsAnError )
{
    using Internal            = PackManagerTestInternal;
    const AbsolutePath root   = test::TestRunner::makeScratchPath( "SplitPacks" );
    const AbsolutePath first  = root.join( "game_split.pack" );
    const AbsolutePath second = root.join( "game_split.1.pack" );
    const AbsolutePath clash  = root.join( "game_split.2.pack" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( Internal::writePack( first, "game/split", {
                                                                   { "maps/a.txt", "a" }
    } ) );
    SW_REQUIRE_TRUE( Internal::writePack( second, "game/split", {
                                                                    { "maps/b.txt", "b" }
    } ) );
    SW_REQUIRE_TRUE( Internal::writePack( clash, "game/split", {
                                                                   { "maps/a.txt", "again" }
    } ) );

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, first, 1 ) );
    SW_REQUIRE_TRUE( PackManagerTestAccess::mountPack( packs, second, 1 ) );
    SW_EXPECT_EQUAL( string( "a" ), Internal::read( packs, "game/split/maps/a.txt" ) );
    SW_EXPECT_EQUAL( string( "b" ), Internal::read( packs, "game/split/maps/b.txt" ) );
    {
        SW_EXPECT_LOG( "PackManager.SiblingPacksOverlap" );
        SW_EXPECT_FALSE( PackManagerTestAccess::mountPack( packs, clash, 1 ) );
    }
    SW_EXPECT_TRUE( PackManagerTestAccess::mountPack( packs, first, 1 ) ); // 같은 파일을 다시 붙인다 — 앞 마운트를 바꿔 끼운다
    SW_EXPECT_EQUAL( size_t{ 2 }, PackManagerTestAccess::getMountedPackCount( packs ) );
}

/**
 * @brief [PackListBytesTest] 청크 목록 사례 파일(`PackChunkManifestCases.json`)마다 적힌 팩 이름을 내고, 깨진 바이트(다른 표 · 새 판 · 잘림 · 남은 바이트)는 거절한다
 * @details 맞는 사례는 쓰는 쪽(`makeBytes`)이 같은 바이트를 다시 낸다.
 */
SW_TEST_CASE( PackListBytesTest, ChunkManifestCasesReadAsWritten )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( document.loadFromFile( ProcessRoots::get()._project.join( "Test/Unit/Engine/Data/Content/Pack/PackChunkManifestCases.json" ) ) );
    const JSONValue listCase = document.getRoot().get( "_listCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue testCase = listCase.at( caseIndex );
        const string    name     = testCase.get( "_name" ).asString();
        const JSONValue hexParts = testCase.get( "_listHex" );
        string          hex;
        for ( size_t index = 0; index < hexParts.size(); ++index )
        {
            hex.append( hexParts.at( index ).asString() );
        }
        vector<uint8> bytes;
        SW_REQUIRE_TRUE_MSG( HexUtil::decodeBytes( hex, bytes ), name.c_str() );
        PackChunkManifest manifest;
        if ( testCase.get( "_bError" ).read<bool>() == true )
        {
            SW_EXPECT_LOG( "Format.HeadRefused" );
            SW_EXPECT_FALSE_MSG( manifest.readFromBytes( bytes.data(), bytes.size(), name ), name.c_str() );
            continue;
        }
        SW_REQUIRE_TRUE_MSG( manifest.readFromBytes( bytes.data(), bytes.size(), name ), name.c_str() );
        vector<string> listActual;
        for ( const PackChunkManifest::Files& files : manifest.getChunks() )
        {
            for ( const PackChunkPackFile& pack : files._listPack )
            {
                listActual.push_back( pack._fileName );
            }
        }
        vector<string>  listExpected;
        const JSONValue expectedPacks = testCase.get( "_listPack" );
        for ( size_t index = 0; index < expectedPacks.size(); ++index )
        {
            listExpected.push_back( expectedPacks.at( index ).asString() );
        }
        SW_EXPECT_TRUE_MSG( listActual == listExpected, name.c_str() );
        vector<uint8> rewritten;
        manifest.makeBytes( rewritten );
        SW_EXPECT_TRUE_MSG( rewritten == bytes, name.c_str() );
    }
}

/** @brief [PackListBytesTest] 패치 목록은 쓴 바이트 그대로 다시 읽힌다. 같은 빌드로 가는 목록 · 폴더를 벗어나는 팩 이름 · 한쪽만 있는 서명 · 잘린 바이트는 읽기 오류이고 앞 목록을 그대로 둔다 */
SW_TEST_CASE( PackListBytesTest, PatchManifestRoundTripsAndRefusesBadValues )
{
    PackPatchManifest manifest;
    manifest._fromBuild       = "1";
    manifest._toBuild         = "2";
    manifest._packFileName    = "patch_2.pack";
    manifest._listRemovedPath = { "game/gone.txt", "engine/old.txt" };
    vector<uint8> bytes;
    manifest.makeBytes( bytes );
    PackPatchManifest read;
    SW_REQUIRE_TRUE( read.readFromBytes( bytes.data(), bytes.size(), "patch" ) );
    SW_EXPECT_TRUE( read._listRemovedPath == manifest._listRemovedPath );
    vector<uint8> rewritten;
    read.makeBytes( rewritten );
    SW_EXPECT_TRUE( rewritten == bytes );

    PackPatchManifest bad = manifest;
    bad._toBuild          = "1";
    bad.makeBytes( bytes );
    SW_EXPECT_LOG( "PackPatch.PackPatchManifestGoes" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "patch" ) );
    SW_EXPECT_EQUAL( string( "2" ), read._toBuild );

    bad               = manifest;
    bad._packFileName = "../patch_2.pack";
    bad.makeBytes( bytes );
    SW_EXPECT_LOG( "PackPatch.PackPatchManifestNames" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "patch" ) );

    bad               = manifest;
    bad._signatureHex = "ab";
    bad.makeBytes( bytes );
    SW_EXPECT_LOG( "PackPatch.PackPatchManifestOnly" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "patch" ) );

    manifest.makeBytes( bytes );
    bytes.pop_back();
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "patch" ) );
}

/**
 * @brief [PackListBytesTest] 빌드 기록은 항목을 경로순으로 써서 다시 읽히고, `None` 은 패치 방식 바이트만 든다.
 *        모르는 패치 방식 · 빌드 번호 없는 `Chain` · 대소문자만 다른 같은 경로는 읽기 오류다
 */
SW_TEST_CASE( PackListBytesTest, BuildRecordRoundTripsAndRefusesBadValues )
{
    PackBuildRecord record;
    record._build     = "7";
    record._listEntry = { { "game/b.txt", 2 }, { "engine/a.txt", 1 } };
    vector<uint8> bytes;
    record.makeBytes( bytes );
    PackBuildRecord read;
    SW_REQUIRE_TRUE( read.readFromBytes( bytes.data(), bytes.size(), "record" ) );
    SW_EXPECT_EQUAL( string( "7" ), read._build );
    SW_REQUIRE_EQUAL( size_t{ 2 }, read._listEntry.size() );
    SW_EXPECT_EQUAL( string( "engine/a.txt" ), read._listEntry[0]._path );
    SW_EXPECT_EQUAL( uint64{ 1 }, read._listEntry[0]._contentHash );
    vector<uint8> rewritten;
    read.makeBytes( rewritten );
    SW_EXPECT_TRUE( rewritten == bytes );

    PackBuildRecord none;
    none._patching = PackPatchMode::None;
    none.makeBytes( bytes );
    SW_REQUIRE_TRUE( read.readFromBytes( bytes.data(), bytes.size(), "none" ) );
    SW_EXPECT_TRUE( read._patching == PackPatchMode::None && read._build.empty() && read._listEntry.empty() );

    bytes.back() = 7; // `None` 기록의 마지막 바이트가 패치 방식이다
    SW_EXPECT_LOG( "PackPatch.PackBuildRecordPatching" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "unknown" ) );

    PackBuildRecord noBuild;
    noBuild._listEntry = record._listEntry;
    noBuild.makeBytes( bytes );
    SW_EXPECT_LOG( "PackPatch.PackBuildRecordNoBuild" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "no build" ) );

    PackBuildRecord twice = record;
    twice._listEntry.push_back( { "Engine/A.txt", 3 } );
    twice.makeBytes( bytes );
    SW_EXPECT_LOG( "PackPatch.PackBuildRecordLists" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "twice" ) );
    SW_EXPECT_TRUE( read._patching == PackPatchMode::None );
}

SW_TEST_FILE_END()
