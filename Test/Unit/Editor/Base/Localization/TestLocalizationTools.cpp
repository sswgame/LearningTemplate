// LocalizationToolsTest — 글 수집(`--gather-text`)이 표를 쓰지 못하면 수집 오류로 남고, 카탈로그의 규칙 없는 글은 경고로 남는다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Localization/LocalizationTools.h"

#include "Engine/Text/Localization/LocalizationProject.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/ScopedRefusedWrite.h"
#include "Unit/Editor/Base/Localization/TextGathererTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLocalizationTools )

using namespace sw;

namespace
{
    /** @struct LocalizationToolsTestAccess @brief `LocalizationTools` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LocalizationToolsTestAccess
    {
        static constexpr const utf8* kGatherProject = "gatherProject";
        static constexpr const utf8* kExportProjectPo = "exportProjectPo";
        static constexpr const utf8* kImportPo = "importPo";

        static bool gatherProject( string_view projectPath, const DiskPath& repositoryRoot, WriteMode mode, LocalizationGatherResult& outResult ) { return test::ReflectedMethod<bool( string_view, const DiskPath&, WriteMode, LocalizationGatherResult& )>::callStatic<LocalizationTools>( kGatherProject, projectPath, repositoryRoot, mode, outResult ); }
        static bool exportProjectPo( string_view projectPath, vector<LocalizationExchangeResult>& outListResult ) { return test::ReflectedMethod<bool( string_view, vector<LocalizationExchangeResult>& )>::callStatic<LocalizationTools>( kExportProjectPo, projectPath, outListResult ); }
        static bool importPo( string_view projectPath, const DiskPath& poPath, LocalizationExchangeResult& outResult ) { return test::ReflectedMethod<bool( string_view, const DiskPath&, LocalizationExchangeResult& )>::callStatic<LocalizationTools>( kImportPo, projectPath, poPath, outResult ); }
    };
} // namespace

/**
 * @brief [LocalizationToolsTest] 바뀐 원문 표를 쓰지 못한 수집은 오류를 보고에 남긴다 — 없으면 `--gather-text` 가 종료 코드 0 으로 끝나 낡은 표가 남은 줄 몰랐다
 */
SW_TEST_CASE( LocalizationToolsTest, AnUnwrittenSourceTableIsAGatherError )
{
    const AbsolutePath folder      = test::TestRunner::makeScratchPath( "SwGatherRefusedTable" );
    const AbsolutePath projectPath = folder.join( "t.locproject.xml" );
    const AbsolutePath tablePath   = folder.join( "t.strings.xml" );
    const string       tableText   = "<SourceStringTable culture=\"en\"><entries><entry key=\"a\" source=\"Old\"><origins><item>Source/gone.cpp</item></origins></entry></entries></SourceStringTable>";
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( tablePath, tableText ).has_value() );

    const test::ScopedRefusedWrite refused{ tablePath.str() };
    SW_EXPECT_LOG( "File.WriteRefused" );
    SW_EXPECT_LOG( "AssetIdentity.WriteFailed" );
    LocalizationGatherResult result;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::Apply, result ) );
    SW_EXPECT_FALSE( result._bWritten );
    SW_EXPECT_TRUE( result._report.hasErrors() ); // `runGatherCommand` 의 종료 코드가 이것을 본다

    string afterText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( tablePath, afterText ).has_value() );
    SW_EXPECT_TRUE( afterText == tableText );
    (void)FileUtil::removeFolder( folder );
}

