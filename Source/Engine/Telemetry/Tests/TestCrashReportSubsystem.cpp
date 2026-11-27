#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Telemetry/CrashReportSubsystem.h"
#include "Engine/Telemetry/ICrashReportUploader.h"

using namespace sw;

namespace
{
    /** @brief 크래시 폴더 · 묶음 폴더를 케이스 자리에 세운 서비스입니다(지금 세션은 "current"). */
    struct CrashReportSubsystemTest
    {
        CrashReportSubsystem _service;
        AbsolutePath         _crashFolder;
        AbsolutePath         _reportsFolder;

        CrashReportSubsystemTest()
            : _service{}
            , _crashFolder{ test::makeScratchPath( "crash" ) }
            , _reportsFolder{ test::makeScratchPath( "reports" ) }
        {
            (void)FileUtil::ensureDirectoryExists( _crashFolder );
            _service.initialize( _crashFolder, _reportsFolder, "current" );
        }

        /** @brief 지난 실행 @p sessionID 가 남겼을 파일(컨텍스트 · 덤프 · 빵부스러기 · 그 세션의 로그)을 놓습니다. */
        void placeCrash( string_view sessionID ) const
        {
            StringBuilder<constant::buffer::kMax128> fileName;
            fileName.appendFormat( "crash_%#.txt", sessionID );
            (void)FileUtil::writeTextFile( _crashFolder.join( fileName.view() ), "reason : boom\nBuildID : b1\n" );
            fileName.clear();
            fileName.appendFormat( "crash_%#.dmp", sessionID );
            (void)FileUtil::writeTextFile( _crashFolder.join( fileName.view() ), "dump" );
            fileName.clear();
            fileName.appendFormat( "crash_%#.breadcrumbs.txt", sessionID );
            (void)FileUtil::writeTextFile( _crashFolder.join( fileName.view() ), "one\ntwo\n" );
            fileName.clear();
            fileName.appendFormat( "App_%#.txt", sessionID );
            (void)FileUtil::writeTextFile( _crashFolder.join( fileName.view() ), "session log" );
        }

        [[nodiscard]] AbsolutePath makeBundleFile( string_view sessionID, string_view fileName ) const
        {
            StringBuilder<constant::buffer::kMax128> bundleName;
            bundleName.appendFormat( "crash_%#", sessionID );
            return _reportsFolder.join( bundleName.view() ).join( fileName );
        }

        /** @brief 묶음 하나뿐일 때 그 요약입니다. */
        [[nodiscard]] CrashReportSummary readOnlyReport() const
        {
            vector<CrashReportSummary> listReport;
            _service.collectReports( listReport );
            return listReport.size() == 1 ? listReport[0] : CrashReportSummary{};
        }
    };

    /** @brief 정해 둔 결과를 돌려주고 받은 묶음을 기억하는 업로더입니다. */
    class FakeCrashReportUploader final : public ICrashReportUploader
    {
    public:
        vector<CrashReportUploadBundle> _listBundle;
        CrashReportUploadResult         _result;

        explicit FakeCrashReportUploader( CrashReportUploadResult result )
            : _listBundle{}
            , _result{ result }
        {
        }

        CrashReportUploadResult upload( const CrashReportUploadBundle& bundle ) override
        {
            _listBundle.push_back( bundle );
            return _result;
        }
    };
} // namespace

// 지난 세션의 파일이 묶음으로 옮겨 가고, 지금 세션은 건드리지 않으며, 다시 묶지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, CollectMovesCrashFilesAndSkipsTheCurrentSession )
{
    placeCrash( "old" );
    placeCrash( "current" );

    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    SW_EXPECT_FALSE( FileUtil::exists( _crashFolder.join( "crash_old.txt" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( _crashFolder.join( "crash_old.dmp" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( _crashFolder.join( "crash_current.txt" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( _crashFolder.join( "App_old.txt" ) ) ); // 로그는 복사다 - 로그 폴더의 것은 로그 정리가 맡는다
    SW_EXPECT_TRUE( FileUtil::exists( makeBundleFile( "old", "crash.dmp" ) ) );
    string log;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( makeBundleFile( "old", "last.log" ), log ).has_value() );
    SW_EXPECT_EQUAL( log, string( "session log" ) );

    const CrashReportSummary report = readOnlyReport();
    SW_EXPECT_EQUAL( report._sessionID, string( "old" ) );
    SW_EXPECT_EQUAL( report._reason, string( "boom" ) );
    SW_EXPECT_EQUAL( report._buildID, string( "b1" ) );
    SW_EXPECT_TRUE( report._state == CrashReportState::Local ); // 기본은 기계 안에만
    SW_EXPECT_EQUAL( _service.countPendingUploads(), 0u );

    SW_EXPECT_EQUAL( _service.collectNewCrashes(), 0u );
}

// 물은 묶음에는 한 번만 답할 수 있다.
SW_TEST_CASE_F( CrashReportSubsystemTest, DecideAnswersOnlyAWaitingBundle )
{
    _service.setConsent( CrashReportConsent::Ask );
    placeCrash( "declined" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::AwaitingDecision );

    SW_EXPECT_TRUE( _service.decide( "declined", false ) );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Declined );
    SW_EXPECT_FALSE( _service.decide( "declined", true ) );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Declined );
}

// 철회는 보낼 줄의 묶음을 기계 안으로 돌리고, 그렇게 돌아온 묶음은 `send` 로 바꿔도 소급해 보내지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ConsentChangeAppliesToExistingBundles )
{
    _service.setConsent( CrashReportConsent::Ask );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    _service.setConsent( CrashReportConsent::Send );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Queued );
    SW_EXPECT_EQUAL( _service.countPendingUploads(), 1u );

    _service.setConsent( CrashReportConsent::Local );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Local );

    _service.setConsent( CrashReportConsent::Send );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Local );
    SW_EXPECT_EQUAL( _service.countPendingUploads(), 0u );
}

