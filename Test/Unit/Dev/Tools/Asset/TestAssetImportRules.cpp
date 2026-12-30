// AssetImportRulesTest — 임포터 · 에디터만 묻는 정체성 규칙: 장부 · 형식 폴더 자리, 원본 → 산출물 짝짓기, 새 정체성 주기 · 내용 바꾸기 · 원본 이름 바꾸기(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Reference/AssetIdentityRulesTestUtil.h"

SW_TEST_FILE_BEGIN( TestAssetImportRules )

using namespace sw;

/** @brief [AssetImportRulesTest] 복사본은 새 GUID 를 받고, 내용 바꾸기는 곁의 `.meta` 를 건드리지 않아 GUID 를 지킨다 */
SW_TEST_CASE( AssetImportRulesTest, WriterGivesCopiesNewIdentityAndReplaceKeepsIt )
{
    const AssetIdentityRules identityRules = AssetIdentityRulesTestUtil::makeRules();
    const AssetImportRules   rules{ identityRules };
    const AbsolutePath       prefabAbs  = sw::test::TestRunner::makeScratchPath( "copy.prefab.xml" );
    const AbsolutePath       soundAbs   = sw::test::TestRunner::makeScratchPath( "copy.ogg" );
    const AbsolutePath       newTextAbs = sw::test::TestRunner::makeScratchPath( "incoming.xml" );
    const AbsolutePath       newBytes   = sw::test::TestRunner::makeScratchPath( "incoming.ogg" );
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

/** @brief [AssetImportRulesTest] 복사본의 서술은 새 GUID 를 받되 머티리얼 리맵은 지킨다. 복사가 리맵을 버리면 진다 */
SW_TEST_CASE( AssetImportRulesTest, CopyKeepsTheMaterialRemap )
{
    const AssetIdentityRules         identityRules = AssetIdentityRulesTestUtil::makeRules();
    const AssetGUID                  guid          = AssetGUID::create();
    const vector<AssetMaterialRemap> listRemap{
        { "Body", AssetIndex::makeReferenceText( AssetGUID::create() ) }
    };
    const AbsolutePath modelAbs = sw::test::TestRunner::makeScratchPath( "remap/horse.glb" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( modelAbs, "glb" ).has_value() );
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( modelAbs, guid, {}, listRemap ) );
    SW_REQUIRE_TRUE( AssetImportRules{ identityRules }.assignNewIdentity( modelAbs, "raw/remap/horse.glb" ) );
    string copiedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( modelAbs ), copiedText ).has_value() );
    AssetMeta copied;
    SW_REQUIRE_TRUE( copied.parseXML( copiedText, "horse.glb.meta" ).has_value() );
    SW_EXPECT_TRUE( copied._listMaterialRemap == listRemap );
    SW_EXPECT_TRUE( copied._guid != guid.toString() );
}

/** @brief [AssetImportRulesTest] 옮긴 서술은 이름만 바뀌고 내용 주소 · 임포트 예외를 지킨다 */
SW_TEST_CASE( AssetImportRulesTest, RenamedSourceKeepsItsAddress )
{
    AssetSourceAddress address;
    address._name        = "horse.glb";
    address._contentHash = string( AssetSourceAddress::kContentHashLength, 'a' );
    AssetMeta meta;
    meta._guid   = AssetGUID::create().toString();
    meta._source = address.toText();
    meta._listImportOverride.push_back( AssetImportOverride{ "generateMips", "false" } );
    AssetImportRules::renameSource( meta, "b/pony.glb" );

    AssetMeta moved;
    SW_REQUIRE_TRUE( moved.parseXML( meta.toXML(), "pony.glb.meta" ).has_value() );
    address._name = "pony.glb";
    SW_EXPECT_EQUAL( address.toText(), moved._source );
    SW_EXPECT_EQUAL( size_t{ 1 }, moved._listImportOverride.size() );
    SW_EXPECT_EQUAL( meta._guid, moved._guid );
}

