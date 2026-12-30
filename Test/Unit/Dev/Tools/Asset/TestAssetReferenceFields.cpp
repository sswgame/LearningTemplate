// AssetReferenceFields — 경로 칸 목록으로 뽑기 · 있음 판정 · 고쳐 쓰기. 저장소의 칸 목록(Config/Dev/AssetReferenceFields.json)을 그대로 읽는다.
// 같은 규칙의 파이썬 쪽(Scripts/assets/asset_reference_scan.py)이 같은 글에서 같은 경로를 뽑아야 한다 — 둘을 고치면 이 글로 함께 본다.
#include "pch.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Asset/AssetReferenceFields.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/PlatformFileUtilTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"

SW_TEST_FILE_BEGIN( TestAssetReferenceFields )

using namespace sw;

/**
 * @brief [AssetReferenceFieldsTest] 소스 트리 기동이 DevTools 의 참조 칸 표(`ProjectDevSettings`)도 읽어 두어, 처음 불러도 파일을 열지 않는다
 * @details 변이: 표의 기동 등록자가 사슬에 붙지 않거나(DevTools 이미지의 정적 초기화가 엔진 기동 뒤) `getLoaded` 가 디스크를 읽으면 진다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, ProjectRulesReadWithoutDiskIO )
{
    SW_REQUIRE_TRUE( ProcessRoots::get()._bSourceTree != 0 );
    const test::ScopedFileOpenCounter counter;
    SW_EXPECT_FALSE( AssetReferenceFields::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() ).getDomains().empty() );
    SW_EXPECT_EQUAL( 0u, counter.getOpenCount() );
}

namespace
{
    /** @brief 저장소의 칸 목록을 읽습니다. */
    bool loadRepositoryProperties( AssetReferenceFields& outParams )
    {
        return outParams.load( ProcessRoots::get()._project );
    }

    /** @brief 파이썬 도구와 같이 읽는 공통 사례 파일을 엽니다. */
    bool loadSharedCases( JSONDocument& outDocument )
    {
        return outDocument.loadFromFile( ProcessRoots::get()._project.join( "Test/Unit/Dev/Tools/Asset/AssetReferenceCases.json" ) );
    }

    vector<string> extractPaths( const AssetReferenceFields& params, string_view text, AssetReferenceSyntax syntax )
    {
        vector<AssetReferenceFields::Reference> listReference;
        params.extract( text, syntax, listReference );
        vector<string> listPath;
        for ( const AssetReferenceFields::Reference& reference : listReference )
        {
            listPath.push_back( reference._path );
        }
        return listPath;
    }
} // namespace

/**
 * @brief [AssetReferenceFieldsTest] 다시 읽기가 생성 표에서 지면 옛 규칙을 그대로 둔다
 * @details 변이: 대상에 바로 읽으면 칸 이름 표를 비운 뒤 멈춰, 읽기에 진 규칙이 경로 칸을 하나도 모른다(`isField` 가 진다).
 */
SW_TEST_CASE( AssetReferenceFieldsTest, FailedReloadKeepsThePreviousRules )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( params.load( ProcessRoots::get()._project ) );
    SW_REQUIRE_TRUE( params.isField( "_materialPath" ) );
    const vector<string> listDomainBefore = params.getDomains();

    // 칸 목록 · 정체성 규칙은 저장소 것을 쓰고, 생성 표만 꼴이 틀린 프로젝트
    const AbsolutePath root = test::TestRunner::makeScratchPath( "project" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "Config/Dev" ) ).has_value() );
    for ( const utf8* pFile : { AssetReferenceFields::kConfigFile, AssetIdentityRules::kConfigFile } )
    {
        SW_REQUIRE_TRUE( FileUtil::copyFile( ProcessRoots::get()._project.join( pFile ), root.join( pFile ) ).has_value() );
    }
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( config::kDirBuild ).join( config::kDirCacheName ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( AssetReferenceFields::kGeneratedFile ), string_view{ "{}" } ).has_value() );

    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( params.load( root ) );
    // 빈 칸 이름은 모든 이름 없는 속성을 경로로 본다 — 표째 거절한다
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( AssetReferenceFields::kGeneratedFile ), string_view{ R"({ "listOwner": [ { "owner": "Engine", "listProperty": [ "mesh", "" ] } ] })" } ).has_value() );
    SW_EXPECT_LOG( "AssetReferenceFields.GeneratedInvalid" );
    SW_EXPECT_FALSE( params.load( root ) );
    SW_EXPECT_TRUE( params.isField( "_materialPath" ) );
    SW_EXPECT_TRUE( params.getDomains() == listDomainBefore );
}

