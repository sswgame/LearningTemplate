// LocalizationToolsTest — 글 수집(`--gather-text`)이 표를 쓰지 못하면 수집 오류로 남는다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/PathText.h"

#include "Editor/Common/Localization/LocalizationTools.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLocalizationTools )

using namespace sw;

namespace
{
    /** @brief 한 경로만 쓰기를 거절하는 쓰기 게이트입니다(`FileWritePolicy::registerWriteFilter` 는 함수 포인터만 받아 경로를 정적 칸에 둔다). */
    struct GatherRefusedWrite
    {
        static inline string s_refusedPath{};

        static expected<void> refuse( const FileWriteTarget& target )
        {
            const string_view path = target.getPath().str();
            if ( PathText::isSameDiskPath( path, s_refusedPath ) )
                return sw::unexpected( Error{ ErrorKind::AccessDenied, "refused by the test", path } );
            return {};
        }
    };
} // namespace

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

    GatherRefusedWrite::s_refusedPath                     = tablePath.str();
    const FileWritePolicy::WriteFilterSubscription filter = FileWritePolicy::registerWriteFilter( &GatherRefusedWrite::refuse );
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

SW_TEST_FILE_END()