/** @brief [LocalizationToolsTest] 수집은 표와 함께 있는 PO 를 다시 쓰고, 확인 모드는 낡은 PO 를 낡음으로 본다 — 표만 새것인 PO 는 출처 · 원문이 뒤처진 채 커밋됐다 */
SW_TEST_CASE( LocalizationToolsTest, GatherRewritesTheExistingPortableObject )
{
    const AbsolutePath folder      = test::TestRunner::makeScratchPath( "SwGatherRefreshPo" );
    const AbsolutePath projectPath = folder.join( "t.locproject.xml" );
    const AbsolutePath poPath      = folder.join( "po/ko.po" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder.join( "po" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "t.strings.xml" ), "<SourceStringTable culture=\"en\"><entries><entry key=\"a\" source=\"Open\"/></entries></SourceStringTable>" ).has_value() );

    LocalizationGatherResult result;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::Apply, result ) ); // 원문 표를 수집 꼴로 맞춘다
    SW_REQUIRE_TRUE( FileUtil::writeFile( poPath, "msgctxt \"a\"\nmsgid \"Old\"\nmsgstr \"\"\n" ).has_value() );
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::CheckOnly, result ) );
    SW_EXPECT_TRUE( result._bOutOfDate );

    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::Apply, result ) );
    string poText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( poPath, poText ).has_value() );
    SW_EXPECT_TRUE( StringUtil::contains( poText, "msgid \"Open\"" ) );
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::CheckOnly, result ) );
    SW_EXPECT_FALSE( result._bOutOfDate );
    (void)FileUtil::removeFolder( folder );
}

/**
 * @brief [LocalizationToolsTest] 번역 검사는 리치 텍스트 태그의 이름 · 순서만 원문과 견준다(값은 뺀다) — 다른 것만 경고한다
 * @details `same` · `value` 는 조용하고, 태그를 뺀 `missing` · 순서를 바꾼 `order` 둘만 경고다.
 */
SW_TEST_CASE( LocalizationToolsTest, TranslationTagsMustMatchTheSource )
{
    const AbsolutePath folder      = test::TestRunner::makeScratchPath( "SwTranslationTags" );
    const AbsolutePath projectPath = folder.join( "t.locproject.xml" );
    const AbsolutePath poPath      = folder.join( "po/ko.po" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder.join( "po" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "t.strings.xml" ), "<SourceStringTable culture=\"en\"><entries>"
                                                                          "<entry key=\"same\" source=\"[b]Start[/b]\"/>"
                                                                          "<entry key=\"value\" source=\"[color=red]Red[/color]\"/>"
                                                                          "<entry key=\"missing\" source=\"[b]Stop[/b]\"/>"
                                                                          "<entry key=\"order\" source=\"[b][i]Go[/i][/b]\"/>"
                                                                          "</entries></SourceStringTable>" )
                         .has_value() );
    vector<LocalizationExchangeResult> listExported;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::exportProjectPo( projectPath.str(), listExported ) );
    string poText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( poPath, poText ).has_value() );
    poText = StringUtil::replace( poText, "msgid \"[b]Start[/b]\"\nmsgstr \"\"", "msgid \"[b]Start[/b]\"\nmsgstr \"[b]시작[/b]\"" );
    poText = StringUtil::replace( poText, "msgid \"[color=red]Red[/color]\"\nmsgstr \"\"", "msgid \"[color=red]Red[/color]\"\nmsgstr \"[color=blue]빨강[/color]\"" );
    poText = StringUtil::replace( poText, "msgid \"[b]Stop[/b]\"\nmsgstr \"\"", "msgid \"[b]Stop[/b]\"\nmsgstr \"정지\"" );
    poText = StringUtil::replace( poText, "msgid \"[b][i]Go[/i][/b]\"\nmsgstr \"\"", "msgid \"[b][i]Go[/i][/b]\"\nmsgstr \"[i][b]가기[/b][/i]\"" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( poPath, poText ).has_value() );

    LocalizationExchangeResult imported;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::importPo( projectPath.str(), poPath, imported ) );
    LocalizationGatherResult gathered;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::Apply, gathered ) );
    uint32 tagWarningCount = 0;
    for ( const TextGatherIssue& issue : gathered._report._listIssue )
    {
        if ( StringUtil::contains( issue._message, "rich text tags" ) == false )
            continue;
        ++tagWarningCount;
        SW_EXPECT_TRUE_MSG( issue._location == "ko:missing" || issue._location == "ko:order", issue._location.c_str() );
    }
    SW_EXPECT_EQUAL( uint32( 2 ), tagWarningCount );
    (void)FileUtil::removeFolder( folder );
}

