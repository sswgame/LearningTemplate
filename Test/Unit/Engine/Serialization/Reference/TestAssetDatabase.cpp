#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetScanCache.h"
#include "Engine/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    struct AssetDatabaseTestUtil
    {
        static AssetIdentityRules makeRules()
        {
            AssetIdentityRules rules;
            rules._listHeaderSuffix   = { ".xml", ".material" };
            rules._listSkipPattern    = { "*/golden/*", "*.md" };
            rules._listPackDomain     = { "game", "dlc" };
            rules._listImportedFolder = {
                AssetImportedFolder{  "models", { ".glb", ".vrm" }, { ".mesh", ".material", ".skeleton.xml" },  true},
                AssetImportedFolder{"textures",         { ".png" },                                { ".dds" }, false},
                AssetImportedFolder{   "voice", { ".wav", ".ogg" },                        { ".visemes.xml" }, false, true},
            };
            return rules;
        }

        static string makeHeaderText( const AssetGUID& guid ) { return AssetGUIDHeader::write( "<Prefab formatVersion=\"0\"/>\n", guid ).value(); }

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
 */
SW_TEST_CASE( AssetDatabaseTest, PackedSourceFolderKeepsOnlySourceFiles )
{
    const AssetImportedFolder models{ "models", { ".glb" }, { ".mesh" }, true };
    SW_EXPECT_FALSE( models.isExcludedFromPack( "rock.glb" ) );
    const AssetImportedFolder voice{ "voice", { ".wav", ".ogg" }, { ".visemes.xml" }, false, true };
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "line.wav" ) );
    SW_EXPECT_FALSE( voice.isExcludedFromPack( "LINE.OGG" ) ); // 대소문자 무시(`isImportSource` 와 같다)
    SW_EXPECT_TRUE( voice.isExcludedFromPack( "import.stamp" ) );
    SW_EXPECT_TRUE( voice.isExcludedFromPack( "line.visemes.xml" ) );
}

SW_TEST_CASE( AssetDatabaseTest, ClassifiesByRuleTable )
{
    const AssetIdentityRules rules = AssetDatabaseTestUtil::makeRules();
    SW_EXPECT_TRUE( rules.classify( "common/prefabs/bow.prefab.xml" ) == AssetIdentityKind::Header );
    SW_EXPECT_TRUE( rules.classify( "engine/materials/grass.material" ) == AssetIdentityKind::Header );
    SW_EXPECT_TRUE( rules.classify( "common/audio/hit.ogg" ) == AssetIdentityKind::Source );
    SW_EXPECT_TRUE( rules.classify( "common/audio/hit.ogg.meta" ) == AssetIdentityKind::Sidecar );
    SW_EXPECT_TRUE( rules.classify( "game/playground/automation/golden/a.dx11.ppm" ) == AssetIdentityKind::Skipped );
    SW_EXPECT_TRUE( rules.classify( "common/credits.md" ) == AssetIdentityKind::Skipped );
    SW_EXPECT_TRUE( rules.classify( "imported/common/models/bow.prefab.xml" ) == AssetIdentityKind::Derived ); // 파생 뿌리는 접미사와 상관없이 산출물이다
    SW_EXPECT_TRUE( rules.classify( "scratch/imported/x/models/a.mesh" ) == AssetIdentityKind::Derived );
    SW_EXPECT_TRUE( rules.classify( "imported/game/x/automation/golden/a.dx11.ppm" ) == AssetIdentityKind::Skipped );
}

/**
 * @brief [AssetDatabaseTest] 파생인지는 id 도메인(`imported/`) 하나로 가른다 — 폴더 이름(`models` · `textures`)은 보지 않는다
 * @details 옛 배치(산출물이 `Content/<x>/models/` 에 섞인 자리)에서 바뀌는 판정을 이 사례가 고정한다. 그 자리의 손 글(`.mirrortable.xml`)은 사람이 적는 에셋이 되고
 *          옛 산출물 자리는 더 이상 산출물이 아니다(옮기기는 L7 의 일괄 이전).
 */
SW_TEST_CASE( AssetDatabaseTest, DerivedIsDecidedByTheIDDomainOnly )
{
    SW_EXPECT_TRUE( AssetIdentityRules::isUnderDerivedFolder( "imported/common/models/barrel.mesh" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::isUnderDerivedFolder( "Imported/game/x/data/head.facial.xml" ) ); // 도메인 이름은 대소문자 무시, 폴더 이름은 보지 않는다
    SW_EXPECT_TRUE( AssetIdentityRules::isUnderDerivedFolder( "scratch/imported/x/a.mesh" ) );
    SW_EXPECT_FALSE( AssetIdentityRules::isUnderDerivedFolder( "common/models/barrel.mesh" ) ); // 옛 산출물 자리
    SW_EXPECT_FALSE( AssetIdentityRules::isUnderDerivedFolder( "game/x/models/head/head.mirrortable.xml" ) );
    SW_EXPECT_FALSE( AssetIdentityRules::isUnderDerivedFolder( "raw/common/models/barrel.glb" ) );
    SW_EXPECT_FALSE( AssetIdentityRules::isUnderDerivedFolder( "importedx/a.mesh" ) );
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "imported" ) == ContentRootKind::Derived ); // 뿌리 폴더 자신
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "raw/common/models/a.glb" ) == ContentRootKind::Source );
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "scratch/raw/x/a.glb" ) == ContentRootKind::Source );
    SW_EXPECT_TRUE( AssetPaths::findRootKind( "common/models/a.mesh" ) == ContentRootKind::Authored );
}

