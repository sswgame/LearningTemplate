#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetScanCache.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAssetDatabase )

using namespace sw;

namespace
{
    struct AssetDatabaseTestUtil
    {
        static AssetIdentityRules makeRules()
        {
            AssetIdentityRules rules;
            rules._listSkipPattern    = { "*.md" };
            rules._listSharedOutput   = {
                {"animation",      ".animclip"},
                {"materials",      ".material"},
                {     "rigs", ".skeleton.xml"}
            };
            rules._listImportedFolder = {
                AssetImportedFolder{  "models", { ".glb", ".vrm" }, { ".mesh", ".material", ".skeleton.xml" },  true, false, ".material", "materials"},
                AssetImportedFolder{"textures",         { ".png" },                                { ".dds" }, false},
                AssetImportedFolder{   "voice", { ".wav", ".ogg" },                        { ".visemes.xml" }, false, true},
            };
            return rules;
        }

        /** @brief 글 에셋 @p assetID 와 그 GUID @p guid 를 든 곁 `.meta` 를 목록에 더합니다. */
        static void addAsset( vector<AssetIdentityFile>& listFile, const string& assetID, const AssetGUID& guid, string_view text = "<Prefab formatVersion=\"0\"/>\n" )
        {
            listFile.push_back( AssetIdentityFile{ assetID, string( text ) } );
            listFile.push_back( AssetIdentityFile{ AssetMeta::makePath( assetID ), AssetMeta::makeText( assetID, guid ) } );
        }

        /** @brief 내용 주소 글(`store:<@p hashDigit 64 자><tail>`)입니다. */
        static string makeStoredText( utf8 hashDigit, string_view tail )
        {
            StringBuilder<constant::buffer::kMax256> builder;
            builder.appendFormat( "store:%#%#", string( AssetSourceAddress::kContentHashLength, hashDigit ), tail );
            return string( builder.view() );
        }

        /** @brief 원본 자리 @p source 를 적은 서술 글입니다. */
        static string makeMetaText( string_view source, string_view children )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "<AssetMeta _guid=\"0123456789abcdef0011223344556677\" _source=\"%#\">%#</AssetMeta>", source, children );
            return string( builder.view() );
        }

        static bool hasIssue( const vector<AssetIdentityIssue>& listIssue, AssetIdentityIssueKind kind, string_view assetID )
        {
            for ( const AssetIdentityIssue& issue : listIssue )
            {
                if ( issue._kind == kind && issue._assetID == assetID )
                    return true;
            }
            return false;
        }
    };
} // namespace

/**
 * @brief [AssetDatabaseTest] 원본 도메인 줄은 콘텐츠 트리에 원본이 없어 뺄 것이 없고, 팩 포함 폴더는 원본 확장자 파일만 담는다(임포터 장부 · 손 파일은 뺀다)
 * @details 폴더 판정은 `makePackedOutputID` 와 같은 함수다. 음성 대조: 폴더 밖 · 이름이 비슷한 폴더(`voices/`)의 파일을 빼거나, 폴더 대소문자를 가리면 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, PackedSourceFolderKeepsOnlySourceFiles )
{
    const AssetImportedFolder models{ "models", { ".glb" }, { ".mesh" }, true };
    SW_EXPECT_FALSE( models.isExcludedFromPack( "models/rock.txt" ) );
    const AssetImportedFolder voice{ "voice", { ".wav", ".ogg" }, { ".visemes.xml" }, false, true };
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "voice/line.wav" ) );
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "x/Voice/LINE.OGG" ) ); // 대소문자 무시(`isImportSource` 와 같다)
    SW_EXPECT_TRUE( voice.isExcludedFromPack( "game/x/voice/import.stamp" ) );
    SW_EXPECT_TRUE( voice.isExcludedFromPack( "VOICE/sub/notes.txt" ) );
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "voice/line.visemes.xml" ) ); // 산출물은 원본 곁이라 함께 담긴다
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "data/notes.txt" ) );         // 폴더 밖
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "voices/notes.txt" ) );       // 구간 경계에서만 맞춘다
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "voice" ) );                  // 폴더 이름과 같은 파일은 그 폴더 안이 아니다
}

SW_TEST_CASE( AssetDatabaseTest, ClassifiesByRuleTable )
{
    const AssetIdentityRules rules = AssetDatabaseTestUtil::makeRules();
    SW_EXPECT_TRUE( rules.classify( "common/prefabs/bow.prefab.xml" ) == AssetIdentityKind::Source );
    SW_EXPECT_TRUE( rules.classify( "engine/materials/nature/grass.material" ) == AssetIdentityKind::Source );
    SW_EXPECT_TRUE( rules.classify( "common/audio/hit.ogg" ) == AssetIdentityKind::Source );
    SW_EXPECT_TRUE( rules.classify( "common/audio/hit.ogg.meta" ) == AssetIdentityKind::Sidecar );
    SW_EXPECT_TRUE( rules.classify( "common/credits.md" ) == AssetIdentityKind::Skipped );
    SW_EXPECT_TRUE( rules.classify( "common/models/bow.prefab.xml" ) == AssetIdentityKind::Source ); // 산출물도 `Source` 다 — 산출물인지는 곁 `.meta` 가 없는 것으로 안다
    SW_EXPECT_TRUE( rules.classify( "common/materials/00ff00ff00ff00ff.material" ) == AssetIdentityKind::Skipped ); // 여러 원본이 나눠 쓰는 산출물은 경로로 가리킨다
    SW_EXPECT_TRUE( rules.classify( "game/x/rigs/root_24bones_00ff00ff00ff00ff.skeleton.xml" ) == AssetIdentityKind::Skipped );
}

/**
 * @brief [AssetDatabaseTest] 공유 산출물은 형식 폴더 바로 아래의 지문 이름(`<지문>` · `<이름>_<지문>`)이다 — 손 에셋과 같은 폴더라 이름으로만 가른다
 * @details 음성 대조: 지문을 이름 끝에서만 보지 않거나 형식 폴더 · 원본 도메인을 보지 않으면 손 에셋이 산출물로 읽혀 정체성 없이 지나가고 임포트 뒤 정리가 지운다.
 */
SW_TEST_CASE( AssetDatabaseTest, SharedOutputsAreToldApartByTheirName )
{
    const AssetIdentityRules rules = AssetDatabaseTestUtil::makeRules();
    SW_EXPECT_TRUE( rules.isSharedOutput( "game/x/animation/walk_00ff00ff00ff00ff.animclip" ) );
    SW_EXPECT_TRUE( rules.isSharedOutput( "Game/x/Animation/Walk_00ff00ff00ff00ff.animclip" ) ); // 대소문자는 가리지 않는다
    SW_EXPECT_TRUE( rules.isSharedOutput( "D:/tree/Content/common/resource/materials/00ff00ff00ff00ff.material" ) ); // 디스크 경로도 끝 두 마디로 가른다
    SW_EXPECT_FALSE( rules.isSharedOutput( "game/x/animation/walk.animclip" ) );
    SW_EXPECT_FALSE( rules.isSharedOutput( "game/x/animation/walk00ff00ff00ff00ff.animclip" ) ); // 이름과 지문 사이에 `_` 가 없다
    SW_EXPECT_FALSE( rules.isSharedOutput( "game/x/animation/_00ff00ff00ff00ff.animclip" ) );    // 앞 이름이 비었다
    SW_EXPECT_FALSE( rules.isSharedOutput( "game/x/animation/00ff00ff00ff00f.animclip" ) );      // 열다섯 자리
    SW_EXPECT_FALSE( rules.isSharedOutput( "game/x/animation/people/00ff00ff00ff00ff.animclip" ) );
    SW_EXPECT_FALSE( rules.isSharedOutput( "game/x/materials/00ff00ff00ff00ff.animclip" ) ); // 형식 폴더와 접미사는 짝이다
    SW_EXPECT_FALSE( rules.isSharedOutput( "game/x/textures/extracted/rule/00ff00ff00ff00ff.dds" ) );
    SW_EXPECT_FALSE( rules.isSharedOutput( "raw/game/x/animation/00ff00ff00ff00ff.animclip" ) );
}

