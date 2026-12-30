// PackSceneChunkPlanTest — 씬 단위 청크 나누기(언리얼 청크 pak · 유니티 Addressables 자리): 결정성, 씬이 쓰는 에셋이 기동 필수나 그 씬의 청크에 반드시 있는지(빠지면 쿠킹 오류),
// 나누기가 씬 청크를 따르는지, 청크 목록(도메인 기본 팩의 항목) 읽고 쓰기.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Serialization/ByteReader.h"

#include "Dev/Engine/System/Config/Pack/PackConfig.h"
#include "Dev/Tools/Cook/PackCooker.h"
#include "Dev/Tools/Cook/PackSceneChunkPlan.h"

#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackReader.h"
#include "Engine/Data/Content/Pack/PackStreamWriter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPackSceneChunkPlan )

using namespace sw;

namespace
{
    /** @struct PackSceneChunkPlanTestAccess @brief `PackSceneChunkPlan` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackSceneChunkPlanTestAccess
    {
        static constexpr const utf8* kMakeSceneChunkName = "makeSceneChunkName";

        static string makeSceneChunkName( string_view sceneID ) { return test::ReflectedMethod<string( string_view )>::callStatic<PackSceneChunkPlan>( kMakeSceneChunkName, sceneID ); }
    };

    struct PackSceneChunkPlanTestUtil
    {
        static constexpr const utf8* kSceneA = "game/maps/hub/alpha.scene.xml";
        static constexpr const utf8* kSceneB = "game/maps/hub/beta.scene.xml";

        /** @brief 두 씬 — 각자만 쓰는 에셋, 둘 다 쓰는 에셋, 기동 필수(엔진 셰이더)를 함께 쓴다. */
        static vector<PackSceneChunkPlan::Dependency> makeScenes()
        {
            vector<PackSceneChunkPlan::Dependency> listScene( 2 );
            listScene[0]._sceneID       = kSceneA;
            listScene[0]._uniqueReached = { kSceneA, "dev/engine/textures/alpha.dds", "common/meshes/rock.mesh", "engine/shaders/pbr.hlsl" };
            listScene[1]._sceneID       = kSceneB;
            listScene[1]._uniqueReached = { kSceneB, "dev/engine/textures/beta.dds", "common/meshes/rock.mesh", "engine/shaders/pbr.hlsl" };
            return listScene;
        }

        static unordered_set<string> makeStartup() { return { "engine/shaders/pbr.hlsl", "game/definitions/hub/hub.gamesettings.xml" }; }

        /** @brief 계획에서 에셋의 청크입니다(계획 밖이면 `-`). */
        static string findChunk( const PackSceneChunkPlan& plan, const string& assetID )
        {
            const auto itChunk = plan._mapAssetChunk.find( assetID );
            return itChunk != plan._mapAssetChunk.end() ? itChunk->second : string( "-" );
        }

        /** @brief 두 계획이 같은 에셋을 같은 청크에 두면 true 입니다. */
        static bool isSamePlan( const PackSceneChunkPlan& left, const PackSceneChunkPlan& right )
        {
            if ( left._mapAssetChunk.size() != right._mapAssetChunk.size() )
                return false;
            for ( const auto& [assetID, chunk] : left._mapAssetChunk )
            {
                if ( findChunk( right, assetID ) != chunk )
                    return false;
            }
            return true;
        }

        /** @brief 팩 하나를 든 청크 @p name 을 청크 목록 바이트대로 씁니다. 쓰는 쪽(`makeBytes`)이 만들 수 없는 목록(같은 청크 둘)을 짓는다. */
        static void writeChunk( ByteWriter& writer, string_view name, string_view packName )
        {
            const PackDigest digest;
            writer.writeString( name );
            writer.writeUint32( 1 );
            writer.writeString( packName );
            writer.writeUint64( 1 );
            writer.writeBytes( digest._arrByte, kPackDigestSize );
            writer.writeBytes( digest._arrByte, kPackDigestSize );
        }
    };
} // namespace

