#include "pch.h"

#include "Core/Base/ReadResult.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"

#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Automation/Runner/AutomationTestImage.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAutomationGolden )

using namespace sw;

namespace
{
    /** @struct AutomationGoldenUtilTestAccess @brief `AutomationGoldenUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationGoldenUtilTestAccess
    {
        static constexpr const utf8* kReadRecordingCommit = "readRecordingCommit";

        static expected<string> readRecordingCommit( const expected<int32>& exitCode, string_view firstLine ) { return test::ReflectedMethod<expected<string>( const expected<int32>&, string_view )>::callStatic<AutomationGoldenUtil>( kReadRecordingCommit, exitCode, firstLine ); }
    };

    struct AutomationGoldenTestUtil
    {
        static constexpr AutomationImageThreshold kMeasure{ 12, 96 };
        static constexpr AutomationGoldenLimits   kLimits{ 0.01, 0.005, 16 };
        static constexpr float64                  kNearLimitRatio = 0.5;
        static constexpr string_view              kPolicyText =
            R"({ "_measure": { "_differingMinDistance": 12, "_deepMinDistance": 96 }, "_limits": { "_maxDifferingFraction": 0.01, "_maxMeanDistance": 0.005, "_maxDeepRegionPixels": 16 }, "_nearLimitRatio": 0.5, "_advanceDrawnFrames": 16 })";

        static GoldenResult compareAgainstGolden( const AutomationImage& actual, const AutomationImage& golden )
        {
            const expected<AutomationImageDifference> difference = AutomationImage::compare( actual, golden, kMeasure );
            SW_EXPECT_TRUE( difference.has_value() );
            return difference.has_value() ? AutomationGoldenUtil::evaluate( *difference, kLimits, kNearLimitRatio ) : GoldenResult::Fail;
        }
    };
    using Util = AutomationGoldenTestUtil;
} // namespace

/** @brief [AutomationGoldenTest] 넓고 얕은 차이(모든 화소가 1 씩 — 디더 · 반올림)는 통과하고, 작고 깊은 덩어리(전체의 0.3 % 인 마젠타 5×5)는 비율 문턱 아래여도 진다 */
SW_TEST_CASE( AutomationGoldenTest, WideShallowPassesNarrowDeepFails )
{
    const AutomationImage golden = test::AutomationTestImage::makeFilled( 160, 60, 100 );

    AutomationImage shallow = golden;
    for ( size_t byteIndex = 0; byteIndex < shallow._listRGB.size(); ++byteIndex )
    {
        shallow._listRGB[byteIndex] = static_cast<uint8>( byteIndex % 3u == 0u ? 101 : 100 ); // 모든 화소가 빨강 1 차이 — 전부 다르지만 "다른 화소" 문턱 아래
    }
    SW_EXPECT_TRUE( Util::compareAgainstGolden( shallow, golden ) == GoldenResult::Pass );

    AutomationImage blob = golden;
    for ( uint32 y = 10; y < 15; ++y )
    {
        for ( uint32 x = 20; x < 25; ++x )
        {
            uint8* pPixel = &blob._listRGB[( static_cast<size_t>( y ) * blob._width + x ) * 3u];
            pPixel[0]     = 255;
            pPixel[1]     = 0;
            pPixel[2]     = 255;
        }
    }
    const expected<AutomationImageDifference> blobDifference = AutomationImage::compare( blob, golden, Util::kMeasure );
    SW_REQUIRE_TRUE( blobDifference.has_value() );
    SW_EXPECT_TRUE( blobDifference->_differingFraction <= Util::kLimits._maxDifferingFraction ); // 옛 한 식은 지나갔다
    SW_EXPECT_EQUAL( 25u, blobDifference->_largestDeepRegionPixels );
    SW_EXPECT_TRUE( AutomationGoldenUtil::evaluate( *blobDifference, Util::kLimits, Util::kNearLimitRatio ) == GoldenResult::Fail );
}

/** @brief [AutomationGoldenTest] 판정은 한 식이다 — 한 축이라도 상한을 넘으면 Fail, 한 축이라도 상한의 절반을 넘으면 PassNearLimit, 아니면 Pass */
SW_TEST_CASE( AutomationGoldenTest, ResultPerAxis )
{
    const auto evaluate = []( float64 fraction, float64 mean, uint32 region )
    { return AutomationGoldenUtil::evaluate( AutomationImageDifference{ fraction, mean, region }, Util::kLimits, Util::kNearLimitRatio ); };
    SW_EXPECT_TRUE( evaluate( 0.0, 0.0, 0 ) == GoldenResult::Pass );
    SW_EXPECT_TRUE( evaluate( 0.005, 0.0025, 8 ) == GoldenResult::Pass );        // 절반 그대로는 근접이 아니다
    SW_EXPECT_TRUE( evaluate( 0.0099, 0.0, 0 ) == GoldenResult::PassNearLimit ); // 오늘의 0.99 %
    SW_EXPECT_TRUE( evaluate( 0.0, 0.004, 0 ) == GoldenResult::PassNearLimit );
    SW_EXPECT_TRUE( evaluate( 0.0, 0.0, 9 ) == GoldenResult::PassNearLimit );
    SW_EXPECT_TRUE( evaluate( 0.01, 0.005, 16 ) == GoldenResult::PassNearLimit ); // 상한 그대로는 통과
    SW_EXPECT_TRUE( evaluate( 0.0102, 0.0, 0 ) == GoldenResult::Fail );           // 다음 실행의 1.02 %
    SW_EXPECT_TRUE( evaluate( 0.0, 0.0051, 0 ) == GoldenResult::Fail );
    SW_EXPECT_TRUE( evaluate( 0.0, 0.0, 17 ) == GoldenResult::Fail );
}

/** @brief [AutomationGoldenTest] 기록 모드는 근접 · 실패 · 없는 · 크기가 다른 골든을 다시 쓰고 통과는 둔다. 일반 실행은 근접을 알리기만 하고 진 것만 실패다 */
SW_TEST_CASE( AutomationGoldenTest, RecordModeRewritesNearLimit )
{
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::PassNearLimit, test::BaselineWriteMode::All ) == GoldenAction::Write );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::Fail, test::BaselineWriteMode::All ) == GoldenAction::Write );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Missing, GoldenResult::Fail, test::BaselineWriteMode::All ) == GoldenAction::Write );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::SizeChanged, test::BaselineWriteMode::All ) == GoldenAction::Write );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::Pass, test::BaselineWriteMode::All ) == GoldenAction::Keep );

    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::Pass, test::BaselineWriteMode::Off ) == GoldenAction::Keep );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::PassNearLimit, test::BaselineWriteMode::Off ) == GoldenAction::KeepNearLimit );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::Fail, test::BaselineWriteMode::Off ) == GoldenAction::Fail );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Missing, GoldenResult::Fail, test::BaselineWriteMode::Off ) == GoldenAction::FailMissing );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::SizeChanged, test::BaselineWriteMode::Off ) == GoldenAction::FailUnreadable );

    SW_EXPECT_TRUE( string_view{ AutomationGoldenUtil::describeWriteReason( ReadResult::Read, GoldenResult::PassNearLimit ) } == "near-limit" );
    SW_EXPECT_TRUE( string_view{ AutomationGoldenUtil::describeWriteReason( ReadResult::Missing, GoldenResult::Fail ) } == "missing" );
}