/** @brief [AssetDatabaseTest] 종류는 셋이다 — 원본(`raw/`) · 개발 전용(`dev/`) · 배포(산출물 포함) */
SW_TEST_CASE( AssetDatabaseTest, RootKindFollowsTheFirstSegment )
{
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "raw/common/models/a.glb" ) == ContentRootKind::Source );
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "scratch/raw/x/a.glb" ) == ContentRootKind::Source );
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "raw/dev/engine/models/a.glb" ) == ContentRootKind::Source );
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "dev/engine/maps/a.scene.xml" ) == ContentRootKind::Development );
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "common/models/a.mesh" ) == ContentRootKind::Authored );
}

/** @brief [AssetDatabaseTest] 산출물은 손 에셋과 같은 콘텐츠 id 라 팩 안 경로도 같은 규칙이다 */
SW_TEST_CASE( AssetDatabaseTest, OutputsRideTheirSourcePack )
{
    SW_EXPECT_EQUAL( string( "maps/a.scene.xml" ), string( AssetPaths::findUnderDomain( "game/x/maps/a.scene.xml", "game/x" ) ) );
    SW_EXPECT_EQUAL( string( "models/a.mesh" ), string( AssetPaths::findUnderDomain( "game/x/models/a.mesh", "game/x" ) ) );
    SW_EXPECT_TRUE( AssetPaths::findUnderDomain( "game/x/models/a.mesh", "game/y" ).empty() ); // 다른 팩의 산출물
    SW_EXPECT_TRUE( AssetPaths::findUnderDomain( "engine/textures/a.dds", "common" ).empty() );
    SW_EXPECT_EQUAL( string( "game/x/maps/a.scene.xml" ), AssetPaths::makeAssetID( "game/x", "maps/a.scene.xml" ) );
    SW_EXPECT_EQUAL( string( "game/x/models/a.mesh" ), AssetPaths::makeAssetID( "game/x", "models/a.mesh" ) );
}

SW_TEST_CASE( AssetDatabaseTest, IndexesSidecarsBothWays )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 prefab = AssetGUID::create();
    const AssetGUID                 sound  = AssetGUID::create();
    vector<AssetIdentityFile>       listFile{
        { "common/audio/hit.ogg", {} },
        { "common/audio/hit.ogg.meta", AssetMeta::makeText( "common/audio/hit.ogg", sound ) },
        { "common/credits.md", {} },
    };
    AssetDatabaseTestUtil::addAsset( listFile, "common/prefabs/bow.prefab.xml", prefab );
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_EXPECT_EQUAL( size_t{ 2 }, database.getCount() );
    SW_EXPECT_EQUAL( string( "common/prefabs/bow.prefab.xml" ), database.findPath( prefab ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "common/audio/hit.ogg" ), database.findPath( sound ).value_or( string{} ) ); // 서술의 GUID 는 원본을 가리킨다
    SW_REQUIRE_TRUE( database.findGUID( "Common/Audio/Hit.ogg" ).has_value() );                           // 대소문자는 가리지 않는다
    SW_EXPECT_TRUE( *database.findGUID( "common/audio/hit.ogg" ) == sound );
    SW_EXPECT_FALSE( database.findGUID( "common/credits.md" ).has_value() );
}

/**
 * @brief [AssetDatabaseTest] 임포트 산출물(곁 `.meta` 없는 파일)은 원본 `.meta` 표의 줄을 갖는다 — 원본을 옮겨도 산출물의 GUID 는 그대로고, 같은 폴더의 손 파일(곁 `.meta`)은 자기 정체성, 원본 없는 공유 결과는 줄이 없다
 */
SW_TEST_CASE( AssetDatabaseTest, ImportedOutputsGetLinesFromTheirSource )
{
    const AssetIdentityRules rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID          source = AssetGUID::create();
    const AssetGUID          mirror = AssetGUID::create();
    // 표의 GUID 가 정체성이다 — 이름에서 만든 값(`fromName`)과 다른 무작위 값으로 표가 이기는지 본다.
    const AssetGUID                 mesh = AssetGUID::create();
    const AssetGUID                 eyes = AssetGUID::create();
    const vector<AssetImportOutput> listOutput{
        {                      ".mesh", mesh.toString()},
        {"/materials/mi_eyes.material", eyes.toString()}
    };
    const auto scan = [&]( const utf8* pStem, vector<AssetIdentityIssue>& outListIssue )
    {
        StringBuilder<constant::buffer::kMax256> builder;
        const auto                               makeID = [&builder, pStem]( const utf8* pPrefix, const utf8* pTail )
        {
            builder.clear();
            builder.appendFormat( "%#common/models/%#%#", pPrefix, pStem, pTail );
            return string( builder.view() );
        };
        vector<AssetIdentityFile> listFile{
            { makeID( "raw/", ".glb" ), {} },
            { makeID( "raw/", ".glb.meta" ), AssetMeta::makeText( makeID( "raw/", ".glb" ), source, {}, listOutput ) },
            { makeID( "", ".mesh" ), {} },
            { AssetPaths::makeAssetID( "common/materials", string( pStem ) += "/mi_eyes.material" ), "<MaterialDef/>" },
            { "common/materials/00ff00ff00ff00ff.material", "<MaterialDef/>" },
        };
        AssetDatabaseTestUtil::addAsset( listFile, makeID( "", "/mirrors.xml" ), mirror );
        return AssetDatabase::build( listFile, rules, outListIssue );
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = scan( "kaykit/knight/knight", listIssue );
    const AssetDatabase        moved    = scan( "people/hero", listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_EXPECT_EQUAL( size_t{ 4 }, database.getCount() ); // 원본 · 산출물 둘 · 손으로 적은 표
    SW_EXPECT_EQUAL( string( "common/models/kaykit/knight/knight.mesh" ), database.findPath( mesh ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "common/materials/kaykit/knight/knight/mi_eyes.material" ), database.findPath( eyes ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "common/models/people/hero.mesh" ), moved.findPath( mesh ).value_or( string{} ) );
    SW_EXPECT_FALSE( database.findPath( AssetGUID::fromName( source, ".mesh" ) ).has_value() ); // 이름에서 짐작하지 않는다
    SW_EXPECT_EQUAL( string( "common/models/kaykit/knight/knight/mirrors.xml" ), database.findPath( mirror ).value_or( string{} ) );
    SW_EXPECT_FALSE( database.findGUID( "common/materials/00ff00ff00ff00ff.material" ).has_value() );
}

/**
 * @brief [AssetDatabaseTest] 표에 없는 산출물의 GUID 는 `fromName( 원본, 이름 )` 이고, 정체성 없는 파일 가운데 원본이 풀어 주지 않는 것은 결함이다
 * @details 음성 대조: 원본 없는 파일을 산출물로 받으면 결함 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, OutputGUIDComesFromTheSourceName )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 source = AssetGUID::create();
    const vector<AssetIdentityFile> listFile{
        { "raw/common/models/kaykit/knight/knight.glb", {} },
        { "raw/common/models/kaykit/knight/knight.glb.meta", AssetMeta::makeText( "raw/common/models/kaykit/knight/knight.glb", source ) },
        { "common/models/kaykit/knight/knight.mesh", {} },
        { "common/models/kaykit/orphan.mesh", {} }, // 원본이 없다
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    const optional<AssetGUID>  mesh     = database.findGUID( "common/models/kaykit/knight/knight.mesh" );
    SW_REQUIRE_TRUE( mesh.has_value() );
    SW_EXPECT_TRUE( *mesh == AssetGUID::fromName( source, ".mesh" ) );
    SW_EXPECT_EQUAL( string( "common/models/kaykit/knight/knight.mesh" ), rules.makeOutputID( "raw/common/models/kaykit/knight/knight.glb", ".mesh" ).value_or( string{} ) );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::MissingMeta, "common/models/kaykit/orphan.mesh" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listIssue.size() );
}

/** @brief [AssetDatabaseTest] 도메인 리다이렉트 표의 정체성 대체 줄은 색인 층에 실리고, 틀린 줄은 결함이다 */
SW_TEST_CASE( AssetDatabaseTest, IdentityRedirectRowsJoinTheIndexLayer )
{
    const AssetIdentityRules                 rules = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                          from  = AssetGUID::create();
    const AssetGUID                          to    = AssetGUID::create();
    StringBuilder<constant::buffer::kMax256> table;
    table.appendFormat( "<Redirects><IdentityRedirect from=\"%#\" to=\"%#\"/></Redirects>", from.toString(), to.toString() );
    vector<AssetIdentityIssue> listIssue;
    vector<AssetIdentityFile>  listFile;
    AssetDatabaseTestUtil::addAsset( listFile, "common/redirects.xml", AssetGUID::create(), table.view() );
    const AssetIndexLayer layer = AssetDatabase::build( listFile, rules, listIssue ).makeIndexLayer( "test" );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, layer._listRedirect.size() );
    SW_EXPECT_TRUE( layer._listRedirect[0]._from == from && layer._listRedirect[0]._to == to );

    SW_EXPECT_LOG( "AssetRedirect.IdentityRowInvalid" );
    vector<AssetIdentityFile> listBroken;
    AssetDatabaseTestUtil::addAsset( listBroken, "game/redirects.xml", AssetGUID::create(), "<Redirects><IdentityRedirect from=\"x\" to=\"y\"/></Redirects>" );
    (void)AssetDatabase::build( listBroken, rules, listIssue );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::InvalidRedirect, "game/redirects.xml" ) );
}