/**
 * @brief [PackSceneChunkPlanTest] 한 씬만 쓰는 것은 그 씬의 청크, 둘 이상이 쓰는 것은 공유 청크, 기동 필수는 계획 밖이다 — 씬 순서가 달라도 같은 계획이다
 */
SW_TEST_CASE( PackSceneChunkPlanTest, PlanIsDeterministicAndSeparatesSharedAssets )
{
    using Util                                             = PackSceneChunkPlanTestUtil;
    const vector<PackSceneChunkPlan::Dependency> listScene = Util::makeScenes();
    const expected<PackSceneChunkPlan>           plan      = PackSceneChunkPlan::plan( Util::makeStartup(), listScene );
    SW_REQUIRE_TRUE( plan.has_value() );
    const vector<PackSceneChunkPlan::Dependency> listReversed( listScene.rbegin(), listScene.rend() );
    const expected<PackSceneChunkPlan>           reversedPlan = PackSceneChunkPlan::plan( Util::makeStartup(), listReversed );
    SW_REQUIRE_TRUE( reversedPlan.has_value() );
    SW_EXPECT_TRUE( Util::isSamePlan( *plan, *reversedPlan ) );

    const string chunkA = PackSceneChunkPlanTestAccess::makeSceneChunkName( Util::kSceneA );
    SW_EXPECT_EQUAL( string( "scene_hub_alpha" ), chunkA );
    SW_EXPECT_EQUAL( chunkA, Util::findChunk( *plan, "dev/engine/textures/alpha.dds" ) );
    SW_EXPECT_EQUAL( chunkA, Util::findChunk( *plan, Util::kSceneA ) );
    SW_EXPECT_EQUAL( string( PackSceneChunkPlan::kSharedChunk ), Util::findChunk( *plan, "common/meshes/rock.mesh" ) );
    SW_EXPECT_EQUAL( string( "-" ), Util::findChunk( *plan, "engine/shaders/pbr.hlsl" ) ); // 기동 필수

    // 파일 이름에 쓸 수 없는 글자를 `_` 로 바꾸면 같은 이름이 되는 두 씬 — 섞이지 않게 쿠킹을 멈춘다.
    vector<PackSceneChunkPlan::Dependency> listClash( 2 );
    listClash[0]._sceneID = "game/maps/hub/a-b.scene.xml";
    listClash[1]._sceneID = "game/maps/hub/a_b.scene.xml";
    SW_EXPECT_FALSE( PackSceneChunkPlan::plan( Util::makeStartup(), listClash ).has_value() );
}

/**
 * @brief [PackSceneChunkPlanTest] 계획 뒤에 더한 씬(DLC)은 이미 놓인 에셋의 자리를 바꾸지 않고 남은 에셋만 제 청크 · 공유 청크에 놓는다 — DLC 를 더해도 내보낸 본편 청크의 경계가 그대로다
 * @details 더한 씬이 본편 청크의 에셋을 쓰면 그 씬의 목록이 그 청크를 함께 적는다. 음성 대조: 더하기가 이미 놓인 에셋을 다시 세면 본편 씬 하나만 쓰던 `alpha.dds` 가 DLC 씬 청크로 옮겨져 본편 자리 단언이 진다.
 */