// 받는 쪽이 받으면 큰 덤프만 지우고 "무엇을 보냈나" 는 남긴다. 다시 올리지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReporterSendsQueuedBundleOnce )
{
    _service.setConsent( CrashReportConsent::Send );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    FakeCrashReportUploader uploader( CrashReportUploadResult::Sent );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 1u );

    SW_REQUIRE_EQUAL( uploader._listBundle.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( uploader._listBundle[0]._sessionID, string( "old" ) );
    SW_EXPECT_EQUAL( uploader._listBundle[0]._listFilePath.size(), size_t{ 4 } ); // crash.txt · crash.dmp · crash.breadcrumbs.txt · last.log
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Sent );
    SW_EXPECT_FALSE( FileUtil::exists( makeBundleFile( "old", "crash.dmp" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeBundleFile( "old", "crash.txt" ) ) );

    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
    SW_EXPECT_EQUAL( uploader._listBundle.size(), size_t{ 1 } );
}

// 실패는 시도 수만 올리고, 상한에 닿으면 더 올리지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReporterStopsAtTheAttemptLimit )
{
    _service.setConsent( CrashReportConsent::Send );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    FakeCrashReportUploader uploader( CrashReportUploadResult::Failed );
    for ( uint32 attempt = 0; attempt < CrashReportSubsystem::kMaxAttempts + 2; ++attempt )
    {
        SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
    }

    SW_EXPECT_EQUAL( uploader._listBundle.size(), size_t{ CrashReportSubsystem::kMaxAttempts } );
    SW_EXPECT_EQUAL( readOnlyReport()._attempts, CrashReportSubsystem::kMaxAttempts );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Queued );
    SW_EXPECT_TRUE( FileUtil::exists( makeBundleFile( "old", "crash.dmp" ) ) );
    SW_EXPECT_EQUAL( _service.countPendingUploads(), 0u );
}

// 묶음은 상한까지만 남는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReportCapRemovesTheExtraBundles )
{
    const uint32 count = CrashReportSubsystem::kMaxReports + 2;
    for ( uint32 index = 0; index < count; ++index )
    {
        fixed_string<constant::buffer::kMax32> sessionID;
        formatstring( sessionID.data(), sessionID.capacity(), "s%#", index );
        placeCrash( sessionID );
    }

    SW_EXPECT_EQUAL( _service.collectNewCrashes(), count );

    vector<CrashReportSummary> listReport;
    _service.collectReports( listReport );
    SW_EXPECT_EQUAL( static_cast<uint32>( listReport.size() ), CrashReportSubsystem::kMaxReports );
}

// 다른 프로세스의 보관 개수 정리가 목록을 읽은 뒤에 묶음을 지울 수 있다. 사라진 묶음은 오류 로그 없이 "없음" 이다(로그가 나면 이 테스트가 진다).
SW_TEST_CASE_F( CrashReportSubsystemTest, BundleThatVanishedIsNotAnError )
{
    SW_REQUIRE_TRUE( FileUtil::ensureDirectoryExists( _reportsFolder.join( "crash_gone" ) ).has_value() );

    vector<CrashReportSummary> listReport;
    _service.collectReports( listReport );
    SW_EXPECT_TRUE( listReport.empty() );
    SW_EXPECT_FALSE( _service.decide( "gone", true ) );
    SW_EXPECT_FALSE( _service.decide( "neverThere", true ) );

    FakeCrashReportUploader uploader( CrashReportUploadResult::Sent );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
}

SW_TEST_CASE( CrashReportSubsystemTest, ConsentTextParses )
{
    CrashReportConsent consent = CrashReportConsent::Local;
    SW_EXPECT_TRUE( parseCrashReportConsent( "send", consent ) );
    SW_EXPECT_TRUE( consent == CrashReportConsent::Send );
    SW_EXPECT_TRUE( parseCrashReportConsent( toString( CrashReportConsent::Ask ), consent ) );
    SW_EXPECT_TRUE( consent == CrashReportConsent::Ask );
    SW_EXPECT_FALSE( parseCrashReportConsent( "yes", consent ) );
}