/**
 * @brief [AssetDatabaseTest] 원본 `.meta` 의 산출물 표에 없는 산출물(새 산출물 종류 · 표를 아직 커밋하지 않은 임포트)은 임포트가 그 줄에 적을 GUID(원본 GUID + 이름)로 오른다
 * @details 음성 대조: 색인이 줄 없는 산출물을 결함으로 두면 결함 없음 단언과 GUID 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, OutputMissingFromTheTableReadsTheNameIdentity )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 source = AssetGUID::create();
    const vector<AssetImportOutput> listOutput{
        { ".mesh", AssetGUID::create().toString() }
    };
    const vector<AssetIdentityFile> listFile{
        { "raw/common/models/tree.glb", {} },
        { "raw/common/models/tree.glb.meta", AssetMeta::makeText( "raw/common/models/tree.glb", source, {}, listOutput ) },
        { "common/models/tree.mesh", {} },
        { "common/models/tree.skeleton.xml", {} }, // 표에 없다
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    const optional<AssetGUID> skeleton = database.findGUID( "common/models/tree.skeleton.xml" );
    SW_REQUIRE_TRUE( skeleton.has_value() );
    SW_EXPECT_TRUE( *skeleton == AssetGUID::fromName( source, ".skeleton.xml" ) );
    const optional<AssetGUID> mesh = database.findGUID( "common/models/tree.mesh" );
    SW_REQUIRE_TRUE( mesh.has_value() );
    SW_EXPECT_TRUE( mesh->toString() == listOutput[0]._guid ); // 줄이 있으면 줄이 이긴다
}

/**
 * @brief [AssetDatabaseTest] 쿠킹 · 파일 감시의 정체성 읽기는 표에 없는 산출물도 GUID 를 내고 원본 `.meta` 를 바꾸지 않는다
 * @details 음성 대조: 읽기가 표에 줄을 적으면 바이트 비교가, 줄이 없을 때 없음을 내면 GUID 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, ReadingAnUnlistedOutputLeavesTheMetaUntouched )
{
    const AssetIdentityRules rules      = AssetDatabaseTestUtil::makeRules();
    const AssetGUID          source     = AssetGUID::create();
    const AbsolutePath       sourceMeta = sw::test::makeScratchPath( "Content/common/raw/models/stone.glb.meta" );
    const AbsolutePath       skeleton   = sw::test::makeScratchPath( "Content/common/resource/models/stone.skeleton.xml" );
    const string             metaText   = AssetMeta::makeText( "raw/common/models/stone.glb", source, {
    },
                                                               { { ".mesh", AssetGUID::create().toString() } } );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourceMeta, metaText ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( skeleton, "<Skeleton/>" ).has_value() );
    const optional<AssetGUID> guid = rules.readIdentity( skeleton, "common/models/stone.skeleton.xml" );
    SW_REQUIRE_TRUE( guid.has_value() );
    SW_EXPECT_TRUE( *guid == AssetGUID::fromName( source, ".skeleton.xml" ) );
    string after;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( sourceMeta, after ).has_value() );
    SW_EXPECT_EQUAL( metaText, after );
}

/** @brief [AssetDatabaseTest] 디스크의 산출물 하나의 정체성(파일 감시 · 쿠킹)도 원본 `.meta` 의 산출물 표 줄이다 */
SW_TEST_CASE( AssetDatabaseTest, OutputOnDiskReadsTheIdentityOfItsSource )
{
    const AssetIdentityRules rules      = AssetDatabaseTestUtil::makeRules();
    const AssetGUID          source     = AssetGUID::create();
    const AssetGUID          meshGUID   = AssetGUID::create();
    const AbsolutePath       sourceMeta = sw::test::makeScratchPath( "Content/common/raw/models/rock.glb.meta" );
    const AbsolutePath       mesh       = sw::test::makeScratchPath( "Content/common/resource/models/rock.mesh" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourceMeta, AssetMeta::makeText( "raw/common/models/rock.glb", source, {
    },
                                                                           { { ".mesh", meshGUID.toString() } } ) )
                         .has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( mesh, "mesh" ).has_value() );
    const optional<AssetGUID> guid = rules.readIdentity( mesh, "common/models/rock.mesh" );
    SW_REQUIRE_TRUE( guid.has_value() );
    SW_EXPECT_TRUE( *guid == meshGUID );
    SW_EXPECT_FALSE( rules.readIdentity( mesh, "common/models/gone.mesh" ).has_value() ); // 원본이 없는 자리는 정체성이 없다
    SW_EXPECT_TRUE( AssetPaths::findContentRoot( mesh, "common/models/rock.mesh" ) == sw::test::makeScratchPath( "Content" ) );
}

SW_TEST_CASE( AssetDatabaseTest, ReportsBrokenPairsAndCopiesWithoutGuessing )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 shared = AssetGUID::create();
    vector<AssetIdentityFile>       listFile{
        { "common/prefabs/c.prefab.xml", "<Prefab/>" }, // .meta 없음
        { "common/audio/lonely.ogg", {} }, // .meta 없음
        { "common/audio/moved.ogg.meta", AssetMeta::makeText( "common/audio/moved.ogg", AssetGUID::create() ) }, // 원본만 옮겼다
        { "common/audio/wrong.ogg", {} },
        { "common/audio/wrong.ogg.meta", AssetMeta::makeText( "common/audio/other.ogg", AssetGUID::create() ) }, // 다른 원본을 적었다
    };
    AssetDatabaseTestUtil::addAsset( listFile, "common/prefabs/a.prefab.xml", shared );
    AssetDatabaseTestUtil::addAsset( listFile, "common/prefabs/b.prefab.xml", shared ); // 복사본
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::DuplicateGUID, "common/prefabs/b.prefab.xml" ) );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::MissingMeta, "common/prefabs/c.prefab.xml" ) );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::MissingMeta, "common/audio/lonely.ogg" ) );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::OrphanMeta, "common/audio/moved.ogg.meta" ) );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::InvalidMeta, "common/audio/wrong.ogg.meta" ) );
    SW_EXPECT_EQUAL( size_t{ 5 }, listIssue.size() );
    // 겹친 GUID 는 정렬 순서로 먼저 온 쪽만 남는다 — 새 GUID 로 메우지 않는다
    SW_EXPECT_EQUAL( string( "common/prefabs/a.prefab.xml" ), database.findPath( shared ).value_or( string{} ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, database.getCount() );
}