/** @brief [AssetReferenceFieldsTest] 카탈로그 항목의 `_base` 는 `#` 앞의 파일만 참조이고, 같은 파일의 항목 id 는 경로가 아닌지 검증 */
SW_TEST_CASE( AssetReferenceFieldsTest, CatalogEntryBaseReferencesTheFileOnly )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    const vector<string> listPath = extractPaths( params, R"(<Root><Item _base="common/definitions/catalogs/common.items.xml#helmet_knight"/><Item _base="helmet_knight"/></Root>)", AssetReferenceSyntax::XML );
    SW_REQUIRE_EQUAL( listPath.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listPath[0], string( "common/definitions/catalogs/common.items.xml" ) );
}

/**
 * @brief [AssetReferenceFieldsTest] XML 은 목록에 든 속성 · 요소 글 · 목록 원소만 경로이고, 주석 · 목록 밖 칸 · 도메인 없는 값 · 틀(`{…}`)은 아닌지 검증
 */
SW_TEST_CASE( AssetReferenceFieldsTest, ExtractsOnlyListedPropertiesFromXML )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    constexpr string_view kText    = "<Root>\n"
                                     "  <!-- <node prefab=\"game/x/commented.prefab.xml\"/> -->\n"
                                     "  <node prefab=\"Game/X/A.prefab.xml\" name=\"game/x/notapath.xml\"/>\n"
                                     "  <MeshComponent _meshID=\"Plane\" _materialPath=\"{bind:_material}\"/>\n"
                                     "  <_listDefaultGrowingModel>\n"
                                     "    <item>game/x/models/stage_a.mesh</item>\n"
                                     "  </_listDefaultGrowingModel>\n"
                                     "  <startMap>game/x/maps/start.scene.xml</startMap>\n"
                                     "</Root>\n";
    const vector<string>  listPath = extractPaths( params, kText, AssetReferenceSyntax::XML );
    SW_REQUIRE_EQUAL( listPath.size(), static_cast<size_t>( 3 ) );
    SW_EXPECT_EQUAL( listPath[0], string( "game/x/a.prefab.xml" ) ); // 소문자로 맞춘다
    SW_EXPECT_EQUAL( listPath[1], string( "game/x/models/stage_a.mesh" ) );
    SW_EXPECT_EQUAL( listPath[2], string( "game/x/maps/start.scene.xml" ) );

    vector<AssetReferenceFields::Reference> listReference;
    params.extract( kText, AssetReferenceSyntax::XML, listReference );
    SW_EXPECT_EQUAL( listReference[0]._line, 3u );
    SW_EXPECT_EQUAL( listReference[0]._field, string( "prefab" ) );
}

/**
 * @brief [AssetReferenceFieldsTest] JSON 키 값 · 글 배열과 CMake 인자 값(쉼표로 여럿, `${…}` 는 틀)을 뽑는지 검증
 */
SW_TEST_CASE( AssetReferenceFieldsTest, ExtractsJSONAndCMake )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    const vector<string> listJSON = extractPaths( params, R"({ "_materialPath": "engine/materials/a.material", "_listStyleSheet": [ "engine/ui/a.uistyle.xml", "x" ], "other": "engine/b" })",
                                                  AssetReferenceSyntax::JSON );
    SW_REQUIRE_EQUAL( listJSON.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listJSON[0], string( "engine/materials/a.material" ) );
    SW_EXPECT_EQUAL( listJSON[1], string( "engine/ui/a.uistyle.xml" ) );

    const vector<string> listCMake =
        extractPaths( params, "COMMAND App --render-portraits=common/a.prefab.xml,common/b.prefab.xml -scenario=${swScenario}\n", AssetReferenceSyntax::CMake );
    SW_REQUIRE_EQUAL( listCMake.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listCMake[1], string( "common/b.prefab.xml" ) );
}