/** @brief [AssetDatabaseTest] 산출물은 원본이 속한 팩에 전체 id 로 담기고, 팩 색인의 경로에서 같은 id 로 되돌아온다 */
SW_TEST_CASE( AssetDatabaseTest, DerivedOutputsRideTheirSourcePack )
{
    SW_EXPECT_EQUAL( string( "maps/a.scene.xml" ), AssetPaths::makePathInPack( "game/x", "game/x/maps/a.scene.xml" ) );
    SW_EXPECT_EQUAL( string( "imported/game/x/models/a.mesh" ), AssetPaths::makePathInPack( "game/x", "imported/game/x/models/a.mesh" ) );
    SW_EXPECT_TRUE( AssetPaths::makePathInPack( "game/y", "imported/game/x/models/a.mesh" ).empty() ); // 다른 팩의 산출물
    SW_EXPECT_TRUE( AssetPaths::makePathInPack( "common", "engine/textures/a.dds" ).empty() );
    SW_EXPECT_EQUAL( string( "game/x/maps/a.scene.xml" ), AssetPaths::makePackedAssetID( "game/x", "maps/a.scene.xml" ) );
    SW_EXPECT_EQUAL( string( "imported/game/x/models/a.mesh" ), AssetPaths::makePackedAssetID( "game/x", "imported/game/x/models/a.mesh" ) );
}

SW_TEST_CASE( AssetDatabaseTest, IndexesHeadersAndSidecarsBothWays )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 prefab = AssetGUID::create();
    const AssetGUID                 sound  = AssetGUID::create();
    const vector<AssetIdentityFile> listFile{
        { "common/prefabs/bow.prefab.xml", AssetDatabaseTestUtil::makeHeaderText( prefab ) },
        { "common/audio/hit.ogg", {} },
        { "common/audio/hit.ogg.meta", AssetMeta::makeText( "common/audio/hit.ogg", sound ) },
        { "common/credits.md", {} },
    };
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
 * @brief [AssetDatabaseTest] 임포트 산출물(파생 뿌리)은 원본 `.meta` 표의 줄을 갖는다 — 원본을 옮겨도 산출물의 GUID 는 그대로고, 원본 곁 자리의 손 파일(머리)은 자기 정체성, 원본 없는 공유 결과는 줄이 없다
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
        const vector<AssetIdentityFile> listFile{
            { makeID( "raw/", ".glb" ), {} },
            { makeID( "raw/", ".glb.meta" ), AssetMeta::makeText( makeID( "raw/", ".glb" ), source, {}, listOutput ) },
            { makeID( "imported/", ".mesh" ), {} },
            { makeID( "imported/", "/materials/mi_eyes.material" ), "<MaterialDef/>" },
            { makeID( "", "/mirrors.xml" ), AssetDatabaseTestUtil::makeHeaderText( mirror ) },
            { "imported/common/models/_shared/materials/00ff.material", "<MaterialDef/>" },
        };
        return AssetDatabase::build( listFile, rules, outListIssue );
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = scan( "kaykit/knight", listIssue );
    const AssetDatabase        moved    = scan( "people/hero", listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_EXPECT_EQUAL( size_t{ 4 }, database.getCount() ); // 원본 · 산출물 둘 · 손으로 적은 표
    SW_EXPECT_EQUAL( string( "imported/common/models/kaykit/knight.mesh" ), database.findPath( mesh ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "imported/common/models/kaykit/knight/materials/mi_eyes.material" ), database.findPath( eyes ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "imported/common/models/people/hero.mesh" ), moved.findPath( mesh ).value_or( string{} ) );
    SW_EXPECT_FALSE( database.findPath( AssetGUID::fromName( source, ".mesh" ) ).has_value() ); // 이름에서 짐작하지 않는다
    SW_EXPECT_EQUAL( string( "common/models/kaykit/knight/mirrors.xml" ), database.findPath( mirror ).value_or( string{} ) );
    SW_EXPECT_FALSE( database.findGUID( "imported/common/models/_shared/materials/00ff.material" ).has_value() );
}