/** @brief [AutomationGoldenTest] 없는 것만 쓰는 실행(`changed` 단계)은 없는 골든만 쓰고 지며, 있는 골든은 근접 · 실패 · 크기 달라짐이어도 덮지 않고 일반 실행처럼 판정한다 */
SW_TEST_CASE( AutomationGoldenTest, RecordMissingWritesOnlyMissing )
{
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Missing, GoldenResult::Fail, test::BaselineWriteMode::Missing ) == GoldenAction::WriteMissing );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::Pass, test::BaselineWriteMode::Missing ) == GoldenAction::Keep );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::PassNearLimit, test::BaselineWriteMode::Missing ) == GoldenAction::KeepNearLimit );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::Fail, test::BaselineWriteMode::Missing ) == GoldenAction::Fail );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Read, GoldenResult::SizeChanged, test::BaselineWriteMode::Missing ) == GoldenAction::FailUnreadable );
}

/** @brief [AutomationGoldenTest] 있는데 읽지 못한 골든(잠김 · 깨진 PPM)은 없는 골든으로 치지 않는다 — 어느 기록 모드도 덮지 않고 진다 */
SW_TEST_CASE( AutomationGoldenTest, UnreadableGoldenIsNeverWritten )
{
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Invalid, GoldenResult::Fail, test::BaselineWriteMode::All ) == GoldenAction::FailUnreadable );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Invalid, GoldenResult::Fail, test::BaselineWriteMode::Missing ) == GoldenAction::FailUnreadable );
    SW_EXPECT_TRUE( AutomationGoldenUtil::decide( ReadResult::Invalid, GoldenResult::Fail, test::BaselineWriteMode::Off ) == GoldenAction::FailUnreadable );
}