/**
 * @brief [AssetReferenceFieldsTest] 임포트 산출물(원본과 같은 콘텐츠 경로)은 그 파일이 있어야 있고, 원본이 있다는 것만으로는 통과하지 않는지 검증. 실행마다의 사본(`scratch/`)은 검사하지 않는다
 * @details 음성 대조: 원본으로 풀던 판은 원본(`knight.glb`)이 있으면 그 산출물 자리의 없는 이름(`materials/…/knight/typo.material`)도 통과시켰다(감시자 6차).
 */
SW_TEST_CASE( AssetReferenceFieldsTest, ImportedOutputsResolveOnlyWhenTheyExist )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    AssetReferenceFields::IDSet assets;
    assets.addFile( "raw/common/models/kaykit/knight/knight.glb" );
    assets.addFile( "common/models/kaykit/knight/knight.mesh" );
    assets.addFile( "common/animation/kaykit/knight/knight/idle.animclip" );
    SW_EXPECT_TRUE( assets.contains( "common/models/kaykit/knight/knight.mesh" ) );
    SW_EXPECT_TRUE( assets.contains( "common/animation/kaykit/knight/knight" ) );                // 형식 폴더
    SW_EXPECT_TRUE( assets.contains( "common/models" ) );                                        // 콘텐츠 폴더
    SW_EXPECT_TRUE( assets.contains( "raw/common/models" ) );                                    // 원본 폴더
    SW_EXPECT_FALSE( assets.contains( "common/materials/kaykit/knight/knight/typo.material" ) ); // 원본은 있지만 산출물이 없다
    SW_EXPECT_FALSE( assets.contains( "common/rigs/kaykit/knight/knight/knight.skeleton.xml" ) );
    SW_EXPECT_FALSE( assets.contains( "common/models/kaykit/adventurers/rogue.mesh" ) );
    SW_EXPECT_FALSE( params.isChecked( "scratch/assetmanage/probe.material" ) );
    // 산출물과 손 머티리얼은 id 로 갈리지 않는다 — 부르는 쪽이 이름 판정과 디스크 정체성(`isImportOutput`)을 함께 묻는다
    SW_EXPECT_TRUE( params.isReferrer( "common/materials/kaykit/knight/knight/a.material" ) );
    SW_EXPECT_TRUE( params.isGeneratedReferrerName( "common/materials/kaykit/knight/knight/a.material" ) );
    SW_EXPECT_FALSE( params.isGeneratedReferrerName( "game/x/maps/a.scene.xml" ) );
    SW_EXPECT_TRUE( params.isReferrer( "game/x/maps/a.scene.xml" ) );
    SW_EXPECT_FALSE( params.isReferrer( "game/x/redirects.xml" ) ); // 리다이렉트 표는 옛 id 를 적는다 — 참조가 아니다
}

/**
 * @brief [AssetReferenceFieldsTest] 고쳐 쓰기가 경로 칸의 값만 바꾸고(칸 밖 · 주석은 그대로), 원본을 옮기면 산출물 경로도 바꾸는지 검증
 */
SW_TEST_CASE( AssetReferenceFieldsTest, RewritesOnlyPathProperties )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    string text = "<!-- game/x/a.material -->\n"
                  "<M _materialPath=\"game/x/a.material\" _meshID=\"game/x/models/rock.mesh\" note=\"game/x/a.material\"/>\n";
    SW_EXPECT_EQUAL( params.rewrite( text, AssetReferenceSyntax::XML, params.makeRewriteRules( "game/x/a.material", "game/y/b.material", false ) ), 1u );
    SW_EXPECT_TRUE( text.find( "_materialPath=\"game/y/b.material\"" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "<!-- game/x/a.material -->" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "note=\"game/x/a.material\"" ) != string::npos );

    SW_EXPECT_EQUAL( params.rewrite( text, AssetReferenceSyntax::XML, params.makeRewriteRules( "raw/game/x/models/rock.glb", "raw/game/x/models/stone.glb", false ) ), 1u );
    SW_EXPECT_TRUE( text.find( "_meshID=\"game/x/models/stone.mesh\"" ) != string::npos );
}

/**
 * @brief [AssetReferenceFieldsTest] 규칙이 여럿이면 앞 규칙이 이기고, 접두 규칙은 `/` · `.` 경계에서만 맞는지 검증(폴더 옮기기 — 규칙을 해시로 찾는다)
 */