/**
 * @brief [AssetDatabaseTest] 산출물 자리를 옛 배치(`common/models/…`)에서 파생 뿌리(`imported/common/models/…`)로 옮겨도 표에 없는 산출물의 GUID(`fromName( 원본, 이름 )`)는 같다
 * @details 옛 배치의 같은 파일은 이제 사람이 적는 에셋이라 `.meta` 없음 결함이 된다 — L7 이전 전에 무엇이 바뀌는지를 고정한다. 음성 대조: 자리를 GUID 에 섞으면 GUID 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, OutputGUIDDoesNotDependOnItsRoot )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 source = AssetGUID::create();
    const vector<AssetIdentityFile> listFile{
        { "raw/common/models/kaykit/knight.glb", {} },
        { "raw/common/models/kaykit/knight.glb.meta", AssetMeta::makeText( "raw/common/models/kaykit/knight.glb", source ) },
        { "imported/common/models/kaykit/knight.mesh", {} },
        { "common/models/kaykit/knight.mesh", {} }, // 옛 배치의 산출물
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    const optional<AssetGUID>  mesh     = database.findGUID( "imported/common/models/kaykit/knight.mesh" );
    SW_REQUIRE_TRUE( mesh.has_value() );
    SW_EXPECT_TRUE( *mesh == AssetGUID::fromName( source, ".mesh" ) );
    SW_EXPECT_EQUAL( string( "imported/common/models/kaykit/knight.mesh" ), rules.makeOutputID( "raw/common/models/kaykit/knight.glb", ".mesh" ).value_or( string{} ) );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::MissingMeta, "common/models/kaykit/knight.mesh" ) );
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
    const AssetIndexLayer      layer =
        AssetDatabase::build( vector<AssetIdentityFile>{
                                  { "common/redirects.xml", AssetGUIDHeader::write( table.view(), AssetGUID::create() ).value() }
    },
                              rules, listIssue )
            .makeIndexLayer( "test" );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, layer._listRedirect.size() );
    SW_EXPECT_TRUE( layer._listRedirect[0]._from == from && layer._listRedirect[0]._to == to );

    SW_EXPECT_LOG( "AssetRedirect.IdentityRowInvalid" );
    (void)AssetDatabase::build( vector<AssetIdentityFile>{
                                    { "game/x/redirects.xml", AssetGUIDHeader::write( "<Redirects><IdentityRedirect from=\"x\" to=\"y\"/></Redirects>", AssetGUID::create() ).value() }
    },
                                rules, listIssue );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::InvalidRedirect, "game/x/redirects.xml" ) );
}

/**
 * @brief [AssetDatabaseTest] 원본 `.meta` 의 산출물 표에 없는 산출물(새 산출물 종류 · 표를 쓰지 않은 자동 실행의 임포트)은 임포트가 그 줄에 적을 GUID(원본 GUID + 이름)로 오른다
 * @details 음성 대조: 색인이 줄 없는 산출물을 결함으로 두면 결함 없음 단언과 GUID 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, OutputMissingFromTheTableReadsTheDerivedIdentity )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 source = AssetGUID::create();
    const vector<AssetImportOutput> listOutput{
        { ".mesh", AssetGUID::create().toString() }
    };
    const vector<AssetIdentityFile> listFile{
        { "raw/common/models/tree.glb", {} },
        { "raw/common/models/tree.glb.meta", AssetMeta::makeText( "raw/common/models/tree.glb", source, {}, listOutput ) },
        { "imported/common/models/tree.mesh", {} },
        { "imported/common/models/tree.skeleton.xml", {} }, // 표에 없다
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    const optional<AssetGUID> skeleton = database.findGUID( "imported/common/models/tree.skeleton.xml" );
    SW_REQUIRE_TRUE( skeleton.has_value() );
    SW_EXPECT_TRUE( *skeleton == AssetGUID::fromName( source, ".skeleton.xml" ) );
    const optional<AssetGUID> mesh = database.findGUID( "imported/common/models/tree.mesh" );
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
    const AbsolutePath       sourceMeta = sw::test::makeScratchPath( "Content_Raw/common/models/stone.glb.meta" );
    const AbsolutePath       skeleton   = sw::test::makeScratchPath( "Derived/Imported/common/models/stone.skeleton.xml" );
    const string             metaText   = AssetMeta::makeText( "raw/common/models/stone.glb", source, {
    },
                                                               { { ".mesh", AssetGUID::create().toString() } } );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourceMeta, metaText ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( skeleton, "<Skeleton/>" ).has_value() );
    const optional<AssetGUID> guid = rules.readIdentity( skeleton, "imported/common/models/stone.skeleton.xml" );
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
    const AbsolutePath       sourceMeta = sw::test::makeScratchPath( "Content_Raw/common/models/rock.glb.meta" );
    const AbsolutePath       mesh       = sw::test::makeScratchPath( "Derived/Imported/common/models/rock.mesh" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourceMeta, AssetMeta::makeText( "raw/common/models/rock.glb", source, {
    },
                                                                           { { ".mesh", meshGUID.toString() } } ) )
                         .has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( mesh, "mesh" ).has_value() );
    const optional<AssetGUID> guid = rules.readIdentity( mesh, "imported/common/models/rock.mesh" );
    SW_REQUIRE_TRUE( guid.has_value() );
    SW_EXPECT_TRUE( *guid == meshGUID );
    SW_EXPECT_FALSE( rules.readIdentity( mesh, "imported/common/models/gone.mesh" ).has_value() );
    SW_EXPECT_FALSE( rules.readIdentity( mesh, "common/models/rock.mesh" ).has_value() ); // 옛 배치의 id 는 사람이 적는 원본이라 곁 `.meta` 가 없으면 정체성이 없다
    SW_EXPECT_TRUE( AssetPaths::findContentRoot( mesh, "imported/common/models/rock.mesh" ) == sw::test::makeScratchPath( "Content" ) );
}

SW_TEST_CASE( AssetDatabaseTest, ReportsBrokenPairsAndCopiesWithoutGuessing )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 shared = AssetGUID::create();
    const vector<AssetIdentityFile> listFile{
        { "common/prefabs/a.prefab.xml", AssetDatabaseTestUtil::makeHeaderText( shared ) },
        { "common/prefabs/b.prefab.xml", AssetDatabaseTestUtil::makeHeaderText( shared ) }, // 복사본
        { "common/prefabs/c.prefab.xml", "<Prefab/>" }, // 머리 없음
        { "common/audio/lonely.ogg", {} }, // .meta 없음
        { "common/audio/moved.ogg.meta", AssetMeta::makeText( "common/audio/moved.ogg", AssetGUID::create() ) }, // 원본만 옮겼다
        { "common/audio/wrong.ogg", {} },
        { "common/audio/wrong.ogg.meta", AssetMeta::makeText( "common/audio/other.ogg", AssetGUID::create() ) }, // 다른 원본을 적었다
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::DuplicateGUID, "common/prefabs/b.prefab.xml" ) );
    SW_EXPECT_TRUE( AssetDatabaseTestUtil::hasIssue( listIssue, AssetIdentityIssueKind::MissingHeader, "common/prefabs/c.prefab.xml" ) );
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
    SW_REQUIRE_TRUE( FileUtil::writeFile( prefabAbs, AssetDatabaseTestUtil::makeHeaderText( original ) ).has_value() ); // 베낀 글 — 원본의 머리를 든다
    SW_REQUIRE_TRUE( FileUtil::writeFile( soundAbs, "ogg" ).has_value() );

    // 복사본은 새 에셋이다 — 머리는 새 GUID, 원본에는 새 .meta
    SW_REQUIRE_TRUE( rules.assignNewIdentity( prefabAbs, "a/copy.prefab.xml" ) );
    SW_REQUIRE_TRUE( rules.assignNewIdentity( soundAbs, "a/copy.ogg" ) );
    string prefabText;
    string metaText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( prefabAbs, prefabText ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( soundAbs ), metaText ).has_value() );
    const AssetGUIDHeader copied = AssetGUIDHeader::read( prefabText );
    SW_REQUIRE_TRUE( copied._state == AssetGUIDHeaderState::Found );
    SW_EXPECT_TRUE( *copied._guid != original );
    AssetMeta                 meta;
    const optional<AssetGUID> soundGUID = meta.parseXML( metaText, "copy.ogg.meta" );
    SW_REQUIRE_TRUE( soundGUID.has_value() );

    // 내용 바꾸기는 GUID 를 지킨다 — 새 글에 머리가 없어도, 원본은 .meta 를 건드리지 않는다
    SW_REQUIRE_TRUE( FileUtil::writeFile( newTextAbs, "<Prefab formatVersion=\"0\" name=\"New\"/>\n" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( newBytes, "new ogg" ).has_value() );
    SW_REQUIRE_TRUE( rules.replaceContentKeepingIdentity( prefabAbs, "a/copy.prefab.xml", newTextAbs ) );
    SW_REQUIRE_TRUE( rules.replaceContentKeepingIdentity( soundAbs, "a/copy.ogg", newBytes ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( prefabAbs, prefabText ).has_value() );
    SW_EXPECT_TRUE( *AssetGUIDHeader::read( prefabText )._guid == *copied._guid );
    SW_EXPECT_TRUE( StringUtil::contains( prefabText, "name=\"New\"" ) );
    string soundText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( soundAbs, soundText ).has_value() );
    SW_EXPECT_EQUAL( string( "new ogg" ), soundText );
    string metaAfter;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( soundAbs ), metaAfter ).has_value() );
    SW_EXPECT_EQUAL( metaText, metaAfter );
}

SW_TEST_CASE( AssetDatabaseTest, WriteHeaderTextGivesNewFileIdentityAndKeepsIt )
{
    const AssetIdentityRules rules       = AssetDatabaseTestUtil::makeRules();
    const AbsolutePath       materialAbs = sw::test::makeScratchPath( "written.material" );
    const AbsolutePath       shaderAbs   = sw::test::makeScratchPath( "written.hlsl" );
    (void)FileUtil::tryRemoveFile( materialAbs ); // 앞선 실행이 남긴 파일이 있어도 새 파일부터 본다
    (void)FileUtil::tryRemoveFile( shaderAbs );
    const string_view firstText  = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<MaterialDef formatVersion=\"0\" name=\"A\"/>\n";
    const string_view secondText = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<MaterialDef formatVersion=\"0\" name=\"B\"/>\n";

    // 새 파일: 머리 자리의 글은 새 GUID 를 받고, 머리 자리가 아닌 파일(.hlsl)은 글 그대로다
    bool bWritten = false;
    SW_REQUIRE_TRUE( rules.writeHeaderText( materialAbs, "a/written.material", firstText, &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    SW_REQUIRE_TRUE( rules.writeHeaderText( shaderAbs, "a/written.hlsl", "float4 f;\n", &bWritten ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( shaderAbs, text ).has_value() );
    SW_EXPECT_EQUAL( string( "float4 f;\n" ), text );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( materialAbs, text ).has_value() );
    const AssetGUIDHeader first = AssetGUIDHeader::read( text );
    SW_REQUIRE_TRUE( first._state == AssetGUIDHeaderState::Found );

    // 있던 파일: 머리 없이 다시 만든 글도 있던 GUID 를 지킨다
    SW_REQUIRE_TRUE( rules.writeHeaderText( materialAbs, "a/written.material", secondText, &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( materialAbs, text ).has_value() );
    SW_EXPECT_TRUE( AssetGUIDHeader::read( text )._guid == first._guid );
    SW_EXPECT_TRUE( StringUtil::contains( text, "name=\"B\"" ) );

    // 줄 끝만 다른 같은 내용(체크아웃이 CRLF 로 바꾼 파일)은 쓰지 않는다
    const string_view secondTextCRLF = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<MaterialDef formatVersion=\"0\" name=\"B\"/>\r\n";
    SW_REQUIRE_TRUE( FileUtil::writeFile( materialAbs, AssetGUIDHeader::write( secondTextCRLF, *first._guid ).value() ).has_value() );
    SW_REQUIRE_TRUE( rules.writeHeaderText( materialAbs, "a/written.material", secondText, &bWritten ) );
    SW_EXPECT_FALSE( bWritten );
}

/**
 * @brief [AssetDatabaseTest] 파생 뿌리에 쓰는 글은 머리를 받지 않고, 앞선 저장이 남긴 머리도 지운다. 정체성은 원본 `.meta` 의 산출물 표 줄이다
 * @details 음성 대조: 저장 입구가 새 파일에 GUID 를 주면 립싱크 임포트의 `.visemes.xml` 이 머리를 받아, 표 줄과 함께 한 에셋 id 에 GUID 가 둘이 된다.
 */