/** @brief [AssetImportRulesTest] 임포트 장부는 산출물 곁에 있고, 형식 폴더 자리는 산출물 종류마다 하나다 */
SW_TEST_CASE( AssetImportRulesTest, DigestAndFormatFoldersSitBesideTheOutputs )
{
    const AssetIdentityRules identityRules = AssetIdentityRulesTestUtil::makeRules();
    const AssetImportRules   rules{ identityRules };
    SW_EXPECT_EQUAL( string( "common/models/import.stamp" ), AssetImportRules::makeImportDigestID( "raw/common/models", "import.stamp" ) );
    SW_EXPECT_EQUAL( string( "game/x/voice/import.stamp" ), AssetImportRules::makeImportDigestID( "game/x/voice", "import.stamp" ) );
    SW_EXPECT_EQUAL( string( "scratch/x/models/import.stamp" ), AssetImportRules::makeImportDigestID( "scratch/raw/x/models", "import.stamp" ) );

    SW_EXPECT_TRUE( rules.makeFormatFolderIDs( "game/x/models/people/hero" ) ==
                    ( vector<string>{ "game/x/animation/people/hero", "game/x/materials/people/hero", "game/x/rigs/people/hero" } ) );
    SW_EXPECT_TRUE( rules.makeFormatFolderIDs( "game/x/models" ) == ( vector<string>{ "game/x/animation", "game/x/materials", "game/x/rigs" } ) );
    SW_EXPECT_TRUE( rules.makeFormatFolderIDs( "game/x/textures/people" ).empty() );
}

/** @brief [AssetImportRulesTest] 원본 → 산출물 짝짓기(`matchImportedOutputs`) — 가까운 원본(같은 줄기 · 줄기 폴더 아래)이 짝이고, 목록에 원본이 없거나 그 원본이 내지 않는 접미사 · 다른 종류의 폴더면 짝이 없다 */
SW_TEST_CASE( AssetImportRulesTest, ImportedOutputsMatchTheirSource )
{
    const AssetIdentityRules identityRules = AssetIdentityRulesTestUtil::makeRules();
    const AssetImportRules   rules{ identityRules };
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
    SW_EXPECT_EQUAL( AssetImportRules::kNoImportedSource, listSourceIndex[4] );
    SW_EXPECT_EQUAL( AssetImportRules::kNoImportedSource, listSourceIndex[5] );

    // 클립은 `animation/`, 리그는 `rigs/` 이고 다른 종류의 폴더에 있으면 그 원본의 이름 붙은 산출물이 아니다
    rules.matchImportedOutputs( vector<string>{ "raw/game/x/models/people/hero.glb" },
                                vector<string>{ "game/x/animation/people/hero/run.animclip", "game/x/rigs/people/hero", "game/x/rigs/people/hero/run.animclip" }, listSourceIndex );
    SW_EXPECT_TRUE( listSourceIndex == ( vector<size_t>{ 0, 0, AssetImportRules::kNoImportedSource } ) );
}

/** @brief [AssetImportRulesTest] 경로 패턴 목록은 하나라도 맞으면 맞고, 빈 목록은 아무것에도 맞지 않는다(팩 쿠커 제외 · 임포트 규칙이 함께 쓴다) */
SW_TEST_CASE( AssetImportRulesTest, MatchesAnyPathPatternNeedsOneMatch )
{
    const vector<string> listPattern{ "*.png", "maps/**/*.scene.xml" };
    SW_EXPECT_TRUE( AssetImportRules::matchesAnyPathPattern( listPattern, "ui/icon.png" ) );
    SW_EXPECT_TRUE( AssetImportRules::matchesAnyPathPattern( listPattern, "maps/a/b/x.scene.xml" ) );
    SW_EXPECT_FALSE( AssetImportRules::matchesAnyPathPattern( listPattern, "ui/icon.jpg" ) );
    SW_EXPECT_FALSE( AssetImportRules::matchesAnyPathPattern( {}, "ui/icon.png" ) );
}

SW_TEST_FILE_END()