/** @brief [AutomationGoldenTest] 정책은 칸 일곱이 모두 있어야 하고 범위 안이어야 한다 — 기본값으로 떨어지지 않는다 */
SW_TEST_CASE( AutomationGoldenTest, PolicyNeedsEveryField )
{
    const expected<AutomationGoldenPolicy> policy = ConfigSubsystem::parseConfig<AutomationGoldenPolicy>( Util::kPolicyText, "test" );
    SW_REQUIRE_TRUE( policy.has_value() );
    SW_EXPECT_EQUAL( 96u, policy->_measure._deepMinDistance );
    SW_EXPECT_EQUAL( 16u, policy->_limits._maxDeepRegionPixels );
    SW_EXPECT_NEAR( 0.5, policy->_nearLimitRatio, 0.0 );
    SW_EXPECT_EQUAL( 16u, policy->_advanceDrawnFrames );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" ); // 빠진 칸은 초기값 0 으로 남아 범위 검사에도 걸린다
    SW_EXPECT_LOG( "Serialization.OrphanValue" );     // 안의 칸을 읽지 못하면 `_measure` 자체도 모르는 키로 알린다
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<AutomationGoldenPolicy>( R"({ "_measure": { "_differingMinDistance": 12 } })", "test" ).has_value() );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<AutomationGoldenPolicy>( R"({ "_nearLimitRato": 0.5 })", "test" ).has_value() ); // 오타가 조용히 지나가지 않는다
    const string outOfRange =
        R"({ "_measure": { "_differingMinDistance": 12, "_deepMinDistance": 8 }, "_limits": { "_maxDifferingFraction": 0.01, "_maxMeanDistance": 0.005, "_maxDeepRegionPixels": 16 }, "_nearLimitRatio": 0.5, "_advanceDrawnFrames": 16 })";
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<AutomationGoldenPolicy>( outOfRange, "test" ).has_value() );
}

/** @brief [AutomationGoldenTest] 저장소의 정책 파일이 읽힌다(시나리오의 이미지 단언이 모두 이것을 읽는다) */
SW_TEST_CASE( AutomationGoldenTest, ProjectPolicyLoads )
{
    const expected<AutomationGoldenPolicy> policy = ConfigSubsystem::readConfig( AutomationGoldenPolicy::kConfigFile );
    SW_EXPECT_TRUE_MSG( policy.has_value(), policy.has_value() ? "" : string( policy.error().message() ).c_str() );
}

/**
 * @brief [AutomationGoldenTest] 골든 폴더는 콘텐츠 밖 픽스처 도메인 아래에 시나리오 폴더를 비춘 자리이고, 골든 이름과 메타 이름, 메타 글이 JSON 으로 다시 읽힌다
 * @details 변이: 골든 폴더를 시나리오 옆(`dev/game/automation/x/golden`)으로 되돌리면 첫 단언이 진다 — 그 자리는 팩에 굽는 콘텐츠다.
 */