SW_TEST_CASE( AssetDatabaseTest, WriteHeaderTextLeavesImportOutputsWithoutIdentity )
{
    const AssetIdentityRules rules     = AssetDatabaseTestUtil::makeRules();
    const string_view        outputID  = "imported/common/models/tree.skeleton.xml";
    const AbsolutePath       outputAbs = sw::test::makeScratchPath( outputID );
    (void)FileUtil::tryRemoveFile( outputAbs );
    bool bWritten = false;
    SW_REQUIRE_TRUE( rules.writeHeaderText( outputAbs, outputID, "<Skeleton/>\n", &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( outputAbs, text ).has_value() );
    SW_EXPECT_TRUE( AssetGUIDHeader::read( text )._state == AssetGUIDHeaderState::Missing );

    SW_REQUIRE_TRUE( FileUtil::writeFile( outputAbs, AssetGUIDHeader::write( "<Skeleton/>\n", AssetGUID::create() ).value() ).has_value() );
    SW_REQUIRE_TRUE( rules.writeHeaderText( outputAbs, outputID, "<Skeleton/>\n", &bWritten ) );
    SW_EXPECT_TRUE( bWritten );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( outputAbs, text ).has_value() );
    SW_EXPECT_TRUE( AssetGUIDHeader::read( text )._state == AssetGUIDHeaderState::Missing );
}