SW_TEST_CASE( PackSceneChunkPlanTest, AppendedScenesDoNotMovePlacedAssets )
{
    using Util                                  = PackSceneChunkPlanTestUtil;
    const expected<PackSceneChunkPlan> basePlan = PackSceneChunkPlan::plan( Util::makeStartup(), Util::makeScenes() );
    SW_REQUIRE_TRUE( basePlan.has_value() );

    const string                           caveScene = "dlc/winter/maps/ice/cave.scene.xml";
    const string                           lakeScene = "dlc/winter/maps/ice/lake.scene.xml";
    vector<PackSceneChunkPlan::Dependency> listDLCScene( 2 );
    listDLCScene[0]._sceneID       = caveScene;
    listDLCScene[0]._uniqueReached = { caveScene, "dlc/winter/textures/ice.dds", "dlc/winter/meshes/snow.mesh", "dev/engine/textures/alpha.dds", "engine/shaders/pbr.hlsl" };
    listDLCScene[1]._sceneID       = lakeScene;
    listDLCScene[1]._uniqueReached = { lakeScene, "dlc/winter/textures/water.dds", "dlc/winter/meshes/snow.mesh" };
    PackSceneChunkPlan plan        = *basePlan;
    SW_REQUIRE_TRUE( plan.append( Util::makeStartup(), listDLCScene ).has_value() );

    for ( const auto& [assetID, chunk] : basePlan->_mapAssetChunk )
    {
        SW_EXPECT_EQUAL( chunk, Util::findChunk( plan, assetID ) );
    }
    SW_EXPECT_EQUAL( PackSceneChunkPlanTestAccess::makeSceneChunkName( caveScene ), Util::findChunk( plan, "dlc/winter/textures/ice.dds" ) );
    SW_EXPECT_EQUAL( PackSceneChunkPlanTestAccess::makeSceneChunkName( lakeScene ), Util::findChunk( plan, "dlc/winter/textures/water.dds" ) );
    SW_EXPECT_EQUAL( string( PackSceneChunkPlan::kSharedChunk ), Util::findChunk( plan, "dlc/winter/meshes/snow.mesh" ) );
    SW_EXPECT_EQUAL( string( "-" ), Util::findChunk( plan, "engine/shaders/pbr.hlsl" ) ); // 기동 필수는 계획 밖이다
    SW_EXPECT_TRUE( PackSceneChunkPlanTestAccess::makeSceneChunkName( caveScene ) != PackSceneChunkPlanTestAccess::makeSceneChunkName( Util::kSceneA ) );

    // 동굴 씬은 제 청크 · DLC 공유 청크와, 본편 씬 청크(`alpha.dds` 가 놓인 곳)를 함께 마운트한다.
    const vector<PackSceneEntry> listEntry = PackSceneChunkPlan::makeSceneChunks( listDLCScene, plan._mapAssetChunk );
    SW_REQUIRE_TRUE( listEntry.size() == 2 );
    SW_EXPECT_EQUAL( caveScene, listEntry[0]._sceneID );
    SW_EXPECT_TRUE( VectorUtil::contains( listEntry[0]._listChunk, PackSceneChunkPlanTestAccess::makeSceneChunkName( Util::kSceneA ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listEntry[0]._listChunk, PackSceneChunkPlanTestAccess::makeSceneChunkName( caveScene ) ) );
    SW_EXPECT_FALSE( VectorUtil::contains( listEntry[1]._listChunk, PackSceneChunkPlanTestAccess::makeSceneChunkName( Util::kSceneA ) ) );
}

/**
 * @brief [PackSceneChunkPlanTest] 씬이 쓰는 에셋이 기동 필수도 그 씬의 청크도 아닌 곳에 있거나 팩에 없으면 빠진 것으로 알린다 — 계획대로 놓였으면 빠진 것이 없다
 */
SW_TEST_CASE( PackSceneChunkPlanTest, UncoveredAssetsAreReported )
{
    using Util                                             = PackSceneChunkPlanTestUtil;
    const vector<PackSceneChunkPlan::Dependency> listScene = Util::makeScenes();
    const expected<PackSceneChunkPlan>           plan      = PackSceneChunkPlan::plan( Util::makeStartup(), listScene );
    SW_REQUIRE_TRUE( plan.has_value() );

    // 놓인 청크 — 계획의 것, 기동 필수는 기본 청크(빈 글).
    unordered_map<string, string> mapPlaced = plan->_mapAssetChunk;
    for ( const string& assetID : Util::makeStartup() )
    {
        mapPlaced.emplace( assetID, string{} );
    }
    const vector<PackSceneEntry> listSceneChunk = PackSceneChunkPlan::makeSceneChunks( listScene, mapPlaced );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSceneChunk.size() );
    SW_EXPECT_EQUAL( string( Util::kSceneA ), listSceneChunk[0]._sceneID );
    SW_EXPECT_TRUE( listSceneChunk[0]._listChunk == ( vector<string>{ "scene_hub_alpha", "shared" } ) );
    SW_EXPECT_TRUE( PackSceneChunkPlan::findUncovered( listScene, mapPlaced, listSceneChunk ).empty() );

    // 알파만 쓰는 텍스처가 베타의 청크에 놓였다(잘못 놓음) · 공유 메시가 팩에서 빠졌다.
    unordered_map<string, string> mapWrong    = mapPlaced;
    mapWrong["dev/engine/textures/alpha.dds"] = "scene_hub_beta";
    mapWrong.erase( "common/meshes/rock.mesh" );
    const vector<PackSceneChunkPlan::ChunkIssue> listIssue = PackSceneChunkPlan::findUncovered( listScene, mapWrong, listSceneChunk );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listIssue.size() ); // 알파의 텍스처, 두 씬의 메시
    SW_EXPECT_EQUAL( string( Util::kSceneA ), listIssue[0]._sceneID );
    SW_EXPECT_EQUAL( string( "common/meshes/rock.mesh" ), listIssue[0]._assetID );
    SW_EXPECT_TRUE( listIssue[0]._chunk.empty() );
    SW_EXPECT_EQUAL( string( "dev/engine/textures/alpha.dds" ), listIssue[1]._assetID );
    SW_EXPECT_EQUAL( string( "scene_hub_beta" ), listIssue[1]._chunk );
}

