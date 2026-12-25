// LocalizationToolsTest — 글 수집(`--gather-text`)이 표를 쓰지 못하면 수집 오류로 남는다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"

#include "Editor/Common/Localization/LocalizationTools.h"

#include "Engine/Text/Localization/LocalizationProject.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/ScopedRefusedWrite.h"

SW_TEST_FILE_BEGIN( TestLocalizationTools )

using namespace sw;

/**
 * @brief [LocalizationToolsTest] 바뀐 원문 표를 쓰지 못한 수집은 오류를 보고에 남긴다 — 없으면 `--gather-text` 가 종료 코드 0 으로 끝나 낡은 표가 남은 줄 몰랐다
 */
SW_TEST_CASE( LocalizationToolsTest, AnUnwrittenSourceTableIsAGatherError )
{
    const AbsolutePath folder      = test::makeScratchPath( "SwGatherRefusedTable" );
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
    SW_REQUIRE_TRUE( LocalizationTools::gatherProject( projectPath.str(), folder, WriteMode::Apply, result ) );
    SW_EXPECT_FALSE( result._bWritten );
    SW_EXPECT_TRUE( result._report.hasErrors() ); // `runGatherCommand` 의 종료 코드가 이것을 본다

    string afterText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( tablePath, afterText ).has_value() );
    SW_EXPECT_TRUE( afterText == tableText );
    (void)FileUtil::removeFolder( folder );
}

/** @brief [LocalizationToolsTest] 대화 그래프의 증거 이름 · 설명(Localizable)도 모은다 — 빠지면 법정 기록이 번역되지 않는다 */
SW_TEST_CASE( LocalizationToolsTest, DialogueEvidenceTextIsGathered )
{
    const string dialogueText = "<DialogueGraphAsset><_listEvidence><DialogueRecordItem _id=\"receipt\" _name=\"Oil receipt\">"
                                "<_listDescription><item>Sold at eleven.</item></_listDescription></DialogueRecordItem></_listEvidence></DialogueGraphAsset>";
    TextGatherer gatherer;
    LocalizationTools::gatherAssetFile( LocalizationProject{}, gatherer, dialogueText, "game/test/court.dialogue.xml" );

    SW_REQUIRE_EQUAL( size_t( 2 ), gatherer.getTexts().size() );
    SW_EXPECT_EQUAL( string( "Oil receipt" ), gatherer.getTexts()[0]._key );
    SW_EXPECT_EQUAL( string( "Sold at eleven." ), gatherer.getTexts()[1]._key );
}

SW_TEST_FILE_END()