SW_TEST_CASE( AssetReferenceFieldsTest, RewriteTakesTheFirstMatchingRuleAtBoundaries )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    const vector<AssetReferenceFields::RewriteRule> listRule{
        AssetReferenceFields::RewriteRule{"game/x/mats/a.material", "game/y/first.material", false},
        AssetReferenceFields::RewriteRule{           "game/x/mats",           "game/z/mats",  true},
        AssetReferenceFields::RewriteRule{"game/x/mats/b.material",  "game/y/late.material", false},
        AssetReferenceFields::RewriteRule{    "game/x/models/rock",   "game/x/models/stone",  true},
    };
    string text = "<M _materialPath=\"game/x/mats/a.material\"/><M _materialPath=\"game/x/mats/b.material\"/><M _materialPath=\"game/x/matsother/c.material\"/>\n"
                  "<M _meshID=\"game/x/models/rock.mesh\"/><M _meshID=\"game/x/models/rocky.mesh\"/>\n";
    SW_EXPECT_EQUAL( params.rewrite( text, AssetReferenceSyntax::XML, listRule ), 3u );
    SW_EXPECT_TRUE( text.find( "game/y/first.material" ) != string::npos );  // 앞 규칙(같은 글)이 폴더 규칙보다 먼저다
    SW_EXPECT_TRUE( text.find( "game/z/mats/b.material" ) != string::npos ); // 폴더 규칙이 뒤의 같은 글 규칙보다 먼저다
    SW_EXPECT_TRUE( text.find( "game/x/matsother/c.material" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "game/x/models/stone.mesh" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "game/x/models/rocky.mesh" ) != string::npos );
}

/**
 * @brief [AssetReferenceFieldsTest] 600 자가 넘는 경로도 끝까지 고쳐 쓰고, 그 경로의 참조자 판정 · 산출물 규칙도 길이에 관계없이 맞는지 검증
 * @details 변이: 고쳐 쓴 경로를 고정 크기 버퍼에 담아 잘리게 하면 첫 단언이 진다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, RewritesPathsLongerThanAFixedBuffer )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    string deepFolder = "game/x";
    for ( uint32 index = 0; index < 60; ++index )
    {
        deepFolder += "/folder_ab";
    }
    const auto join = [&deepFolder]( string_view tail )
    {
        string path = deepFolder;
        path += tail;
        return path;
    };
    const string oldPath = join( "/a.material" );
    const string newPath = join( "/renamed/b.material" );
    string       text    = "<M _materialPath=\"";
    text += oldPath;
    text += "\"/>\n";
    string expected = "<M _materialPath=\"";
    expected += newPath;
    expected += "\"/>\n";
    SW_EXPECT_EQUAL( params.rewrite( text, AssetReferenceSyntax::XML, params.makeRewriteRules( oldPath, newPath, false ) ), 1u );
    SW_EXPECT_EQUAL( text, expected );
    SW_EXPECT_TRUE( params.isReferrer( join( "/a.scene.xml" ) ) );

    string oldSource = "raw/"; // 원본은 원본 도메인의 같은 상대 경로다
    oldSource += join( "/models/rock.glb" );
    string newSource = "raw/";
    newSource += join( "/models/stone.glb" );
    const vector<AssetReferenceFields::RewriteRule> listRule = params.makeRewriteRules( oldSource, newSource, false );
    const string                                    mesh     = join( "/models/stone" ); // 산출물은 원본과 같은 콘텐츠 경로다
    SW_EXPECT_TRUE( ContainerUtil::containsIf( listRule, [&mesh]( const AssetReferenceFields::RewriteRule& rule )
    { return rule._newPath == mesh; } ) );
    const string material = join( "/materials/stone" ); // 머티리얼은 형식 폴더의 같은 상대 경로다
    SW_EXPECT_TRUE( ContainerUtil::containsIf( listRule, [&material]( const AssetReferenceFields::RewriteRule& rule )
    { return rule._newPath == material; } ) );
}

/**
 * @brief [AssetReferenceFieldsTest] GUID 참조(`guid:<32자>`)는 런타임 색인으로 지금 경로를 풀어 참조가 되고(쿠킹 따라가기 · 참조 색인 · 검사가 본다),
 *        색인에 없는 GUID 는 글 그대로 참조라 "없는 경로" 로 잡힌다. 옮기기의 고쳐 쓰기는 GUID 참조를 건드리지 않는다(경로가 바뀌어도 GUID 는 그대로다)
 */