SW_TEST_CASE( AssetDatabaseTest, WriterGivesCopiesNewIdentityAndReplaceKeepsIt )
{
    const AssetIdentityRules rules      = AssetDatabaseTestUtil::makeRules();
    const AbsolutePath       prefabAbs  = sw::test::makeScratchPath( "copy.prefab.xml" );
    const AbsolutePath       soundAbs   = sw::test::makeScratchPath( "copy.ogg" );
    const AbsolutePath       newTextAbs = sw::test::makeScratchPath( "incoming.xml" );
    const AbsolutePath       newBytes   = sw::test::makeScratchPath( "incoming.ogg" );
    const AssetGUID          original   = AssetGUID::create();
    SW_REQUIRE_TRUE( FileUtil::writeFile( prefabAbs, "<Prefab formatVersion=\"0\"/>\n" ).has_value() );
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( prefabAbs, original ) ); // 베낀 서술 — 원본의 GUID 를 든다
    SW_REQUIRE_TRUE( FileUtil::writeFile( soundAbs, "ogg" ).has_value() );

    // 복사본은 새 에셋이다 — 곁 .meta 가 새 GUID 를 받는다
    SW_REQUIRE_TRUE( rules.assignNewIdentity( prefabAbs, "a/copy.prefab.xml" ) );
    SW_REQUIRE_TRUE( rules.assignNewIdentity( soundAbs, "a/copy.ogg" ) );
    string prefabMetaText;
    string metaText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( prefabAbs ), prefabMetaText ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( soundAbs ), metaText ).has_value() );
    AssetMeta                 prefabMeta;
    const optional<AssetGUID> copiedGUID = prefabMeta.parseXML( prefabMetaText, "copy.prefab.xml.meta" );
    SW_REQUIRE_TRUE( copiedGUID.has_value() );
    SW_EXPECT_TRUE( *copiedGUID != original );
    AssetMeta                 meta;
    const optional<AssetGUID> soundGUID = meta.parseXML( metaText, "copy.ogg.meta" );
    SW_REQUIRE_TRUE( soundGUID.has_value() );

    // 내용 바꾸기는 GUID 를 지킨다 — 곁의 .meta 를 건드리지 않는다
    SW_REQUIRE_TRUE( FileUtil::writeFile( newTextAbs, "<Prefab formatVersion=\"0\" name=\"New\"/>\n" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( newBytes, "new ogg" ).has_value() );
    SW_REQUIRE_TRUE( rules.replaceContentKeepingIdentity( prefabAbs, "a/copy.prefab.xml", newTextAbs ) );
    SW_REQUIRE_TRUE( rules.replaceContentKeepingIdentity( soundAbs, "a/copy.ogg", newBytes ) );
    string prefabText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( prefabAbs, prefabText ).has_value() );
    SW_EXPECT_TRUE( StringUtil::contains( prefabText, "name=\"New\"" ) );
    string soundText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( soundAbs, soundText ).has_value() );
    SW_EXPECT_EQUAL( string( "new ogg" ), soundText );
    string metaAfter;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( soundAbs ), metaAfter ).has_value() );
    SW_EXPECT_EQUAL( metaText, metaAfter );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( prefabAbs ), metaAfter ).has_value() );
    SW_EXPECT_EQUAL( prefabMetaText, metaAfter );
}

SW_TEST_CASE( AssetDatabaseTest, WriteAssetTextGivesNewFileIdentityAndKeepsIt )
{
    const AssetIdentityRules rules       = AssetDatabaseTestUtil::makeRules();
    const AbsolutePath       materialAbs = sw::test::makeScratchPath( "written.material" );
    const AbsolutePath       shaderAbs   = sw::test::makeScratchPath( "written.hlsl" );
    (void)FileUtil::tryRemoveFile( materialAbs ); // 앞선 실행이 남긴 파일이 있어도 새 파일부터 본다
    (void)FileUtil::tryRemoveFile( AssetMeta::makePath( materialAbs ) );
    (void)FileUtil::tryRemoveFile( shaderAbs );
    const string_view firstText  = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<MaterialDef formatVersion=\"0\" name=\"A\"/>\n";
    const string_view secondText = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<MaterialDef formatVersion=\"0\" name=\"B\"/>\n";

    // 새 파일: 글은 그대로 쓰고 곁 .meta 가 새 GUID 를 받는다. id 가 비면(정체성을 따로 정하는 호출) .meta 를 만들지 않는다
    bool bWritten = false;
    SW_REQUIRE_TRUE( rules.writeAssetText( materialAbs, "a/written.material", firstText, &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    SW_REQUIRE_TRUE( rules.writeAssetText( shaderAbs, {}, "float4 f;\n", &bWritten ) );
    SW_EXPECT_FALSE( FileUtil::isRegularFile( AssetMeta::makePath( shaderAbs ) ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( materialAbs, text ).has_value() );
    SW_EXPECT_EQUAL( string( firstText ), text );
    string metaText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( materialAbs ), metaText ).has_value() );

    // 있던 파일: 다시 써도 .meta 는 그대로다
    SW_REQUIRE_TRUE( rules.writeAssetText( materialAbs, "a/written.material", secondText, &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( materialAbs, text ).has_value() );
    SW_EXPECT_EQUAL( string( secondText ), text );
    string metaAfter;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( materialAbs ), metaAfter ).has_value() );
    SW_EXPECT_EQUAL( metaText, metaAfter );

    // 줄 끝만 다른 같은 내용(체크아웃이 CRLF 로 바꾼 파일)은 쓰지 않는다
    const string_view secondTextCRLF = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<MaterialDef formatVersion=\"0\" name=\"B\"/>\r\n";
    SW_REQUIRE_TRUE( FileUtil::writeFile( materialAbs, secondTextCRLF ).has_value() );
    SW_REQUIRE_TRUE( rules.writeAssetText( materialAbs, "a/written.material", secondText, &bWritten ) );
    SW_EXPECT_FALSE( bWritten );
}

/**
 * @brief [AssetDatabaseTest] 원본이 있는 산출물 자리에 처음 쓰는 글은 `.meta` 를 받지 않는다. 곁 `.meta` 를 든 파일은 손 에셋이라 그것을 지킨다. 산출물의 정체성은 원본 `.meta` 의 산출물 표 줄이다
 * @details 음성 대조: 저장 입구가 새 파일에 GUID 를 주면 립싱크 임포트의 `.visemes.xml` 이 `.meta` 를 받아, 표 줄과 함께 한 에셋 id 에 GUID 가 둘이 된다.
 */