/**
 * @brief [AssetDatabaseTest] 파생 뿌리의 산출물 파일에 남은 머리는 보지 않는다 — 원본 `.meta` 의 표 줄 하나만 그 에셋 id 를 색인 층에 넣는다
 * @details 음성 대조: 두 길을 모두 올리면 층에 같은 id 가 두 번 들어 `AssetIndex::merge` 가 지고 엔진 기동이 멈춘다(`testline.visemes.xml` 머리 + `testline.wav.meta` 표 줄).
 */
SW_TEST_CASE( AssetDatabaseTest, OutputHeaderDoesNotRepeatTheTableRowInTheLayer )
{
    const AssetIdentityRules        rules  = AssetDatabaseTestUtil::makeRules();
    const AssetGUID                 source = AssetGUID::create();
    const AssetGUID                 row    = AssetGUID::create();
    const AssetGUID                 header = AssetGUID::create();
    const vector<AssetImportOutput> listOutput{
        { ".skeleton.xml", row.toString() }
    };
    const vector<AssetIdentityFile> listFile{
        { "imported/common/models/tree.skeleton.xml", AssetGUIDHeader::write( "<Skeleton/>\n", header ).value() },
        { "raw/common/models/tree.glb", {} },
        { "raw/common/models/tree.glb.meta", AssetMeta::makeText( "raw/common/models/tree.glb", source, {}, listOutput ) },
    };
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::build( listFile, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    const optional<AssetGUID> guid = database.findGUID( "imported/common/models/tree.skeleton.xml" );
    SW_REQUIRE_TRUE( guid.has_value() );
    SW_EXPECT_TRUE( *guid == row );
    SW_EXPECT_FALSE( database.findPath( header ).has_value() );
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
 * @brief [AssetMetaTest] 쓴 서술이 저장소의 정규형(`Scripts/lint/asset_guid.py` make_meta_text — 끝 줄바꿈 없음)과 바이트로 같다
 * @details 변이: 직렬화기의 끝 줄바꿈을 남기면 인스펙터가 예외를 지운 서술이 원본과 한 바이트 달라 editor.importsettings 의 왕복이 졌다.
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
    SW_EXPECT_TRUE( stored->isStored() );
    SW_EXPECT_EQUAL( string( "horse.glb" ), stored->_name );
    SW_EXPECT_EQUAL( storedText, stored->toText() );
    const optional<AssetSourceAddress> beside = AssetSourceAddress::tryParse( "horse.glb" );
    SW_REQUIRE_TRUE( beside.has_value() );
    SW_EXPECT_FALSE( beside->isStored() );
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
    SW_REQUIRE_TRUE( AssetMeta::saveBeside( modelAbs, guid, {}, listRemap ) );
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
    const AbsolutePath       prefabPath = root.join( "common/prefabs/bow.prefab.xml" );
    const AbsolutePath       gonePath   = root.join( "common/prefabs/gone.prefab.xml" );
    const AssetGUID          first      = AssetGUID::create();
    const AssetGUID          second     = AssetGUID::create();
    const AssetGUID          gone       = AssetGUID::create();
    const int64              stable     = FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond;
    const auto               write      = []( const AbsolutePath& path, const AssetGUID& guid, int64 ticks )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( path, AssetDatabaseTestUtil::makeHeaderText( guid ) ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( path, ticks ).has_value() );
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
    const AssetDatabase cached = scan();
    SW_EXPECT_EQUAL( size_t{ 1 }, cached.getCount() );
    SW_EXPECT_TRUE( cached.findPath( first ).has_value() );

    write( prefabPath, second, stable + FileUtil::kFileTimeTicksPerSecond );
    SW_EXPECT_TRUE( scan().findPath( second ).has_value() );
}

/**
 * @brief [AssetDatabaseTest] 산출물 ↔ 원본 자리 규칙 — 원본(`raw/`)과 산출물(`imported/`)은 같은 콘텐츠 경로다. 도메인 뿌리 바로 아래 · 깊은 경로 · 대소문자 · 짝 없는 원본 · 장부 자리를 본다
 * @details 음성 대조: 원본 후보에 `raw/` 를 붙이지 않거나, 원본 도메인 id 를 산출물 자리로 보거나, 대소문자를 가리거나, 폴더 이름으로 산출물을 고르면 단언이 진다.
 */
SW_TEST_CASE( AssetDatabaseTest, ImportSourceSitsAtTheSameRelativePathInTheSourceDomain )
{
    const AssetIdentityRules rules = AssetDatabaseTestUtil::makeRules();
    SW_EXPECT_EQUAL( string( "raw/engine/textures/ui/a.png" ), AssetIdentityRules::makeImportSourceID( "Engine/Textures/UI/a.png" ) );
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

    SW_EXPECT_EQUAL( string( "imported/engine/textures/a.dds" ), AssetIdentityRules::makeImportedID( "Engine/Textures/a.dds" ) );
    SW_EXPECT_EQUAL( string( "scratch/imported/x/a.dds" ), AssetIdentityRules::makeImportedID( "scratch/x/a.dds" ) );
    SW_EXPECT_EQUAL( string( "engine/textures/a.dds" ), AssetIdentityRules::findImportedContentID( "imported/engine/textures/a.dds" ) );
    SW_EXPECT_EQUAL( string( "scratch/x/a.dds" ), AssetIdentityRules::findImportedContentID( "scratch/imported/x/a.dds" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::findImportedContentID( "raw/engine/textures/a.png" ).empty() );
    // 임포트 장부는 원본 폴더의 콘텐츠 경로 그대로 파생 뿌리에 둔다
    SW_EXPECT_EQUAL( string( "imported/common/models/import.stamp" ), AssetIdentityRules::makeImportDigestID( "raw/common/models", "import.stamp" ) );
    SW_EXPECT_EQUAL( string( "imported/game/x/voice/import.stamp" ), AssetIdentityRules::makeImportDigestID( "game/x/voice", "import.stamp" ) );
    SW_EXPECT_EQUAL( string( "scratch/imported/x/models/import.stamp" ), AssetIdentityRules::makeImportDigestID( "scratch/raw/x/models", "import.stamp" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::makeImportDigestID( "imported/common/models", "import.stamp" ).empty() );

    // 도메인 뿌리 바로 아래의 산출물: 가까운 줄기가 먼저다
    vector<AssetImportedSource> listSource;
    rules.collectImportedSources( "imported/engine/textures/a.dds", listSource );
    SW_REQUIRE_TRUE( listSource.empty() == false );
    SW_EXPECT_EQUAL( string( "raw/engine/textures/a.png" ), listSource[0]._sourceID );
    SW_EXPECT_EQUAL( string( ".dds" ), listSource[0]._outputName );
    SW_EXPECT_EQUAL( string( "imported/engine/textures/a.dds" ), rules.makeOutputID( "raw/engine/textures/a.png", ".dds" ).value_or( string{} ) );
    // 깊은 경로 · 대소문자: 가까운 조상부터, 산출물 이름은 원본 줄기 뒤의 나머지다
    listSource.clear();
    rules.collectImportedSources( "Imported/Game/X/Models/People/Hero/materials/eyes.material", listSource );
    SW_REQUIRE_TRUE( listSource.empty() == false );
    SW_EXPECT_EQUAL( string( "raw/game/x/models/people/hero/materials/eyes.glb" ), listSource[0]._sourceID );
    SW_EXPECT_TRUE( std::any_of( listSource.begin(), listSource.end(), []( const AssetImportedSource& source )
    { return source._sourceID == "raw/game/x/models/people/hero.glb" && source._outputName == "/materials/eyes.material"; } ) );
    SW_EXPECT_EQUAL( string( "imported/game/x/models/people/hero/materials/eyes.material" ), rules.makeOutputID( "RAW/Game/X/Models/People/Hero.glb", "/materials/eyes.material" ).value_or( string{} ) );
    // 파생 뿌리 밖(원본 도메인 · 옛 배치의 산출물 자리)은 산출물 자리가 아니다
    listSource.clear();
    rules.collectImportedSources( "raw/engine/textures/a.png", listSource );
    rules.collectImportedSources( "engine/textures/a.dds", listSource );
    SW_EXPECT_TRUE( listSource.empty() );
    // 원본 폴더 이름은 산출물 자리를 정하지 않는다 — 원본 줄기 그대로다. 원본 도메인 밖 · 그 원본이 내지 않는 접미사는 없음이다
    SW_EXPECT_EQUAL( string( "imported/game/x/rigs/a.mesh" ), rules.makeOutputID( "raw/game/x/rigs/a.glb", ".mesh" ).value_or( string{} ) );
    SW_EXPECT_FALSE( rules.makeOutputID( "engine/textures/a.png", ".dds" ).has_value() );
    SW_EXPECT_FALSE( rules.makeOutputID( "raw/engine/textures/a.png", ".mesh" ).has_value() );
    // 팩 포함 줄(음성)의 원본은 사람이 적는 뿌리에 있고 산출물은 그 콘텐츠 경로의 파생 뿌리다
    SW_EXPECT_EQUAL( string( "imported/game/x/voice/line.visemes.xml" ), rules.makeOutputID( "game/x/voice/line.wav", ".visemes.xml" ).value_or( string{} ) );
    SW_EXPECT_FALSE( rules.makeOutputID( "raw/game/x/voice/line.wav", ".visemes.xml" ).has_value() );

    const AbsolutePath contentRoot = sw::test::makeScratchPath( "Content" );
    SW_EXPECT_TRUE( AssetIdentityRules::makeImportSourceRoot( contentRoot ) == sw::test::makeScratchPath( "Content_Raw" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::makeSourceDiskPath( contentRoot, "raw/engine/textures/a.png" ) == sw::test::makeScratchPath( "Content_Raw/engine/textures/a.png" ) );
    SW_EXPECT_TRUE( AssetIdentityRules::makeSourceDiskPath( contentRoot, "game/x/voice/line.wav" ) == contentRoot.join( "game/x/voice/line.wav" ) );
    SW_EXPECT_TRUE( AssetPaths::joinContentPath( contentRoot, "imported/engine/textures/a.dds" ) == sw::test::makeScratchPath( "Derived/Imported/engine/textures/a.dds" ) );
    SW_EXPECT_TRUE( AssetPaths::findContentRoot( sw::test::makeScratchPath( "Content_Raw/engine/textures/a.png" ), "raw/engine/textures/a.png" ) == contentRoot );
    SW_EXPECT_TRUE( AssetPaths::findContentRoot( contentRoot.join( "engine/a.xml" ), "engine/a.xml" ) == contentRoot );
}

/** @brief [AssetDatabaseTest] 훑기는 이웃 원본 · 파생 뿌리(`Content_Raw` · `Derived/Imported`)를 그 도메인 id 로 함께 본다 — 원본 `.meta` 의 산출물 표가 파생 뿌리 산출물의 정체성이 된다 */
SW_TEST_CASE( AssetDatabaseTest, ScanReadsTheSourceTreeBesideTheContentRoot )
{
    const AssetIdentityRules rules  = AssetDatabaseTestUtil::makeRules();
    const AbsolutePath       root   = sw::test::makeScratchPath( "Content" );
    const AssetGUID          source = AssetGUID::create();
    const AssetGUID          mesh   = AssetGUID::create();
    SW_REQUIRE_TRUE( FileUtil::writeFile( sw::test::makeScratchPath( "Content_Raw/common/models/rock.glb" ), "glb" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sw::test::makeScratchPath( "Content_Raw/common/models/rock.glb.meta" ),
                                          AssetMeta::makeText( "raw/common/models/rock.glb", source, {}, { { ".mesh", mesh.toString() } } ) )
                         .has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sw::test::makeScratchPath( "Derived/Imported/common/models/rock.mesh" ), "mesh" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sw::test::makeScratchPath( "Derived/Imported/common/models/rock.skeleton.xml" ), "<Skeleton/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    vector<AssetIdentityIssue> listIssue;
    const AssetDatabase        database = AssetDatabase::scan( root, rules, listIssue );
    SW_EXPECT_TRUE( listIssue.empty() );
    SW_EXPECT_EQUAL( string( "raw/common/models/rock.glb" ), database.findPath( source ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "imported/common/models/rock.mesh" ), database.findPath( mesh ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "imported/common/models/rock.skeleton.xml" ), database.findPath( AssetGUID::fromName( source, ".skeleton.xml" ) ).value_or( string{} ) );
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
                case AssetIdentityIssueKind::MissingHeader:
                    return "missing-header";
                case AssetIdentityIssueKind::InvalidHeader:
                    return "invalid-header";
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
 * @brief [AssetDatabaseTest] 공통 사례 파일(`AssetIdentityCases.json`)의 사례마다 파이썬 판정(`Scripts/lint/tests/test_asset_identity_cases.py`)과 같은 결함 · GUID 표를 낸다
 * @details 규칙은 프로젝트 정책(`Config/Dev/AssetIdentity.json`)이다. 두 판정이 갈리면 두 테스트 가운데 하나가 진다 — 사례는 한 파일에만 적는다.
 */
SW_TEST_CASE( AssetDatabaseTest, SharedCasesMatchThePythonTool )
{
    SW_EXPECT_LOG( "AssetRedirect.IdentityRowInvalid" ); // 사례 redirect-table-identity-rows 의 틀린 줄
    const AbsolutePath projectRoot = ProcessRoots::get()._project;
    AssetIdentityRules rules;
    SW_REQUIRE_TRUE( rules.load( projectRoot ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.loadFromFile( projectRoot.join( "Test/Unit/Engine/Asset/AssetIdentityCases.json" ) ) );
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
    AssetIdentityRules rules;
    SW_REQUIRE_TRUE( rules.load( ProcessRoots::get()._project ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.loadFromFile( ProcessRoots::get()._project.join( "Test/Unit/Engine/Asset/AssetIdentityCases.json" ) ) );
    const JSONValue listCase = document.getRoot().get( "_listRedirectTableCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const string assetID = listCase.at( caseIndex ).get( "_assetID" ).asString();
        SW_EXPECT_TRUE_MSG( AssetRedirect::makeTableID( assetID, rules._listPackDomain ) == listCase.at( caseIndex ).get( "_tableID" ).asString(), assetID );
    }
}

/** @brief [AssetDatabaseTest] 원본 → 산출물 짝짓기(`matchImportedOutputs`) — 가까운 원본(같은 줄기 · 줄기 폴더 아래)이 짝이고, 목록에 원본이 없거나 그 원본이 내지 않는 접미사면 짝이 없다 */
SW_TEST_CASE( AssetDatabaseTest, ImportedOutputsMatchTheirSource )
{
    const AssetIdentityRules rules = AssetDatabaseTestUtil::makeRules();
    const vector<string>     listSourceID{ "raw/x/models/crate.glb", "RAW/x/textures/brick.png", "common/voice/hello.wav" };
    const vector<string>     listOutputID{
        "imported/x/models/crate.mesh",
        "imported/x/models/crate/materials/wood.material",
        "imported/x/textures/brick.dds",
        "imported/common/voice/hello.visemes.xml",
        "imported/x/models/barrel.mesh",  // 원본이 목록에 없다
        "imported/x/textures/brick.mesh", // 텍스처 원본이 내지 않는 접미사다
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