/**
 * @brief [PackSceneChunkPlanTest] 나누기는 씬 청크를 따르고(패턴 청크가 먼저 이긴다) 입력 순서와 상관없이 같은 몫이다. 씬 청크가 패턴 청크 이름과 같으면 오류다
 */
SW_TEST_CASE( PackSceneChunkPlanTest, SplitFollowsSceneChunksDeterministically )
{
    PackSplitSettings split;
    split._maxPackBytes = uint64{ 1024 } * 1024;
    PackChunkRule& rule = split._listChunkRule.emplace_back();
    rule._name          = "music";
    rule._listPattern.push_back( "audio/music/**" );

    const vector<PackCooker::SplitEntry> listEntry{
        { "maps/alpha.scene.xml", 100},
        { "maps/alpha.scene.bin", 100},
        {   "textures/alpha.dds", 100},
        {    "textures/rock.dds", 100},
        {"audio/music/alpha.ogg", 100},
        {"data/gamesettings.xml", 100}
    };
    const unordered_map<string, string> mapAssigned{
        { "maps/alpha.scene.xml", "scene_hub_alpha"},
        { "maps/alpha.scene.bin", "scene_hub_alpha"},
        {   "textures/alpha.dds", "scene_hub_alpha"},
        {    "textures/rock.dds",          "shared"},
        {"audio/music/alpha.ogg", "scene_hub_alpha"}
    };
    const expected<vector<PackCooker::Part>> listPart = PackCooker::splitIntoParts( listEntry, split, mapAssigned );
    SW_REQUIRE_TRUE( listPart.has_value() );
    const vector<PackCooker::SplitEntry>     listReversed( listEntry.rbegin(), listEntry.rend() );
    const expected<vector<PackCooker::Part>> listReversedPart = PackCooker::splitIntoParts( listReversed, split, mapAssigned );
    SW_REQUIRE_TRUE( listReversedPart.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listPart->size() ); // 기본 · music · scene_hub_alpha · shared
    SW_REQUIRE_EQUAL( listPart->size(), listReversedPart->size() );
    for ( size_t index = 0; index < listPart->size(); ++index )
    {
        SW_EXPECT_TRUE( ( *listPart )[index]._chunk == ( *listReversedPart )[index]._chunk );
        SW_EXPECT_TRUE( ( *listPart )[index]._listPathHash == ( *listReversedPart )[index]._listPathHash );
    }
    SW_EXPECT_TRUE( ( *listPart )[0].contains( PackStreamWriter::makePathHash( "data/gamesettings.xml" ) ) );
    SW_EXPECT_TRUE( ( *listPart )[1]._chunk == "music" && ( *listPart )[1].contains( PackStreamWriter::makePathHash( "audio/music/alpha.ogg" ) ) ); // 패턴이 이긴다
    SW_EXPECT_TRUE( ( *listPart )[2]._chunk == "scene_hub_alpha" && ( *listPart )[2]._listPathHash.size() == 3 );
    SW_EXPECT_TRUE( ( *listPart )[3]._chunk == "shared" && ( *listPart )[3].contains( PackStreamWriter::makePathHash( "textures/rock.dds" ) ) );

    const unordered_map<string, string> mapClash{
        { "textures/alpha.dds", "music" }
    };
    SW_EXPECT_FALSE( PackCooker::splitIntoParts( listEntry, split, mapClash ).has_value() );
}