SW_TEST_CASE( AssetDatabaseTest, WriteAssetTextLeavesImportOutputsWithoutIdentity )
{
    const AssetIdentityRules rules     = AssetDatabaseTestUtil::makeRules();
    const string_view        outputID  = "common/models/tree.skeleton.xml";
    const AbsolutePath       outputAbs = sw::test::makeScratchPath( "Content/common/resource/models/tree.skeleton.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sw::test::makeScratchPath( "Content/common/raw/models/tree.glb" ), "glb" ).has_value() );
    (void)FileUtil::tryRemoveFile( outputAbs );
    (void)FileUtil::tryRemoveFile( AssetMeta::makePath( outputAbs ) );
    bool bWritten = false;
    SW_REQUIRE_TRUE( rules.writeAssetText( outputAbs, outputID, "<Skeleton/>\n", &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    SW_EXPECT_FALSE( FileUtil::isRegularFile( AssetMeta::makePath( outputAbs ) ) );

    const AssetGUID own = AssetGUID::create();
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( outputAbs, own ) );
    SW_REQUIRE_TRUE( rules.writeAssetText( outputAbs, outputID, "<Skeleton name=\"b\"/>\n", &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    SW_EXPECT_TRUE( rules.readIdentity( outputAbs, outputID ) == own );
}

/**
 * @brief [AssetDatabaseTest] 산출물 자리의 파일이 곁 `.meta` 를 들면 그것이 정체성이다 — 원본 `.meta` 의 표 줄은 그 id 를 색인 층에 다시 넣지 않는다
 * @details 음성 대조: 두 길을 모두 올리면 층에 같은 id 가 두 번 들어 `AssetIndex::merge` 가 지고 엔진 기동이 멈춘다.
 */
SW_TEST_CASE( AssetDatabaseTest, OutputMetaDoesNotRepeatTheTableRowInTheLayer )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 source = AssetGUID::create();
    const AssetGUID                 row    = AssetGUID::create();
    const AssetGUID                 own    = AssetGUID::create();
    const vector<AssetImportOutput> listOutput{
        { ".skeleton.xml", row.toString() }
    };
    vector<AssetIdentityFile> listFile{
        { "raw/common/models/tree.glb", {} },
        { "raw/common/models/tree.glb.meta", AssetMeta::makeText( "raw/common/models/tree.glb", source, {}, listOutput ) },
    };
    AssetDatabaseTestUtil::addAsset( listFile, "common/models/tree.skeleton.xml", own, "<Skeleton/>\n" );
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    const optional<AssetGUID> guid = database.findGUID( "common/models/tree.skeleton.xml" );
    SW_REQUIRE_TRUE( guid.has_value() );
    SW_EXPECT_TRUE( *guid == own );
    SW_EXPECT_FALSE( database.findPath( row ).has_value() );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( database.makeIndexLayer( "test" ) );
    SW_EXPECT_TRUE( AssetIndex::merge( listLayer ).has_value() );
}

SW_TEST_CASE( AssetDatabaseTest, MetaTextRoundTripsAndRejectsOtherShapes )
{
    const AssetGUID           guid = AssetGUID::create();
    AssetMeta                 meta;
    const optional<AssetGUID> read = meta.parseXML( AssetMeta::makeText( "a/b/hit.ogg", guid ), "hit.ogg.meta" );
    SW_REQUIRE_TRUE( read.has_value() );
    SW_EXPECT_TRUE( *read == guid );
    SW_EXPECT_EQUAL( string( "hit.ogg" ), meta._source );
    SW_EXPECT_EQUAL( string( "a/b/hit.ogg.meta" ), AssetMeta::makePath( "a/b/hit.ogg" ) );
    const AbsolutePath diskSource = sw::test::makeScratchPath( "a/b/hit.ogg" );
    SW_EXPECT_TRUE( AssetMeta::makePath( diskSource ) == diskSource.getParent().join( "hit.ogg.meta" ) ); // 디스크 판은 형식으로 곁 파일을 잇는다

    SW_EXPECT_LOG( "AssetMeta.InvalidGUID" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    AssetMeta badGUID;
    SW_EXPECT_FALSE( badGUID.parseXML( "<AssetMeta _guid=\"ABC\" _source=\"hit.ogg\"/>", "bad.meta" ).has_value() );
    AssetMeta unknownField;
    SW_EXPECT_FALSE( unknownField.parseXML( "<AssetMeta _guid=\"0123456789abcdef0011223344556677\" _source=\"hit.ogg\" _extra=\"1\"/>", "extra.meta" ).has_value() );
}

SW_TEST_CASE( AssetMetaTest, ImportOverrideRoundTrips )
{
    // 예외 없는 서술은 칸을 쓰지 않는다 — 이미 있는 2580 장의 `.meta` 글이 바뀌지 않는다.
    const AssetGUID guid = AssetGUID::create();
    SW_EXPECT_TRUE( AssetMeta::makeText( "a/hit.ogg", guid ).find( "_listImportOverride" ) == string::npos );

    vector<AssetImportOverride> listOverride( 2 );
    listOverride[0]._key   = "animationCodec";
    listOverride[0]._value = "raw";
    listOverride[1]._key   = "generateMips";
    listOverride[1]._value = "false";
    AssetMeta                 meta;
    const optional<AssetGUID> read = meta.parseXML( AssetMeta::makeText( "a/horse.glb", guid, listOverride ), "horse.glb.meta" );
    SW_REQUIRE_TRUE( read.has_value() );
    SW_EXPECT_TRUE( *read == guid );
    SW_REQUIRE_EQUAL( size_t{ 2 }, meta._listImportOverride.size() );
    SW_EXPECT_EQUAL( string( "animationCodec" ), meta._listImportOverride[0]._key );
    SW_EXPECT_EQUAL( string( "raw" ), meta._listImportOverride[0]._value );
    SW_EXPECT_EQUAL( string( "generateMips" ), meta._listImportOverride[1]._key );
    SW_EXPECT_EQUAL( string( "false" ), meta._listImportOverride[1]._value );
}

/**
 * @brief [AssetMetaTest] 쓴 서술이 저장소의 정규형(`Scripts/assets/asset_guid.py` make_meta_text — 끝 줄바꿈 없음)과 바이트로 같다
 * @details 변이: 직렬화기의 끝 줄바꿈을 남기면 인스펙터가 예외를 지운 서술이 원본과 한 바이트 달라 editor.import_settings 의 왕복이 졌다.
 */
SW_TEST_CASE( AssetMetaTest, TextMatchesTheRepositoryForm )
{
    const optional<AssetGUID> guid = AssetGUID::tryParse( "6bf1c6b3381eb58dd5e456b5cb4f5b77" );
    SW_REQUIRE_TRUE( guid.has_value() );
    SW_EXPECT_EQUAL( string( "<AssetMeta _guid=\"6bf1c6b3381eb58dd5e456b5cb4f5b77\" _source=\"splash.png\" />" ), AssetMeta::makeText( "raw/editor/textures/splash.png", *guid ) );
}

/** @brief [AssetMetaTest] 원본의 자리는 곁의 파일 이름과 `store:<SHA-256>/<이름>` 두 꼴뿐이고(파이썬 self-check 와 같은 사례), 옮긴 서술은 내용 주소 · 임포트 예외를 지킨다 */
SW_TEST_CASE( AssetMetaTest, StoredSourceAddressIsOneOfTwoForms )
{
    using Util                                    = AssetDatabaseTestUtil;
    const string                       storedText = Util::makeStoredText( 'a', "/horse.glb" );
    const optional<AssetSourceAddress> stored     = AssetSourceAddress::tryParse( storedText );
    SW_REQUIRE_TRUE( stored.has_value() );
    SW_EXPECT_TRUE( stored->isStoredExternally() );
    SW_EXPECT_EQUAL( string( "horse.glb" ), stored->_name );
    SW_EXPECT_EQUAL( storedText, stored->toText() );
    const optional<AssetSourceAddress> beside = AssetSourceAddress::tryParse( "horse.glb" );
    SW_REQUIRE_TRUE( beside.has_value() );
    SW_EXPECT_FALSE( beside->isStoredExternally() );
    SW_EXPECT_EQUAL( string( "horse.glb" ), beside->toText() );
    SW_EXPECT_FALSE( AssetSourceAddress::tryParse( Util::makeStoredText( 'A', "/horse.glb" ) ).has_value() );
    SW_EXPECT_FALSE( AssetSourceAddress::tryParse( Util::makeStoredText( 'a', "/" ) ).has_value() );
    SW_EXPECT_FALSE( AssetSourceAddress::tryParse( Util::makeStoredText( 'a', "/a/horse.glb" ) ).has_value() );
    for ( const string_view wrong : { "store:0a/horse.glb", "a/horse.glb", "..", "C:horse.glb", "" } )
    {
        SW_EXPECT_FALSE( AssetSourceAddress::tryParse( wrong ).has_value() );
    }

    AssetMeta    meta;
    const string text = Util::makeMetaText( storedText, "<_listImportOverride><AssetImportOverride _key=\"generateMips\" _value=\"false\"/></_listImportOverride>" );
    SW_REQUIRE_TRUE( meta.parseXML( text, "horse.glb.meta" ).has_value() );
    meta.renameSource( "b/pony.glb" );
    AssetMeta moved;
    SW_REQUIRE_TRUE( moved.parseXML( meta.toXML(), "pony.glb.meta" ).has_value() );
    SW_EXPECT_EQUAL( Util::makeStoredText( 'a', "/pony.glb" ), moved._source );
    SW_EXPECT_EQUAL( size_t{ 1 }, moved._listImportOverride.size() );

    SW_EXPECT_LOG( "AssetMeta.InvalidSource" );
    AssetMeta wrongSource;
    SW_EXPECT_FALSE( wrongSource.parseXML( Util::makeMetaText( "a/horse.glb", {} ), "horse.glb.meta" ).has_value() );
}

/**
 * @brief [AssetMetaTest] 머티리얼 리맵은 슬롯마다 GUID 참조 한 줄이고 왕복하며, 복사본의 서술이 지킨다. 경로 글 · 겹친 슬롯은 서술 결함이다(파이썬 `parse_meta` 와 같다)
 * @details 음성 대조: 리맵 칸을 빼고 직렬화하거나 복사가 리맵을 버리면 왕복 단언이, 경로 글을 받으면 거절 단언이 진다.
 */
SW_TEST_CASE( AssetMetaTest, MaterialRemapRoundTripsAndRejectsPaths )
{
    const AssetGUID                  guid     = AssetGUID::create();
    const AssetGUID                  material = AssetGUID::create();
    const vector<AssetMaterialRemap> listRemap{
        { "Body", AssetIndex::makeReferenceText( material ) }
    };
    AssetMeta meta;
    SW_REQUIRE_TRUE( meta.parseXML( AssetMeta::makeText( "a/horse.glb", guid, {}, {}, listRemap ), "horse.glb.meta" ).has_value() );
    SW_EXPECT_TRUE( meta._listMaterialRemap == listRemap );
    SW_EXPECT_TRUE( AssetMeta::makeText( "a/horse.glb", guid ).find( "_listMaterialRemap" ) == string::npos ); // 리맵 없는 서술은 칸을 쓰지 않는다

    const AbsolutePath modelAbs = sw::test::makeScratchPath( "remap/horse.glb" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( modelAbs, "glb" ).has_value() );
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( modelAbs, guid, {}, listRemap ) );
    SW_REQUIRE_TRUE( AssetDatabaseTestUtil::makeRules().assignNewIdentity( modelAbs, "raw/remap/horse.glb" ) );
    string copiedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( modelAbs ), copiedText ).has_value() );
    AssetMeta copied;
    SW_REQUIRE_TRUE( copied.parseXML( copiedText, "horse.glb.meta" ).has_value() );
    SW_EXPECT_TRUE( copied._listMaterialRemap == listRemap );
    SW_EXPECT_TRUE( copied._guid != guid.toString() );

    SW_EXPECT_LOG( "AssetMeta.InvalidMaterialRemap" );
    AssetMeta pathRemap;
    SW_EXPECT_FALSE( pathRemap.parseXML( AssetMeta::makeText( "a/horse.glb", guid, {}, {}, { { "Body", "common/materials/body.material" } } ), "horse.glb.meta" ).has_value() );
    AssetMeta twiceRemap;
    SW_EXPECT_FALSE( twiceRemap.parseXML( AssetMeta::makeText( "a/horse.glb", guid, {}, {}, { listRemap[0], listRemap[0] } ), "horse.glb.meta" ).has_value() );
}

/** @brief [AssetDatabaseTest] 저장소 밖 원본은 서술만으로 색인에 오르고(짝 잃은 서술이 아니다), 곁에 파일도 있으면 결함이다 */
SW_TEST_CASE( AssetDatabaseTest, StoredSourceIsIndexedWithoutAFile )
{
    using Util                      = AssetDatabaseTestUtil;
    const AssetIdentityRules  rules = Util::makeRules();
    vector<AssetIdentityFile> listFile;
    listFile.push_back( AssetIdentityFile{ "common/a/horse.glb.meta", Util::makeMetaText( Util::makeStoredText( 'a', "/horse.glb" ), {} ) } );
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_EXPECT_TRUE( database.findGUID( "common/a/horse.glb" ).has_value() );

    listFile.push_back( AssetIdentityFile{ "common/a/horse.glb", {} } );
    const AssetDatabase both = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_FALSE( both.findGUID( "common/a/horse.glb" ).has_value() );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::InvalidMeta, "common/a/horse.glb.meta" ) );
}