/** @brief [LocalizationToolsTest] 결함: 번역가가 고친 PO 를 들이기 앞에 수집 · 내보내기를 돌리면 편집이 사라졌다. 이제 아무것도 쓰지 않고 멈추고, 들인 뒤에는 돈다 */
SW_TEST_CASE( LocalizationToolsTest, PortableObjectEditIsKept )
{
    const AbsolutePath folder      = test::TestRunner::makeScratchPath( "SwKeepPoEdit" );
    const AbsolutePath projectPath = folder.join( "t.locproject.xml" );
    const AbsolutePath poPath      = folder.join( "po/ko.po" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder.join( "po" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "t.strings.xml" ), "<SourceStringTable culture=\"en\"><entries><entry key=\"a\" source=\"Open\"/></entries></SourceStringTable>" ).has_value() );
    vector<LocalizationExchangeResult> listExported;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::exportProjectPo( projectPath.str(), listExported ) );
    string poText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( poPath, poText ).has_value() );
    const string edited = StringUtil::replace( poText, "msgid \"Open\"\nmsgstr \"\"", "msgid \"Open\"\nmsgstr \"열기\"" );
    SW_REQUIRE_TRUE( edited != poText );
    SW_REQUIRE_TRUE( FileUtil::writeFile( poPath, edited ).has_value() );

    LocalizationGatherResult gathered;
    {
        SW_EXPECT_LOG( "LocalizationTools.PoNotImported" );
        SW_EXPECT_FALSE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::Apply, gathered ) );
        SW_EXPECT_FALSE( LocalizationToolsTestAccess::exportProjectPo( projectPath.str(), listExported ) );
    }
    SW_REQUIRE_TRUE( FileUtil::readTextFile( poPath, poText ).has_value() );
    SW_EXPECT_TRUE( poText == edited );

    LocalizationExchangeResult imported;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::importPo( projectPath.str(), poPath, imported ) );
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( projectPath.str(), folder, WriteMode::Apply, gathered ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( poPath, poText ).has_value() );
    SW_EXPECT_TRUE( StringUtil::contains( poText, "msgstr \"열기\"" ) );
    (void)FileUtil::removeFolder( folder );
}

/** @brief [LocalizationToolsTest] 대화 그래프의 증거 이름 · 설명(Localizable)도 모은다 — 빠지면 법정 기록이 번역되지 않는다 */
SW_TEST_CASE( LocalizationToolsTest, DialogueEvidenceTextIsGathered )
{
    const string dialogueText = "<DialogueGraphAsset><_listEvidence><DialogueRecordItem _id=\"receipt\" _name=\"Oil receipt\">"
                                "<_listDescription><item>Sold at eleven.</item></_listDescription></DialogueRecordItem></_listEvidence></DialogueGraphAsset>";
    TextGatherer gatherer;
    LocalizationTools::gatherAssetFile( LocalizationProject{}, gatherer, dialogueText, "game/test/court.dialogue.xml" );

    SW_REQUIRE_EQUAL( size_t( 2 ), TextGathererTestAccess::getTexts( gatherer ).size() );
    SW_EXPECT_EQUAL( string( "Oil receipt" ), TextGathererTestAccess::getTexts( gatherer )[0]._key );
    SW_EXPECT_EQUAL( string( "Sold at eleven." ), TextGathererTestAccess::getTexts( gatherer )[1]._key );
}

/** @brief [LocalizationToolsTest] 씬 · 프리팹의 `Localizable` 글 목록은 항목마다 모은다 — 빠지면 음성 기록 · 선택지가 번역 표 밖에 남는다 */
SW_TEST_CASE( LocalizationToolsTest, ReflectedLocalizableTextListIsGathered )
{
    const string sceneText = "<Scene><DialogueRecordItem _id=\"receipt\"><_listDescription><item>Sold at eleven.</item><item>Sold at noon.</item></_listDescription></DialogueRecordItem></Scene>";
    TextGatherer gatherer;
    LocalizationTools::gatherAssetFile( LocalizationProject{}, gatherer, sceneText, "game/test/court.scene.xml" );

    SW_REQUIRE_EQUAL( size_t( 2 ), TextGathererTestAccess::getTexts( gatherer ).size() );
    SW_EXPECT_EQUAL( string( "Sold at eleven." ), TextGathererTestAccess::getTexts( gatherer )[0]._key );
    SW_EXPECT_EQUAL( string( "Sold at noon." ), TextGathererTestAccess::getTexts( gatherer )[1]._key );
}