SW_TEST_CASE( AssetReferenceFieldsTest, GUIDReferencesResolveThroughTheIndexAndAreNotRewritten )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    const AssetGUID         guid = *AssetGUID::tryParse( "0000000000000000000000000000f1e1" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ guid, "game/x/A.material" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    string               text     = "<M _materialPath=\"guid:0000000000000000000000000000f1e1\" _meshID=\"guid:0000000000000000000000000000dead\"/>\n";
    const vector<string> listPath = extractPaths( params, text, AssetReferenceSyntax::XML );
    SW_REQUIRE_EQUAL( listPath.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listPath[0], string( "game/x/a.material" ) );
    SW_EXPECT_EQUAL( listPath[1], string( "guid:0000000000000000000000000000dead" ) );
    AssetReferenceFields::IDSet assets;
    assets.addFile( "game/x/a.material" );
    SW_EXPECT_TRUE( assets.contains( listPath[0] ) );
    SW_EXPECT_FALSE( assets.contains( listPath[1] ) );

    SW_EXPECT_EQUAL( params.rewrite( text, AssetReferenceSyntax::XML, params.makeRewriteRules( "game/x/a.material", "game/y/b.material", false ) ), 0u );
    SW_EXPECT_TRUE( text.find( "guid:0000000000000000000000000000f1e1" ) != string::npos );
}