SW_TEST_CASE( AssetMetaTest, UnknownAttributeIsStillAnError )
{
    // 예외 칸이 생겨도 엄격한 읽기는 그대로다 — 겉 · 예외 원소의 모르는 속성이 모두 오류다.
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    AssetMeta outer;
    SW_EXPECT_FALSE( outer.parseXML( "<AssetMeta _guid=\"0123456789abcdef0011223344556677\" _source=\"horse.glb\" _codec=\"raw\"/>", "outer.meta" ).has_value() );
    AssetMeta inner;
    SW_EXPECT_FALSE( inner.parseXML( "<AssetMeta _guid=\"0123456789abcdef0011223344556677\" _source=\"horse.glb\"><_listImportOverride>"
                                     "<AssetImportOverride _key=\"animationCodec\" _value=\"raw\" _note=\"x\"/></_listImportOverride></AssetMeta>",
                                     "inner.meta" )
                         .has_value() );
}

/** @brief [AssetDatabaseTest] 훑기 캐시는 크기 · 시각이 그대로인 파일을 열지 않고, 시각이 바뀐 파일 · 사라진 파일은 다시 본다 */
SW_TEST_CASE( AssetDatabaseTest, ScanCacheReopensOnlyChangedFiles )
{
    const AssetIdentityRules rules      = AssetDatabaseTestUtil::makeRules();
    const AbsolutePath       root       = sw::test::makeScratchPath( "content" );
    const AbsolutePath       cachePath  = sw::test::makeScratchPath( "scan.bin" );
    const AbsolutePath       prefabPath = root.join( "common/resource/prefabs/bow.prefab.xml" );
    const AbsolutePath       gonePath   = root.join( "common/resource/prefabs/gone.prefab.xml" );
    const AssetGUID          first      = AssetGUID::create();
    const AssetGUID          second     = AssetGUID::create();
    const AssetGUID          gone       = AssetGUID::create();
    const int64              stable     = FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond;
    const auto               write      = []( const AbsolutePath& path, const AssetGUID& guid, int64 ticks )
    {
        const AbsolutePath metaPath = AssetMeta::makePath( path );
        SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<Prefab formatVersion=\"0\"/>\n" ).has_value() );
        SW_REQUIRE_TRUE( AssetMeta::saveSidecar( path, guid ) );
        SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( path, ticks ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( metaPath, ticks ).has_value() );
    };
    const auto scan = [&rules, &root, &cachePath]()
    {
        AssetScanCache cache{ AssetDatabase::kScanPayloadVersion };
        SW_EXPECT_TRUE( cache.load( cachePath ).has_value() );
        vector<AssetIdentityIssue> listIssue;
        AssetDatabase              database = AssetDatabase::scan( root, rules, listIssue, &cache );
        SW_EXPECT_TRUE( listIssue.empty() );
        SW_EXPECT_TRUE( cache.save( cachePath ).has_value() );
        return database;
    };
    write( prefabPath, first, stable );
    write( gonePath, gone, stable );
    SW_EXPECT_EQUAL( size_t{ 2 }, scan().getCount() );

    write( prefabPath, second, stable ); // 크기 · 시각이 같다 — 열지 않았으니 앞 정체성이 보인다
    SW_REQUIRE_TRUE( FileUtil::removeFile( gonePath ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::removeFile( AssetMeta::makePath( gonePath ) ).has_value() );
    const AssetDatabase cached = scan();
    SW_EXPECT_EQUAL( size_t{ 1 }, cached.getCount() );
    SW_EXPECT_TRUE( cached.findPath( first ).has_value() );

    write( prefabPath, second, stable + FileUtil::kFileTimeTicksPerSecond );
    SW_EXPECT_TRUE( scan().findPath( second ).has_value() );
}