/**
 * @brief [LocalizationToolsTest] 카탈로그의 글로 보이는 속성에 규칙 줄이 없으면 원소 · 속성마다 한 번 경고한다 — 없으면 규칙을 잊은 확장자(`.actionplatformer.xml` ·
 *        `.runupgrades.xml`)의 화면 글이 오류 없이 번역 표 밖에 남았다. 경고는 확인 모드(`isCheckClean`)를 지게 한다
 */
SW_TEST_CASE( LocalizationToolsTest, CatalogTextWithoutARuleIsAGatherWarning )
{
    const string catalogText = "<RunUpgradeCatalog><Upgrade id=\"iron_tongue\" name=\"Iron Tongue\" description=\"Strikes twice\"/>"
                               "<Upgrade id=\"long_wick\" name=\"Long Wick\"/></RunUpgradeCatalog>";
    TextGatherer gatherer;
    LocalizationTools::gatherAssetFile( LocalizationProject{}, gatherer, catalogText, "game/test/t.runupgrades.xml" );

    SW_EXPECT_TRUE( TextGathererTestAccess::getTexts( gatherer ).empty() );
    SW_REQUIRE_EQUAL( size_t( 2 ), TextGathererTestAccess::getIssues( gatherer ).size() ); // name 은 두 원소에 있어도 한 번이다
    SW_EXPECT_TRUE( TextGathererTestAccess::getIssues( gatherer )[0]._severity == LogLevel::Warning );
    SW_EXPECT_TRUE( StringUtil::contains( TextGathererTestAccess::getIssues( gatherer )[0]._message, "<Upgrade name>" ) );
    SW_EXPECT_TRUE( StringUtil::contains( TextGathererTestAccess::getIssues( gatherer )[1]._message, "<Upgrade description>" ) );

    // 카탈로그 루트가 아닌 문서는 보지 않는다(원문 표 · 손으로 읽는 설정)
    TextGatherer otherGatherer;
    LocalizationTools::gatherAssetFile( LocalizationProject{}, otherGatherer, "<Notes><Note name=\"Iron Tongue\"/></Notes>", "game/test/t.notes.xml" );
    SW_EXPECT_TRUE( TextGathererTestAccess::getIssues( otherGatherer ).empty() );
}

/** @brief [LocalizationToolsTest] 규칙 줄이 있으면 경고 없이 모으고(`Text`), 번역하지 않는 값은 `NotText` 줄이 경고만 끈다 */
SW_TEST_CASE( LocalizationToolsTest, CatalogRulesGatherTextAndExemptNotText )
{
    LocalizationProject project;
    SW_REQUIRE_TRUE( project.loadFromDetachedText( "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables>"
                                                   "<assetRules><rule files=\".runupgrades.xml\" attribute=\"name\" type=\"Text\" context=\"Upgrade name\"><elements><item>Upgrade</item></elements></rule>"
                                                   "<rule files=\".runupgrades.xml\" attribute=\"description\" type=\"NotText\"><elements><item>Upgrade</item></elements></rule></assetRules>"
                                                   "</LocalizationProject>",
                                                   "t.locproject.xml" )
                         .has_value() );
    const string catalogText = "<RunUpgradeCatalog><Upgrade id=\"iron_tongue\" name=\"Iron Tongue\" description=\"Strikes twice\"/></RunUpgradeCatalog>";
    TextGatherer gatherer;
    LocalizationTools::gatherAssetFile( project, gatherer, catalogText, "game/test/t.runupgrades.xml" );

    SW_EXPECT_TRUE( TextGathererTestAccess::getIssues( gatherer ).empty() );
    SW_REQUIRE_EQUAL( size_t( 1 ), TextGathererTestAccess::getTexts( gatherer ).size() );
    SW_EXPECT_EQUAL( string( "Iron Tongue" ), TextGathererTestAccess::getTexts( gatherer )[0]._key );
}