/**
 * @brief [AssetReferenceFieldsTest] 글 칸(`_listTagAttribute` — 시나리오 `Launch.value` · `DevCommand.line`)의 `guid:` 낱말도 참조다. 색인이 푼 경로를 내고, 색인에 없으면 글 그대로라 "없는 경로" 로 잡힌다
 * @details 변이: 글 칸에서 `guid:` 를 건너뛰면 참조가 하나도 나오지 않는다 — 검사가 끊긴 정체성을 못 잡고 쿠킹이 그 에셋을 따라가지 않는다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, GUIDReferencesInTagAttributesAreFollowed )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    const AssetGUID         guid = *AssetGUID::tryParse( "0000000000000000000000000000f1e2" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ guid, "game/x/maps/a.scene.xml" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    constexpr string_view kText    = "<Scenario>\n"
                                     "  <Launch variable=\"gv_firstScene\" value=\"guid:0000000000000000000000000000f1e2\"/>\n"
                                     "  <DevCommand line=\"netplay.start dedicated 1 scene=guid:0000000000000000000000000000f1e2\"/>\n"
                                     "  <ExpectLog id=\"Scene.Opened\" contains=\"'guid:0000000000000000000000000000f1e2' (2 objects)\" count=\"1\"/>\n"
                                     "  <DevCommand line=\"scene.open guid:0000000000000000000000000000dead\"/>\n"
                                     "  <GimmickNodeDesc _type=\"Spawner\" _params=\"maxCount=3; prefab=guid:0000000000000000000000000000f1e2; offset=0 1 0\"/>\n"
                                     "</Scenario>\n";
    const vector<string>  listPath = extractPaths( params, kText, AssetReferenceSyntax::XML );
    SW_REQUIRE_EQUAL( listPath.size(), static_cast<size_t>( 5 ) );
    SW_EXPECT_EQUAL( listPath[4], string( "game/x/maps/a.scene.xml" ) ); // 기믹 노드 매개변수 — 못 보면 쿠킹이 스폰할 프리팹을 팩에서 뺀다
    SW_EXPECT_EQUAL( listPath[0], string( "game/x/maps/a.scene.xml" ) );
    SW_EXPECT_EQUAL( listPath[1], string( "game/x/maps/a.scene.xml" ) ); // `=` 뒤의 낱말
    SW_EXPECT_EQUAL( listPath[2], string( "game/x/maps/a.scene.xml" ) ); // 따옴표 안의 낱말
    SW_EXPECT_EQUAL( listPath[3], string( "guid:0000000000000000000000000000dead" ) );
    AssetReferenceFields::IDSet assets;
    assets.addFile( "game/x/maps/a.scene.xml" );
    SW_EXPECT_FALSE( assets.contains( listPath[3] ) );
}

/**
 * @brief [AssetReferenceFieldsTest] 공통 사례 파일(`AssetReferenceCases.json`)의 글마다 파이썬 `extract_references`(`Scripts/Test/assets/test_asset_references.py`)와 같은 참조를 낸다
 * @details 칸 · 줄 · 자리 · 길이 · 경로를 견준다. GUID 참조는 색인의 일이라 파이썬이 내지 않으므로 견주지 않는다. 두 쪽 규칙이 갈리면 두 테스트 가운데 하나가 진다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, SharedCasesMatchThePythonTool )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( loadSharedCases( document ) );
    const JSONValue listCase = document.getRoot().get( "_listCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue                         testCase = listCase.at( caseIndex );
        const string                            syntax   = testCase.get( "_syntax" ).asString();
        const AssetReferenceSyntax              type     = syntax == "JSON" ? AssetReferenceSyntax::JSON : ( syntax == "CMake" ? AssetReferenceSyntax::CMake : AssetReferenceSyntax::XML );
        vector<AssetReferenceFields::Reference> listReference;
        params.extract( testCase.get( "_text" ).asString(), type, listReference );
        vector<string> listActual;
        for ( const AssetReferenceFields::Reference& reference : listReference )
        {
            if ( reference._guid.has_value() )
                continue;
            StringBuilder<constant::buffer::kMax512> line;
            line.appendFormat( "%#\t%#\t%#\t%#\t%#", reference._line, reference._field, reference._offset, reference._length, reference._path );
            listActual.push_back( line.toString() );
        }
        const JSONValue expected = testCase.get( "_listReference" );
        vector<string>  listExpected;
        for ( size_t index = 0; index < expected.size(); ++index )
        {
            const JSONValue                          reference = expected.at( index );
            StringBuilder<constant::buffer::kMax512> line;
            line.appendFormat( "%#\t%#\t%#\t%#\t%#", reference.get( "_line" ).read<uint32>().value_or( 0 ), reference.get( "_field" ).asString(), reference.get( "_offset" ).read<uint64>().value_or( 0 ),
                               reference.get( "_length" ).read<uint64>().value_or( 0 ), reference.get( "_path" ).asString() );
            listExpected.push_back( line.toString() );
        }
        SW_EXPECT_TRUE_MSG( listActual == listExpected, syntax );
    }
}

/**
 * @brief [AssetReferenceFieldsTest] 공통 사례 파일의 패턴 사례(`_listPatternCase`)마다 파이썬 `find_unmatched_patterns` 와 같은 패턴을 "맞는 에셋 없음" 으로 낸다
 * @details 음성 대조: 옛 공유 저장소 자리(`models/_shared`)를 가리키는 뺄 패턴과 담기 패턴 밖만 가리키는 뺄 패턴이 걸린다. 설정 파일도 경로 칸을 훑는 파일이다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, SharedPatternCasesMatchThePythonTool )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    SW_EXPECT_TRUE( params.isConfigReferrer( "Config/Engine/EngineConfig.json" ) );
    SW_EXPECT_FALSE( params.isConfigReferrer( "Config/Dev/AssetReferenceFields.json" ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( loadSharedCases( document ) );
    const JSONValue listCase = document.getRoot().get( "_listPatternCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue             testCase  = listCase.at( caseIndex );
        const JSONValue             listAsset = testCase.get( "_listAsset" );
        AssetReferenceFields::IDSet assets;
        for ( size_t index = 0; index < listAsset.size(); ++index )
        {
            assets.addFile( listAsset.at( index ).asString() );
        }
        const optional<vector<AssetReferenceFields::PatternMiss>> listMiss = params.findUnmatchedPatterns( testCase.get( "_path" ).asString(), testCase.get( "_text" ).asString(), assets );
        SW_REQUIRE_TRUE( listMiss.has_value() );
        const JSONValue expected = testCase.get( "_listMiss" );
        SW_REQUIRE_EQUAL( listMiss->size(), expected.size() );
        for ( size_t index = 0; index < listMiss->size(); ++index )
        {
            SW_EXPECT_EQUAL( ( *listMiss )[index]._keyPath, expected.at( index ).get( "_keyPath" ).asString() );
            SW_EXPECT_EQUAL( ( *listMiss )[index]._pattern, expected.at( index ).get( "_pattern" ).asString() );
        }
    }
}

/**
 * @brief [AssetReferenceFieldsTest] 공통 사례 파일의 고쳐 쓰기 사례(`_listPatternRewriteCase`)마다 파이썬 `rewrite_config_patterns` 와 같은 글 · 수를 낸다
 * @details 에디터 옮기기(`EditorAssetFileCommands` 의 `prepareConfigRewrites`)가 이 함수로 설정 패턴을 고친다. 게임 설정 패턴은 에셋 id 라 다른 팩으로 옮겨도 고쳐 쓴다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, SharedPatternRewriteCasesMatchThePythonTool )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( loadSharedCases( document ) );
    const JSONValue listCase = document.getRoot().get( "_listPatternRewriteCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue                           testCase    = listCase.at( caseIndex );
        const JSONValue                           listRuleRow = testCase.get( "_listRule" );
        vector<AssetReferenceFields::RewriteRule> listRule;
        for ( size_t index = 0; index < listRuleRow.size(); ++index )
        {
            const JSONValue row = listRuleRow.at( index );
            listRule.push_back( AssetReferenceFields::RewriteRule{ row.at( 0 ).asString(), row.at( 1 ).asString(), row.at( 2 ).read<bool>().value_or( false ) } );
        }
        string       text         = testCase.get( "_text" ).asString();
        const uint32 rewriteCount = params.rewriteConfigPatterns( testCase.get( "_path" ).asString(), text, listRule );
        SW_EXPECT_EQUAL( text, testCase.get( "_expectedText" ).asString() );
        SW_EXPECT_EQUAL( rewriteCount, testCase.get( "_rewriteCount" ).read<uint32>().value_or( 0 ) );
    }
}

/**
 * @brief [AssetReferenceFieldsTest] 공통 사례 파일의 선언 밖 칸 사례(`_listUndeclaredCase`)마다 파이썬 `find_undeclared_path_values` 와 같은 칸을 낸다
 * @details 값이 도메인 경로이거나 `*` 가 든 글인데 리플렉션 경로 칸도 `_listConfigPattern` 도 아닌 칸만 걸린다(칸 이름으로 짐작하지 않는다).
 */