/**
 * @brief [AssetDatabaseTest] 산출물 ↔ 원본 자리 규칙 — 원본 id 는 산출물 id 앞에 `raw/` 를 붙인 것이다. 도메인 뿌리 바로 아래 · 깊은 경로 · 대소문자 · 짝 없는 원본 · 장부 자리를 본다
 * @details 음성 대조: 원본 후보에 `raw/` 를 붙이지 않거나, 원본 도메인 id 를 산출물 자리로 보거나, 대소문자를 가리거나, 폴더 이름으로 산출물을 고르면 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, ImportSourceSitsAtTheSameRelativePathInTheSourceDomain )
{
    const AssetIdentityRules rules = AssetDatabaseTestUtil::makeRules();
    SW_EXPECT_EQUAL( string( "raw/engine/textures/widgets/a.png" ), AssetIdentityRules::makeImportSourceID( "Engine/Textures/UI/a.png" ) );
    SW_EXPECT_EQUAL( string( "raw/game/x/models" ), AssetIdentityRules::makeImportSourceID( "game/x/models" ) ); // 폴더
    SW_EXPECT_TRUE( AssetIdentityRules::makeImportSourceID( "../outside.png" ).empty() );
    SW_EXPECT_EQUAL( string( "engine/textures/a.png" ), AssetIdentityRules::findImportSourceContentID( "RAW/engine/textures/a.png" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::findImportSourceContentID( "raw" ).empty() );
    SW_EXPECT_TRUE( AssetIdentityRules::findImportSourceContentID( "rawish/a.png" ).empty() );
    SW_EXPECT_TRUE( AssetIdentityRules::findImportSourceContentID( "engine/raw/a.png" ).empty() );
    // 작업 도메인 사본은 그 안에 원본 도메인을 둔다(시나리오의 `<Scratch>` 원본 사본).
    SW_EXPECT_EQUAL( string( "scratch/raw/importsettings/textures/a.png" ), AssetIdentityRules::makeImportSourceID( "scratch/importsettings/textures/a.png" ) );
    SW_EXPECT_EQUAL( string( "scratch/importsettings/textures/a.png" ), AssetIdentityRules::findImportSourceContentID( "scratch/raw/importsettings/textures/a.png" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::findImportSourceContentID( "scratch/importsettings/textures/a.png" ).empty() );
    SW_EXPECT_TRUE( AssetIdentityRules::findImportSourceContentID( "raw/scratch" ).empty() == false ); // 원본 도메인 안의 `scratch` 폴더는 그냥 폴더다

    // 임포트 장부는 산출물 곁에 둔다
    SW_EXPECT_EQUAL( string( "common/models/import.stamp" ), AssetIdentityRules::makeImportDigestID( "raw/common/models", "import.stamp" ) );
    SW_EXPECT_EQUAL( string( "game/x/voice/import.stamp" ), AssetIdentityRules::makeImportDigestID( "game/x/voice", "import.stamp" ) );
    SW_EXPECT_EQUAL( string( "scratch/x/models/import.stamp" ), AssetIdentityRules::makeImportDigestID( "scratch/raw/x/models", "import.stamp" ) );

    // 도메인 뿌리 바로 아래의 산출물: 가까운 줄기가 먼저다
    vector<AssetImportedSource> listSource;
    rules.collectImportedSources( "engine/textures/a.dds", listSource );
    SW_REQUIRE_TRUE( listSource.empty() == false );
    SW_EXPECT_EQUAL( string( "raw/engine/textures/a.png" ), listSource[0]._sourceID );
    SW_EXPECT_EQUAL( string( ".dds" ), listSource[0]._outputName );
    SW_EXPECT_EQUAL( string( "engine/textures/a.dds" ), rules.makeOutputID( "raw/engine/textures/a.png", ".dds" ).value_or( string{} ) );
    // 깊은 경로 · 대소문자: 가까운 조상부터, 산출물 이름은 원본 줄기 뒤의 나머지다
    listSource.clear();
    rules.collectImportedSources( "Game/X/Materials/People/Hero/eyes.material", listSource );
    SW_REQUIRE_TRUE( listSource.empty() == false );
    SW_EXPECT_EQUAL( string( "raw/game/x/models/people/hero/materials/eyes.glb" ), listSource[0]._sourceID );
    SW_EXPECT_TRUE( std::any_of( listSource.begin(), listSource.end(), []( const AssetImportedSource& source )
    { return source._sourceID == "raw/game/x/models/people/hero.glb" && source._outputName == "/materials/eyes.material"; } ) );
    SW_EXPECT_EQUAL( string( "game/x/materials/people/hero/eyes.material" ), rules.makeOutputID( "RAW/Game/X/Models/People/Hero.glb", "/materials/eyes.material" ).value_or( string{} ) );
    // 모델 폴더 안의 `materials/` 는 산출물 자리가 아니다(형식 폴더 안에 형식 폴더를 두지 않는다)
    listSource.clear();
    rules.collectImportedSources( "game/x/models/people/hero/materials/eyes.material", listSource );
    SW_EXPECT_TRUE( listSource.empty() );
    SW_EXPECT_EQUAL( string( "game/x/materials/people/hero" ), rules.makeFormatFolderID( "game/x/models/people/hero" ) );
    SW_EXPECT_EQUAL( string( "game/x/materials" ), rules.makeFormatFolderID( "game/x/models" ) );
    SW_EXPECT_TRUE( rules.makeFormatFolderID( "game/x/textures/people" ).empty() );
    // 원본 도메인 안은 산출물 자리가 아니다
    listSource.clear();
    rules.collectImportedSources( "raw/engine/textures/a.png", listSource );
    SW_EXPECT_TRUE( listSource.empty() );
    // 원본 폴더 이름은 산출물 자리를 정하지 않는다 — 원본 줄기 그대로다. 원본 도메인 밖 · 그 원본이 내지 않는 접미사는 없음이다
    SW_EXPECT_EQUAL( string( "game/x/rigs/a.mesh" ), rules.makeOutputID( "raw/game/x/rigs/a.glb", ".mesh" ).value_or( string{} ) );
    SW_EXPECT_FALSE( rules.makeOutputID( "engine/textures/a.png", ".dds" ).has_value() );
    SW_EXPECT_FALSE( rules.makeOutputID( "raw/engine/textures/a.png", ".mesh" ).has_value() );
    // 팩 포함 줄(음성)의 원본은 사람이 적는 뿌리에 있고 산출물은 그 곁이다
    SW_EXPECT_EQUAL( string( "game/x/voice/line.visemes.xml" ), rules.makeOutputID( "game/x/voice/line.wav", ".visemes.xml" ).value_or( string{} ) );
    SW_EXPECT_FALSE( rules.makeOutputID( "raw/game/x/voice/line.wav", ".visemes.xml" ).has_value() );
    // 팩 포함 줄은 원본 폴더 밖의 같은 확장자를 원본으로 보지 않는다(임포터 · 런타임 곁 파일 규칙과 같다)
    SW_EXPECT_FALSE( rules.makeOutputID( "game/x/sfx/line.wav", ".visemes.xml" ).has_value() );
    SW_EXPECT_FALSE( rules.makeOutputID( "game/x/voices/line.wav", ".visemes.xml" ).has_value() );
    SW_EXPECT_EQUAL( string( "voice/line.visemes.xml" ), AssetImportedFolder::makePackedOutputID( "Voice/Line.WAV", "voice", ".wav", ".visemes.xml" ) );
    SW_EXPECT_TRUE( AssetImportedFolder::makePackedOutputID( "RAW/x/voice/line.wav", "voice", ".wav", ".visemes.xml" ).empty() );

    const AbsolutePath contentRoot = sw::test::makeScratchPath( "Content" );
    SW_EXPECT_TRUE( AssetIdentityRules::makeSourceDiskPath( contentRoot, "raw/engine/textures/a.png" ) == sw::test::makeScratchPath( "Content/engine/raw/textures/a.png" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::makeSourceDiskPath( contentRoot, "game/x/voice/line.wav" ) == contentRoot.join( "game/hub/resource/x/voice/line.wav" ) );
    SW_EXPECT_TRUE( AssetPaths::joinContentPath( contentRoot, "engine/textures/a.dds" ) == contentRoot.join( "engine/resource/textures/a.dds" ) );
    SW_EXPECT_TRUE( AssetPaths::findContentRoot( sw::test::makeScratchPath( "Content/engine/raw/textures/a.png" ), "raw/engine/textures/a.png" ) == contentRoot );
    SW_EXPECT_TRUE( AssetPaths::findContentRoot( contentRoot.join( "engine/resource/a.xml" ), "engine/a.xml" ) == contentRoot );
}

/** @brief [AssetDatabaseTest] 훑기는 도메인마다 원본 폴더(`raw`)도 함께 본다 — 원본 `.meta` 의 산출물 표가 산출물의 정체성이 된다 */
SW_TEST_CASE( AssetDatabaseTest, ScanReadsTheSourceFolderOfEachDomain )
{
    const AssetIdentityRules rules  = AssetDatabaseTestUtil::makeRules();
    const AbsolutePath       root   = sw::test::makeScratchPath( "Content" );
    const AssetGUID          source = AssetGUID::create();
    const AssetGUID          mesh   = AssetGUID::create();
    SW_REQUIRE_TRUE( FileUtil::writeFile( sw::test::makeScratchPath( "Content/common/raw/models/rock.glb" ), "glb" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sw::test::makeScratchPath( "Content/common/raw/models/rock.glb.meta" ),
                                          AssetMeta::makeText( "raw/common/models/rock.glb", source, {
    },
                                                               { { ".mesh", mesh.toString() } } ) )
                         .has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "common/resource/models/rock.mesh" ), "mesh" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "common/resource/models/rock.skeleton.xml" ), "<Skeleton/>" ).has_value() );
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::scan( root, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_EXPECT_EQUAL( string( "raw/common/models/rock.glb" ), database.findPath( source ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "common/models/rock.mesh" ), database.findPath( mesh ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "common/models/rock.skeleton.xml" ), database.findPath( AssetGUID::fromName( source, ".skeleton.xml" ) ).value_or( string{} ) );
}