/** @brief [LocalizationToolsTest] `TextList` 줄은 쉼표로 이은 화면 글을 낱말마다 모은다(앞뒤 공백 · 빈 칸은 뺀다) — 선택지 목록(`listChoice`)이 통째로 한 글이 되거나 번역 밖에 남지 않는다 */
SW_TEST_CASE( LocalizationToolsTest, TextListRuleGathersEachItem )
{
    LocalizationProject project;
    SW_REQUIRE_TRUE( project.loadFromDetachedText( "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables>"
                                                   "<assetRules><rule files=\".contentrules.xml\" attribute=\"listChoice\" type=\"TextList\" context=\"Rule choice\"><elements><item>Rule</item></elements></rule>"
                                                   "<rule files=\".contentrules.xml\" attribute=\"name\" type=\"Text\"><elements><item>Rule</item></elements></rule></assetRules>"
                                                   "</LocalizationProject>",
                                                   "t.locproject.xml" )
                         .has_value() );
    const string catalogText = "<ContentRuleCatalog><Rule id=\"difficulty\" name=\"Room difficulty\" listChoice=\"Easy,  Normal ,, Hard\"/></ContentRuleCatalog>";
    TextGatherer gatherer;
    LocalizationTools::gatherAssetFile( project, gatherer, catalogText, "game/test/t.contentrules.xml" );

    SW_EXPECT_TRUE( TextGathererTestAccess::getIssues( gatherer ).empty() );
    vector<string> listKey;
    for ( const auto& text : TextGathererTestAccess::getTexts( gatherer ) )
    {
        listKey.push_back( text._key );
    }
    for ( const utf8* const pExpected : { "Easy", "Normal", "Hard", "Room difficulty" } )
    {
        SW_EXPECT_TRUE_MSG( VectorUtil::contains( listKey, string( pExpected ) ), pExpected );
    }
    SW_EXPECT_EQUAL( size_t( 4 ), listKey.size() );
}

/** @brief [LocalizationToolsTest] 허브 프로젝트의 수집 규칙은 게임 규칙의 선택지 · 분류와 갈림길 판의 방 종류를 모은다 — 빠지면 화면에 영어 원문이 그대로 남는다 */
SW_TEST_CASE( LocalizationToolsTest, HubProjectGathersRuleChoicesAndRoomKinds )
{
    LocalizationProject project;
    SW_REQUIRE_TRUE( project.loadFromFile( ProcessRoots::get()._content.join( "game/hub/resource/localization/hub/hub.locproject.xml" ) ).has_value() );
    TextGatherer gatherer;
    LocalizationTools::gatherAssetFile( project, gatherer, "<ContentRuleCatalog><Rule id=\"a\" category=\"Play\" listChoice=\"Off, Reduced\"/></ContentRuleCatalog>", "game/test/t.contentrules.xml" );
    LocalizationTools::gatherAssetFile( project, gatherer, "<ActionPlatformer><Room id=\"b\" type=\"Kitchen\"/></ActionPlatformer>", "game/test/t.actionplatformer.xml" );

    vector<string> listKey;
    for ( const auto& text : TextGathererTestAccess::getTexts( gatherer ) )
    {
        listKey.push_back( text._key );
    }
    for ( const utf8* const pExpected : { "Play", "Off", "Reduced", "Kitchen" } )
    {
        SW_EXPECT_TRUE_MSG( VectorUtil::contains( listKey, string( pExpected ) ), pExpected );
    }
}

/**
 * @brief [LocalizationToolsTest] 기대는 프로젝트의 수집 규칙도 함께 쓴다 — 개발 전용 글을 모으는 hub_dev 는 규칙을 적지 않고 hub 의 규칙으로 카탈로그 이름을 모은다
 * @details 변이: 기대는 프로젝트의 규칙을 옮기지 않으면 개발 카탈로그의 이름이 표에서 빠지고(`_listRemoved`) 규칙 없는 글 경고가 남는다. 표가 낡으면(`_bOutOfDate`) `App --gather-text` 로 다시 쓴다.
 */
SW_TEST_CASE( LocalizationToolsTest, HubDevProjectUsesTheRulesItDependsOn )
{
    LocalizationGatherResult result;
    SW_REQUIRE_TRUE( LocalizationToolsTestAccess::gatherProject( "dev/game/localization/hub_dev/hub_dev.locproject.xml", ProcessRoots::get()._project, WriteMode::CheckOnly, result ) );
    SW_EXPECT_FALSE( result._bOutOfDate );
    SW_EXPECT_TRUE( result._report._listRemoved.empty() );
    for ( const TextGatherIssue& issue : result._report._listIssue )
    {
        SW_EXPECT_TRUE_MSG( false, issue._message.c_str() );
    }
}

SW_TEST_FILE_END()