SW_TEST_CASE( AssetReferenceFieldsTest, SharedUndeclaredCasesMatchThePythonTool )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( loadRepositoryProperties( params ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( loadSharedCases( document ) );
    const JSONValue listCase = document.getRoot().get( "_listUndeclaredCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue                                     testCase  = listCase.at( caseIndex );
        const vector<AssetReferenceFields::UndeclaredValue> listValue = params.findUndeclaredPathValues( testCase.get( "_path" ).asString(), testCase.get( "_text" ).asString() );
        const JSONValue                                     expected  = testCase.get( "_listValue" );
        SW_REQUIRE_EQUAL( listValue.size(), expected.size() );
        for ( size_t index = 0; index < listValue.size(); ++index )
        {
            SW_EXPECT_EQUAL( listValue[index]._keyPath, expected.at( index ).get( "_keyPath" ).asString() );
            SW_EXPECT_EQUAL( listValue[index]._value, expected.at( index ).get( "_value" ).asString() );
        }
    }
}

/** @brief [AssetReferenceFieldsTest] 참조 칸 생성 표는 읽고 쓰고 다시 읽어도 키 · 값이 같다 */
SW_TEST_CASE( AssetReferenceFieldsTest, GeneratedTableSurvivesRewrite )
{
    FormatRoundTripTestUtil::expectJSONSurvivesRewrite( "sw::AssetReferenceFieldTable", R"({ "_generated": "tool", "listOwner": [ { "owner": "sw::Mesh", "listProperty": [ "_path" ], "listWriteTargetProperty": [ "_out" ] } ] })" );
}

/**
 * @brief [AssetReferenceFieldsTest] 글 안의 GUID 참조만 지금 경로로 바꾼다 — 따옴표 · 괄호 곁의 참조도 바꾸고, 다른 낱말의 꼬리(`myguid:`)와 나머지 글은 그대로다. 색인에 없거나 틀린 참조는 오류다
 * @details 변이: 풀지 못한 참조를 글 그대로 남기면 로그 단언(`ExpectLog` 의 `contains`)이 `guid:` 글을 찾다가 0 줄로 지고 까닭이 드러나지 않는다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, ExpandReferenceTextsReplacesOnlyGUIDReferences )
{
    const AssetGUID            guid     = *AssetGUID::tryParse( "0000000000000000000000000000f00e" );
    const expected<AssetIndex> registry = AssetIndex::merge( vector<AssetIndexLayer>{
        AssetIndexLayer{ "one", { { guid, "dev/game/maps/a.scene.xml" } } }
    } );
    SW_REQUIRE_TRUE( registry.has_value() );
    const test::ScopedAssetIndex scope{ *registry };

    const expected<string> quoted  = AssetReferenceFields::expandReferenceTexts( "'guid:0000000000000000000000000000f00e' (2 emitters), again guid:0000000000000000000000000000f00e" );
    const expected<string> plain   = AssetReferenceFields::expandReferenceTexts( "charactereditor/presets" );
    const expected<string> tail    = AssetReferenceFields::expandReferenceTexts( "myguid:0000000000000000000000000000f00e" );
    const expected<string> empty   = AssetReferenceFields::expandReferenceTexts( "" );
    const expected<string> unknown = AssetReferenceFields::expandReferenceTexts( "saved guid:0000000000000000000000000000dead" );
    const expected<string> broken  = AssetReferenceFields::expandReferenceTexts( "saved guid:NOPE" );
    const expected<string> longer  = AssetReferenceFields::expandReferenceTexts( "saved guid:0000000000000000000000000000f00e0" ); // 33 자
    const expected<string> dotted  = AssetReferenceFields::expandReferenceTexts( "guid:0000000000000000000000000000f00e.xml" );

    SW_REQUIRE_TRUE( quoted.has_value() && plain.has_value() && tail.has_value() && empty.has_value() );
    SW_EXPECT_EQUAL( string( "'dev/game/maps/a.scene.xml' (2 emitters), again dev/game/maps/a.scene.xml" ), *quoted );
    SW_EXPECT_EQUAL( string( "charactereditor/presets" ), *plain );
    SW_EXPECT_EQUAL( string( "myguid:0000000000000000000000000000f00e" ), *tail );
    SW_EXPECT_TRUE( empty->empty() );
    SW_REQUIRE_TRUE( unknown.has_value() == false && broken.has_value() == false );
    SW_EXPECT_TRUE( unknown.error().type() == Error::Type::NotFound );
    SW_EXPECT_TRUE( broken.error().type() == Error::Type::InvalidArgument );
    SW_REQUIRE_TRUE( longer.has_value() == false && dotted.has_value() == false );
    SW_EXPECT_TRUE( longer.error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( dotted.error().type() == Error::Type::InvalidArgument );
}

/**
 * @brief [AssetReferenceFieldsTest] 에셋 id 글자 · 도메인 목록 판정은 대소문자를 접는다. 도메인 이름뿐인 글과 이름이 이어지는 글(`engines/`)은 도메인 아래가 아니다
 * @details 글 안 참조를 찾는 에디터 색인과 참조 칸 뽑기가 이 판정 하나를 쓴다. 한쪽만 대소문자를 가리면 한쪽이 찾은 참조를 다른 쪽이 고치지 못한다.
 */
SW_TEST_CASE( AssetReferenceFieldsTest, AssetIDCharAndDomainFoldCase )
{
    SW_EXPECT_TRUE( AssetReferenceFields::isAssetIDChar( 'A' ) && AssetReferenceFields::isAssetIDChar( '/' ) && AssetReferenceFields::isAssetIDChar( '-' ) );
    SW_EXPECT_FALSE( AssetReferenceFields::isAssetIDChar( ':' ) || AssetReferenceFields::isAssetIDChar( '#' ) || AssetReferenceFields::isAssetIDChar( ' ' ) );
    const vector<string> listDomain{ "engine", "game" };
    SW_EXPECT_TRUE( AssetReferenceFields::startsWithDomain( "Engine/shaders/lit.hlsl", listDomain ) );
    SW_EXPECT_TRUE( AssetReferenceFields::startsWithDomain( "game/maps/hub/a.scene.xml", listDomain ) );
    SW_EXPECT_FALSE( AssetReferenceFields::startsWithDomain( "engine", listDomain ) );
    SW_EXPECT_FALSE( AssetReferenceFields::startsWithDomain( "engines/x", listDomain ) );
}

SW_TEST_FILE_END()