SW_TEST_CASE( AutomationGoldenTest, NamesAndMeta )
{
    const string folderID = AutomationGoldenUtil::makeGoldenFolderID( "dev/game/automation/x/view.scenario.xml" );
    SW_EXPECT_EQUAL( string( "fixture/golden/dev/game/automation/x" ), folderID );
    const string goldenID = AutomationGoldenUtil::makeGoldenID( folderID, "game.x.view", "front", "dx12", ".linux" );
    SW_EXPECT_TRUE( goldenID == "fixture/golden/dev/game/automation/x/game.x.view.front.dx12.linux.ppm" );
    SW_EXPECT_TRUE( AutomationGoldenUtil::makeMetaID( goldenID ) == "fixture/golden/dev/game/automation/x/game.x.view.front.dx12.linux.golden.json" );

    AutomationGoldenUtil::Meta meta;
    meta._scenarioID = "dev/game/automation/x/view.scenario.xml";
    meta._backendTag = "dx12";
    meta._platform   = "windows";
    meta._commit     = "0123456789abcdef-dirty";
    meta._reason     = "near-limit";
    meta._bMeasured  = true;
    meta._difference = AutomationImageDifference{ 0.0099, 0.001, 3 };
    meta._limits     = Util::kLimits;
    meta._width      = 160;
    meta._height     = 90;
    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( AutomationGoldenUtil::makeMetaText( meta ), "meta" ) );
    const JSONValue root = document.getRoot();
    SW_EXPECT_TRUE( root.get( "scenario" ).read<string>().value_or( string() ) == meta._scenarioID ); // 스크립트(golden_names.find_golden_scenario)가 이 칸으로 시나리오를 고른다
    SW_EXPECT_TRUE( root.get( "commit" ).read<string>().value_or( string() ) == meta._commit );
    SW_EXPECT_TRUE( root.get( "reason" ).read<string>().value_or( string() ) == "near-limit" );
    SW_EXPECT_EQUAL( 3u, root.get( "previousDifference" ).get( "largestDeepRegionPixels" ).read<uint32>().value_or( 0u ) );
}

/** @brief [AutomationGoldenTest] 기록 커밋을 못 구하면 골든을 쓰지 않고 까닭을 말한다 — git 을 못 띄움(PATH) · 저장소 아님 · 빈 출력이 서로 다른 문장이다 */
SW_TEST_CASE( AutomationGoldenTest, RecordingCommitNeedsGit )
{
    const expected<int32>  launchFailed = sw::unexpected( Error{ Error::Type::ExternalFailure, "could not launch the command", "git describe" } );
    const expected<string> notStarted   = AutomationGoldenUtilTestAccess::readRecordingCommit( launchFailed, "" );
    SW_REQUIRE_FALSE( notStarted.has_value() );
    SW_EXPECT_TRUE( notStarted.error().message().find( "not on PATH" ) != string_view::npos );
    // -1 로 끝난 git 은 띄우기 실패가 아니라 git 의 실패다(형식으로 갈린다)
    SW_EXPECT_TRUE( AutomationGoldenUtilTestAccess::readRecordingCommit( expected<int32>( -1 ), "" ).error().message().find( "work tree" ) != string_view::npos );

    const expected<string> notRepository = AutomationGoldenUtilTestAccess::readRecordingCommit( expected<int32>( 128 ), "fatal: not a git repository" );
    SW_REQUIRE_FALSE( notRepository.has_value() );
    SW_EXPECT_TRUE( notRepository.error().message().find( "work tree" ) != string_view::npos );
    SW_EXPECT_TRUE( notRepository.error().detail().find( "not a git repository" ) != string_view::npos );

    SW_EXPECT_FALSE( AutomationGoldenUtilTestAccess::readRecordingCommit( expected<int32>( 0 ), "" ).has_value() );
    SW_EXPECT_TRUE( AutomationGoldenUtilTestAccess::readRecordingCommit( expected<int32>( 0 ), "0123abcd-dirty" ).value_or( string() ) == "0123abcd-dirty" );
}

SW_TEST_FILE_END()