/** @brief [AssetScanCacheTest] 막 쓴 파일은 캐시에 두지 않고, 다른 판은 빈 캐시, 깨진 파일은 오류다 */
SW_TEST_CASE( AssetScanCacheTest, KeepsStableRowsOfItsOwnVersion )
{
    const AbsolutePath path = sw::test::makeScratchPath( "cache.bin" );
    const FileStat     stable{ 4u, static_cast<uint64>( FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond ) };
    const FileStat     fresh{ 4u, static_cast<uint64>( FileUtil::getCurrentFileWriteTime() ) };
    {
        AssetScanCache cache{ 1u };
        cache.record( "a.xml", stable, { uint8{ 7 } } );
        cache.record( "b.xml", fresh, { uint8{ 8 } } );
        SW_EXPECT_TRUE( cache.find( "b.xml", fresh ) == nullptr );
        SW_REQUIRE_TRUE( cache.save( path ).has_value() );
    }
    AssetScanCache sameVersion{ 1u };
    SW_REQUIRE_TRUE( sameVersion.load( path ).has_value() );
    const vector<uint8>* pPayload = sameVersion.find( "a.xml", stable );
    SW_REQUIRE_TRUE( pPayload != nullptr );
    SW_EXPECT_TRUE( *pPayload == ( vector<uint8>{ uint8{ 7 } } ) );
    SW_EXPECT_TRUE( sameVersion.find( "a.xml", fresh ) == nullptr );

    AssetScanCache otherVersion{ 2u };
    SW_EXPECT_TRUE( otherVersion.load( path ).has_value() );
    SW_EXPECT_TRUE( otherVersion.find( "a.xml", stable ) == nullptr );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, bytes ).has_value() );
    bytes.back() ^= uint8{ 0xFF };
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() );
    SW_EXPECT_FALSE( sameVersion.load( path ).has_value() );
    SW_EXPECT_TRUE( sameVersion.find( "a.xml", stable ) == nullptr );
}

namespace
{
    struct AssetIdentityCasesTestUtil
    {
        /** @brief 사례 파일의 결함 이름(파이썬 `asset_guid.Issue.kind`)입니다. */
        static const utf8* getKindName( AssetIdentityIssueKind kind )
        {
            switch ( kind )
            {
                case AssetIdentityIssueKind::DuplicateGUID:
                    return "duplicate";
                case AssetIdentityIssueKind::MissingMeta:
                    return "missing-meta";
                case AssetIdentityIssueKind::OrphanMeta:
                    return "orphan-meta";
                case AssetIdentityIssueKind::InvalidMeta:
                    return "invalid-meta";
                case AssetIdentityIssueKind::InvalidRedirect:
                    return "invalid-redirect";
                case AssetIdentityIssueKind::Unreadable:
                    return "unreadable";
            }
            return "";
        }

        /** @brief 결함 하나를 견줄 글(`종류\t에셋 id\t다른 쪽`)로 바꿉니다. */
        static string makeIssueLine( string_view kind, string_view assetID, string_view otherAssetID )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "%#\t%#\t%#", kind, assetID, otherAssetID );
            return string( builder.view() );
        }
    };
} // namespace

/**
 * @brief [AssetDatabaseTest] 공통 사례 파일(`AssetIdentityCases.json`)의 사례마다 파이썬 판정(`Scripts/assets/tests/test_asset_identity_cases.py`)과 같은 결함 · GUID 표를 낸다
 * @details 규칙은 프로젝트 정책(`Config/Dev/AssetIdentity.json`)이다. 두 판정이 갈리면 두 테스트 가운데 하나가 진다 — 사례는 한 파일에만 적는다.
 */
SW_TEST_CASE( AssetDatabaseTest, SharedCasesMatchThePythonTool )
{
    SW_EXPECT_LOG( "AssetRedirect.IdentityRowInvalid" ); // 사례 redirect-table-identity-rows 의 틀린 줄
    const AbsolutePath projectRoot = ProcessRoots::get()._project;
    AssetIdentityRules rules;
    SW_REQUIRE_TRUE( rules.load( projectRoot ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.loadFromFile( projectRoot.join( "Test/Unit/Engine/Data/Asset/AssetIdentityCases.json" ) ) );
    const JSONValue listCase = document.getRoot().get( "_listCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue           testCase = listCase.at( caseIndex );
        const string              caseName = testCase.get( "_name" ).asString();
        const JSONValue           files    = testCase.get( "_listFile" );
        vector<AssetIdentityFile> listFile;
        for ( size_t fileIndex = 0; fileIndex < files.size(); ++fileIndex )
        {
            listFile.push_back( AssetIdentityFile{ files.at( fileIndex ).get( "_assetID" ).asString(), files.at( fileIndex ).get( "_text" ).asString() } );
        }

        vector<AssetIdentityIssue> listIssue;
        const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
        vector<string>             listActual;
        for ( const AssetIdentityIssue& issue : listIssue )
        {
            listActual.push_back( AssetIdentityCasesTestUtil::makeIssueLine( AssetIdentityCasesTestUtil::getKindName( issue._kind ), issue._assetID, issue._otherAssetID ) );
        }
        const JSONValue issues = testCase.get( "_listIssue" );
        vector<string>  listExpected;
        for ( size_t issueIndex = 0; issueIndex < issues.size(); ++issueIndex )
        {
            const JSONValue issue = issues.at( issueIndex );
            listExpected.push_back( AssetIdentityCasesTestUtil::makeIssueLine( issue.get( "_kind" ).asString(), issue.get( "_assetID" ).asString(), issue.get( "_otherAssetID" ).asString() ) );
        }
        VectorUtil::sort( listActual );
        VectorUtil::sort( listExpected );
        SW_EXPECT_TRUE_MSG( listActual == listExpected, caseName.c_str() );

        const JSONValue map = testCase.get( "_mapGUID" );
        SW_EXPECT_TRUE_MSG( database.getCount() == map.size(), caseName.c_str() );
        for ( const string& guidText : map.getMemberNames() )
        {
            const optional<AssetGUID> guid = AssetGUID::tryParse( guidText );
            SW_REQUIRE_TRUE( guid.has_value() );
            SW_EXPECT_TRUE_MSG( StringUtil::equals( database.findPath( *guid ).value_or( string{} ), map.get( guidText ).asString(), TextCase::IgnoreCase ), caseName.c_str() );
        }
    }
}

/** @brief [AssetDatabaseTest] 리다이렉트 표 자리(`AssetRedirect::makeTableID`)가 공통 사례 파일의 `_listRedirectTableCase` 와 같다 — 파이썬 `make_redirect_table_id` 도 같은 사례를 읽는다 */
SW_TEST_CASE( AssetDatabaseTest, RedirectTableIDMatchesThePythonTool )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( document.loadFromFile( ProcessRoots::get()._project.join( "Test/Unit/Engine/Data/Asset/AssetIdentityCases.json" ) ) );
    const JSONValue listCase = document.getRoot().get( "_listRedirectTableCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const string assetID = listCase.at( caseIndex ).get( "_assetID" ).asString();
        SW_EXPECT_TRUE_MSG( AssetRedirect::makeTableID( assetID ) == listCase.at( caseIndex ).get( "_tableID" ).asString(), assetID );
    }
}

/** @brief [AssetDatabaseTest] 원본 → 산출물 짝짓기(`matchImportedOutputs`) — 가까운 원본(같은 줄기 · 줄기 폴더 아래)이 짝이고, 목록에 원본이 없거나 그 원본이 내지 않는 접미사면 짝이 없다 */
SW_TEST_CASE( AssetDatabaseTest, ImportedOutputsMatchTheirSource )
{
    const AssetIdentityRules rules = AssetDatabaseTestUtil::makeRules();
    const vector<string>     listSourceID{ "raw/x/models/crate.glb", "RAW/x/textures/brick.png", "common/voice/hello.wav" };
    const vector<string>     listOutputID{
        "x/models/crate.mesh",
        "x/materials/crate/wood.material",
        "x/textures/brick.dds",
        "common/voice/hello.visemes.xml",
        "x/models/barrel.mesh",  // 원본이 목록에 없다
        "x/textures/brick.mesh", // 텍스처 원본이 내지 않는 접미사다
    };
    vector<size_t> listSourceIndex;
    rules.matchImportedOutputs( listSourceID, listOutputID, listSourceIndex );
    SW_REQUIRE_EQUAL( listOutputID.size(), listSourceIndex.size() );
    SW_EXPECT_EQUAL( size_t{ 0 }, listSourceIndex[0] );
    SW_EXPECT_EQUAL( size_t{ 0 }, listSourceIndex[1] );
    SW_EXPECT_EQUAL( size_t{ 1 }, listSourceIndex[2] );
    SW_EXPECT_EQUAL( size_t{ 2 }, listSourceIndex[3] );
    SW_EXPECT_EQUAL( AssetIdentityRules::kNoImportedSource, listSourceIndex[4] );
    SW_EXPECT_EQUAL( AssetIdentityRules::kNoImportedSource, listSourceIndex[5] );
}

SW_TEST_FILE_END()