/**
 * @brief [PackSceneChunkPlanTest] 청크 목록은 쓴 그대로 읽히고, 목록에 든 팩만 미룬 팩이며, 씬이 마운트할 팩을 청크 순서로 준다. 폴더를 벗어나는 팩 이름은 읽기 오류,
 *        합친 목록에 없는 청크를 가리키는 씬은 열 때 오류, 같은 청크를 두 목록이 적으면 합치기 오류다
 */
SW_TEST_CASE( PackSceneChunkPlanTest, ManifestRoundTripsAndNamesScenePacks )
{
    PackDigest digest;
    digest._arrByte[0]                   = 0x12;
    digest._arrByte[kPackDigestSize - 1] = 0xCD;
    PackDigest indexDigest;
    indexDigest._arrByte[1] = 0x34;
    PackChunkManifest gameManifest;
    SW_REQUIRE_TRUE( gameManifest.addChunk( PackChunkManifest::Files{ "game.scene_hub_alpha", { { "game.scene_hub_alpha.0.pack", 4096, digest, indexDigest } } }, "test" ) );
    SW_REQUIRE_TRUE( gameManifest.addScene( PackSceneEntry{
                                                "game/maps/hub/alpha.scene.xml",
                                                { "common.shared", "game.scene_hub_alpha" }
    },
                                            "test" ) );
    PackChunkManifest commonManifest;
    SW_REQUIRE_TRUE( commonManifest.addChunk( PackChunkManifest::Files{ "common.shared", { { "common.shared.0.pack" } } }, "test" ) );

    vector<uint8> bytes;
    gameManifest.makeBytes( bytes );
    PackChunkManifest read;
    SW_REQUIRE_TRUE( read.readFromBytes( bytes.data(), bytes.size(), "game" ) );
    vector<uint8> rewritten;
    read.makeBytes( rewritten );
    SW_EXPECT_TRUE( rewritten == bytes );
    SW_REQUIRE_TRUE( read.getChunks().size() == 1 && read.getChunks().begin()->_listPack.size() == 1 );
    const PackChunkPackFile& readPack = read.getChunks().begin()->_listPack[0];
    SW_EXPECT_EQUAL( uint64{ 4096 }, readPack._sizeBytes );
    SW_EXPECT_TRUE( readPack._sha256 == digest );
    SW_EXPECT_TRUE( readPack._indexSHA256 == indexDigest );

    SW_EXPECT_LOG( "PackChunkManifest.UnknownChunk" ); // 공용 목록을 합치기 전에는 `common.shared` 를 모른다
    vector<PackChunkPackFile> listPack;
    SW_EXPECT_FALSE( read.appendScenePackFiles( "game/maps/hub/alpha.scene.xml", listPack ) );

    SW_REQUIRE_TRUE( read.merge( commonManifest, "common" ) );
    SW_EXPECT_TRUE( read.findPackFile( "COMMON.SHARED.0.PACK" ) != nullptr );
    SW_EXPECT_TRUE( read.findPackFile( "common.pack" ) == nullptr );
    listPack.clear();
    SW_EXPECT_TRUE( read.appendScenePackFiles( "Game/Maps/Hub/Alpha.scene.xml", listPack ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPack.size() );
    SW_EXPECT_EQUAL( string( "common.shared.0.pack" ), listPack[0]._fileName );
    SW_EXPECT_EQUAL( string( "game.scene_hub_alpha.0.pack" ), listPack[1]._fileName );
    listPack.clear();
    SW_EXPECT_TRUE( read.appendScenePackFiles( "dev/engine/maps/world/editor_test.scene.xml", listPack ) ); // 기동 필수 씬 — 목록에 없다
    SW_EXPECT_TRUE( listPack.empty() );

    SW_EXPECT_LOG( "PackChunkManifest.DuplicateChunk" );
    SW_EXPECT_FALSE( read.merge( commonManifest, "common again" ) );

    // 겹친 씬 하나로 합치기가 지면 새 청크도 들지 않는다(전부 아니면 없음).
    PackChunkManifest partialManifest;
    SW_REQUIRE_TRUE( partialManifest.addChunk( PackChunkManifest::Files{ "common.extra", { { "common.extra.0.pack" } } }, "test" ) );
    SW_REQUIRE_TRUE( partialManifest.addScene( PackSceneEntry{ "game/maps/hub/alpha.scene.xml", {} }, "test" ) );
    SW_EXPECT_LOG( "PackChunkManifest.DuplicateScene" );
    SW_EXPECT_FALSE( read.merge( partialManifest, "partial" ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, read.getChunks().size() );
    SW_EXPECT_TRUE( read.findPackFile( "common.extra.0.pack" ) == nullptr );

    // 쓰는 쪽은 팩 이름을 거르지 않는다 — 폴더를 벗어나는 이름은 읽는 쪽이 거절한다.
    PackChunkManifest escape;
    SW_REQUIRE_TRUE( escape.addChunk( PackChunkManifest::Files{ "x", { { "../escape.pack" } } }, "test" ) );
    escape.makeBytes( bytes );
    SW_EXPECT_LOG( "PackChunkManifest.PackName" );
    PackChunkManifest bad;
    SW_EXPECT_FALSE( bad.readFromBytes( bytes.data(), bytes.size(), "test" ) );
}

/**
 * @brief [PackSceneChunkPlanTest] 받은 청크 팩 바이트는 목록의 크기와 SHA-256 이 모두 맞아야 그 팩이다
 * @details 받아 오는 청크(웹)는 목록과 다른 바이트(잘린 받기 · 바뀐 청크)를 여기서 거절한다. 요약은 가짜 제공자로 센다 — 규칙(무엇을 견주는가)이 대상이다.
 */
SW_TEST_CASE( PackSceneChunkPlanTest, ChunkPackBytesMustMatchTheManifest )
{
    test::FakeNetSecurityProvider provider;
    provider._bHashOk           = SW_TRUE;
    const uint8       arrByte[] = { 1, 2, 3 };
    PackChunkPackFile pack{ "a.pack", sizeof( arrByte ), {} };
    SW_REQUIRE_TRUE( PackReader::tryComputeDigest( provider, arrByte, sizeof( arrByte ), pack._sha256 ) );
    SW_EXPECT_TRUE( pack.matchesBytes( provider, arrByte, sizeof( arrByte ), "test" ) );

    SW_EXPECT_LOG( "PackChunkManifest.PackSizeMismatch" );
    SW_EXPECT_FALSE( pack.matchesBytes( provider, arrByte, sizeof( arrByte ) - 1, "test" ) );
    SW_EXPECT_LOG( "PackChunkManifest.PackHashMismatch" );
    const uint8 arrChanged[] = { 1, 2, 4 };
    SW_EXPECT_FALSE( pack.matchesBytes( provider, arrChanged, sizeof( arrChanged ), "test" ) );
}

/**
 * @brief [PackSceneChunkPlanTest] 한 목록 파일 안에 같은 청크 · 같은 씬(대소문자만 다른 id 포함)이 둘이면 읽기 오류다. 넣는 순서와 상관없이 이름순으로 든다
 */
SW_TEST_CASE( PackSceneChunkPlanTest, ManifestRefusesDuplicatesInOneFile )
{
    using Util = PackSceneChunkPlanTestUtil;
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    PackChunkManifest::kFormat.write( bytes );
    writer.writeUint32( 2 );
    Util::writeChunk( writer, "x", "a.pack" );
    Util::writeChunk( writer, "x", "b.pack" );
    writer.writeUint32( 0 );
    PackChunkManifest read;
    SW_EXPECT_LOG( "PackChunkManifest.DuplicateChunk" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "test" ) );

    bytes.clear();
    PackChunkManifest::kFormat.write( bytes );
    writer.writeUint32( 0 );
    writer.writeUint32( 2 );
    for ( const string_view sceneID : { "game/a.scene.xml", "Game/A.scene.xml" } )
    {
        writer.writeString( sceneID );
        writer.writeUint32( 0 );
    }
    SW_EXPECT_LOG( "PackChunkManifest.DuplicateScene" );
    SW_EXPECT_FALSE( read.readFromBytes( bytes.data(), bytes.size(), "test" ) );

    PackChunkManifest manifest;
    SW_REQUIRE_TRUE( manifest.addChunk( PackChunkManifest::Files{ "b", { { "b.pack" } } }, "test" ) );
    SW_REQUIRE_TRUE( manifest.addChunk( PackChunkManifest::Files{ "a", { { "a.pack" } } }, "test" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, manifest.getChunks().size() );
    SW_EXPECT_EQUAL( string( "a" ), manifest.getChunks().begin()->_name );
}

/**
 * @brief [PackSceneChunkPlanTest] 청크 목록은 도메인마다 그 도메인의 기본 팩에 담는다 — 도메인 몫은 그 도메인의 청크와 씬만 고르고, 몫을 모두 합치면 원래 목록이다
 */
SW_TEST_CASE( PackSceneChunkPlanTest, DomainManifestsHoldOnlyTheirDomain )
{
    PackChunkManifest cook;
    SW_REQUIRE_TRUE( cook.addChunk( PackChunkManifest::Files{ "common.shared", { { "common.shared.0.pack" } } }, "test" ) );
    SW_REQUIRE_TRUE( cook.addChunk( PackChunkManifest::Files{ "game_a.scene_a_one", { { "game_a.scene_a_one.0.pack" } } }, "test" ) );
    SW_REQUIRE_TRUE( cook.addChunk( PackChunkManifest::Files{ "game_b.scene_b_two", { { "game_b.scene_b_two.0.pack" } } }, "test" ) );
    SW_REQUIRE_TRUE( cook.addScene( PackSceneEntry{
                                        "game/a/maps/one.scene.xml",
                                        { "common.shared", "game_a.scene_a_one" }
    },
                                    "test" ) );
    SW_REQUIRE_TRUE( cook.addScene( PackSceneEntry{ "game/b/maps/two.scene.xml", { "game_b.scene_b_two" } }, "test" ) );

    const PackChunkManifest gameA = PackCooker::makeDomainChunkManifest( cook, "game/a" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, gameA.getChunks().size() );
    SW_EXPECT_EQUAL( string( "game_a.scene_a_one" ), gameA.getChunks().begin()->_name );
    SW_REQUIRE_EQUAL( size_t{ 1 }, gameA.getScenes().size() );
    SW_EXPECT_EQUAL( string( "game/a/maps/one.scene.xml" ), gameA.getScenes().begin()->_sceneID );

    PackChunkManifest merged;
    for ( const string_view domain : { "engine", "common", "game/a", "game/b" } )
    {
        SW_REQUIRE_TRUE( merged.merge( PackCooker::makeDomainChunkManifest( cook, domain ), domain ) );
    }
    vector<uint8> bytes;
    cook.makeBytes( bytes );
    vector<uint8> mergedBytes;
    merged.makeBytes( mergedBytes );
    SW_EXPECT_TRUE( mergedBytes == bytes );
}

SW_TEST_FILE_END()
