#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/Diagnostics/CrashContextTable.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"
#include "Engine/Network/HTTP/IHTTPClient.h"
#include "Engine/Network/HTTP/SecureURL.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Diagnostics/Telemetry/CrashReportSubsystem.h"
#include "Engine/Diagnostics/Telemetry/ICrashReportUploader.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/UserSettings/UserSettingsSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCrashReportSubsystem )

using namespace sw;

namespace
{
    /** @struct CrashReportStartupSubsystemTestAccess @brief `CrashReportStartupSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CrashReportStartupSubsystemTestAccess
    {
        static constexpr const utf8* kStart = "start";

        static uint32 start( CrashReportSubsystem& crashReports, UserSettingsSubsystem& settings, const AbsolutePath& crashFolder, const AbsolutePath& reporterExecutable ) { return test::ReflectedMethod<uint32( CrashReportSubsystem&, UserSettingsSubsystem&, const AbsolutePath&, const AbsolutePath& )>::callStatic<CrashReportStartupSubsystem>( kStart, crashReports, settings, crashFolder, reporterExecutable ); }
    };

    /** @struct CrashReportSubsystemTestAccess @brief `CrashReportSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CrashReportSubsystemTestAccess
    {
        static constexpr const utf8* kConsentField = "_consent";
        static constexpr const utf8* kDecide = "decide";
        static constexpr const utf8* kCountPendingUploads = "countPendingUploads";

        static CrashReportConsent getConsent( const CrashReportSubsystem& self ) { return test::ReflectedFieldRead::readReference<CrashReportConsent>( self, kConsentField ); }
        static bool               decide( CrashReportSubsystem& self, string_view sessionID, bool bSend ) { return test::ReflectedMethod<bool( string_view, bool )>::call( self, kDecide, sessionID, bSend ); }
        static uint32             countPendingUploads( const CrashReportSubsystem& self ) { return test::ReflectedMethod<uint32()>::call( self, kCountPendingUploads ); }
    };

    /** @brief 크래시 폴더 · 묶음 폴더를 케이스 자리에 세운 서비스입니다(지금 세션은 "current"). */
    struct CrashReportSubsystemTest
    {
        CrashReportSubsystem _service;
        AbsolutePath         _crashFolder;
        AbsolutePath         _reportsFolder;

        CrashReportSubsystemTest()
            : _service{}
            , _crashFolder{ test::TestRunner::makeScratchPath( "crash" ) }
            , _reportsFolder{ test::TestRunner::makeScratchPath( "reports" ) }
        {
            (void)FileUtil::ensureFolderExists( _crashFolder );
            _service.initialize( _crashFolder, _reportsFolder, "current" );
        }

        /** @brief 지난 실행 @p sessionID 가 남겼을 파일(컨텍스트 · 덤프 · 빵부스러기 · 그 세션의 로그)을 놓습니다. */
        void placeCrash( string_view sessionID ) const
        {
            StringBuilder<constant::buffer::kMax128> fileName;
            fileName.appendFormat( "crash_%#.txt", sessionID );
            (void)FileUtil::writeFile( _crashFolder.join( fileName.view() ), "reason : boom\nBuildID : b1\n" );
            fileName.clear();
            fileName.appendFormat( "crash_%#.dmp", sessionID );
            (void)FileUtil::writeFile( _crashFolder.join( fileName.view() ), "dump" );
            fileName.clear();
            fileName.appendFormat( "crash_%#.breadcrumbs.txt", sessionID );
            (void)FileUtil::writeFile( _crashFolder.join( fileName.view() ), "one\ntwo\n" );
            fileName.clear();
            fileName.appendFormat( "App_%#.txt", sessionID );
            (void)FileUtil::writeFile( _crashFolder.join( fileName.view() ), "session log" );
        }

        [[nodiscard]] AbsolutePath makeReportFile( string_view sessionID, string_view fileName ) const
        {
            StringBuilder<constant::buffer::kMax128> reportName;
            reportName.appendFormat( "crash_%#", sessionID );
            return _reportsFolder.join( reportName.view() ).join( fileName );
        }

        /** @brief 묶음 하나뿐일 때 그 요약입니다. */
        [[nodiscard]] CrashReportSubsystem::Summary readOnlyReport() const
        {
            vector<CrashReportSubsystem::Summary> listReport;
            _service.collectReports( listReport );
            return listReport.size() == 1 ? listReport[0] : CrashReportSubsystem::Summary{};
        }
    };

    /** @brief 정해 둔 결과를 돌려주고 받은 묶음을 기억하는 업로더입니다. */
    class FakeCrashReportUploader final : public ICrashReportUploader
    {
    public:
        vector<CrashReportPayload> _listPayload;
        TelemetryUploadResult      _result;

        explicit FakeCrashReportUploader( TelemetryUploadResult result )
            : _listPayload{}
            , _result{ result }
        {
        }

        TelemetryUploadResult upload( const CrashReportPayload& payload ) override
        {
            _listPayload.push_back( payload );
            return _result;
        }
    };

    /** @brief 올리는 도중 게임 프로세스가 동의를 거두는 것을 흉내 내는 업로더입니다. 받는 쪽은 받았다(`Sent`). */
    class LocalConsentUploader final : public ICrashReportUploader
    {
    public:
        explicit LocalConsentUploader( CrashReportSubsystem& service )
            : _pService{ &service }
        {
        }

        TelemetryUploadResult upload( const CrashReportPayload& ) override
        {
            _pService->setConsent( CrashReportConsent::Local );
            return TelemetryUploadResult::Sent;
        }

    private:
        CrashReportSubsystem* _pService;
    };

    /** @brief 보낸 수만 세고 200 으로 답하는 창구입니다. */
    class CountingHTTPClient final : public IHTTPClient
    {
    public:
        int32 _sendCount{ 0 };

        HTTPClientResponse send( const HTTPClientRequest& ) override
        {
            ++_sendCount;
            HTTPClientResponse response;
            response.setStatusCode( HTTPConstant::kStatusOk );
            return response;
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
    SW_EXPECT_TRUE( FileUtil::exists( makeReportFile( "old", "crash.dmp" ) ) );
    string log;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( makeReportFile( "old", "last.log" ), log ).has_value() );
    SW_EXPECT_EQUAL( log, string( "session log" ) );

    const CrashReportSubsystem::Summary report = readOnlyReport();
    SW_EXPECT_EQUAL( report._sessionID, string( "old" ) );
    SW_EXPECT_EQUAL( report._reason, string( "boom" ) );
    SW_EXPECT_EQUAL( report._buildID, string( "b1" ) );
    SW_EXPECT_TRUE( report._state == CrashReportState::Local ); // 기본은 기계 안에만
    SW_EXPECT_EQUAL( CrashReportSubsystemTestAccess::countPendingUploads( _service ), 0u );

    SW_EXPECT_EQUAL( _service.collectNewCrashes(), 0u );
}

/**
 * @brief [CrashReportSubsystemTest] 클라이언트 시동은 텔레메트리 없이 지난 크래시를 묶고 동의를 사용자 설정에서 읽는다 - 텔레메트리가 서지 못해도 크래시는 묶인다
 * @details 음성 대조: 시동이 `TelemetrySubsystem::initializeSubsystem` 안에 있으면 텔레메트리 없이는 묶을 길이 없고, 의존 목록에 텔레메트리가 오른다.
 */
SW_TEST_CASE_F( CrashReportSubsystemTest, ClientStartupBundlesWithoutTelemetry )
{
    const CrashReportStartupSubsystem startup;
    const span<const utf8* const>     listDependency = startup.getSubsystemDependencies();
    SW_REQUIRE_TRUE( listDependency.size() == 1 );
    SW_EXPECT_TRUE( StringUtil::equals( listDependency[0], UserSettingsSubsystem::kSubsystemName ) );

    UserSettingsSubsystem settings;
    SW_REQUIRE_TRUE( UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( settings, "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"privacy\"/>"
                                                                                            "<Setting id=\"telemetry.crashReports\" category=\"privacy\" type=\"Enum\" default=\"ask\">"
                                                                                            "<Option value=\"local\"/><Option value=\"ask\"/><Option value=\"send\"/></Setting></UserSettingsSchema>",
                                                                                  "test" ) );
    placeCrash( "old" );
    SW_EXPECT_EQUAL( CrashReportStartupSubsystemTestAccess::start( _service, settings, AbsolutePath{}, AbsolutePath{} ), 0u ); // 크래시 파일을 쓰지 않는 실행은 할 일이 없다
    SW_REQUIRE_EQUAL( CrashReportStartupSubsystemTestAccess::start( _service, settings, _crashFolder, AbsolutePath{} ), 1u );
    SW_EXPECT_TRUE( _service.getReportsFolder() == _crashFolder.getParent().join( constant::path::kOutputFolders._pCrashes ).join( {} ) );
    SW_EXPECT_TRUE( CrashReportSubsystemTestAccess::getConsent( _service ) == CrashReportConsent::Ask );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::AwaitingDecision );
    _service.shutdown();
}

// 물은 묶음에는 한 번만 답할 수 있다.
SW_TEST_CASE_F( CrashReportSubsystemTest, DecideAnswersOnlyAWaitingReport )
{
    _service.setConsent( CrashReportConsent::Ask );
    placeCrash( "declined" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::AwaitingDecision );

    SW_EXPECT_TRUE( CrashReportSubsystemTestAccess::decide( _service, "declined", false ) );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Declined );
    SW_EXPECT_FALSE( CrashReportSubsystemTestAccess::decide( _service, "declined", true ) );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Declined );
}

// 철회는 보낼 줄의 묶음을 기계 안으로 돌리고, 그렇게 돌아온 묶음은 `send` 로 바꿔도 소급해 보내지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ConsentChangeAppliesToExistingReports )
{
    _service.setConsent( CrashReportConsent::Ask );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    _service.setConsent( CrashReportConsent::Send );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Queued );
    SW_EXPECT_EQUAL( CrashReportSubsystemTestAccess::countPendingUploads( _service ), 1u );

    _service.setConsent( CrashReportConsent::Local );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Local );

    _service.setConsent( CrashReportConsent::Send );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Local );
    SW_EXPECT_EQUAL( CrashReportSubsystemTestAccess::countPendingUploads( _service ), 0u );
}

// 받는 쪽이 받으면 큰 덤프만 지우고 "무엇을 보냈나" 는 남긴다. 다시 올리지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReporterSendsQueuedReportOnce )
{
    _service.setConsent( CrashReportConsent::Send );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    FakeCrashReportUploader uploader( TelemetryUploadResult::Sent );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 1u );

    SW_REQUIRE_EQUAL( uploader._listPayload.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( uploader._listPayload[0]._sessionID, string( "old" ) );
    SW_EXPECT_EQUAL( uploader._listPayload[0]._listFilePath.size(), size_t{ 4 } ); // crash.txt · crash.dmp · crash.breadcrumbs.txt · last.log
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Sent );
    SW_EXPECT_FALSE( FileUtil::exists( makeReportFile( "old", "crash.dmp" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeReportFile( "old", "crash.txt" ) ) );

    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
    SW_EXPECT_EQUAL( uploader._listPayload.size(), size_t{ 1 } );
}

// 실패는 시도 수만 올리고, 상한에 닿으면 더 올리지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReporterStopsAtTheAttemptLimit )
{
    _service.setConsent( CrashReportConsent::Send );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    FakeCrashReportUploader uploader( TelemetryUploadResult::Failed );
    for ( uint32 attempt = 0; attempt < CrashReportSubsystem::kMaxAttempts + 2; ++attempt )
    {
        SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
    }

    SW_EXPECT_EQUAL( uploader._listPayload.size(), size_t{ CrashReportSubsystem::kMaxAttempts } );
    SW_EXPECT_EQUAL( readOnlyReport()._attempts, CrashReportSubsystem::kMaxAttempts );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Queued );
    SW_EXPECT_TRUE( FileUtil::exists( makeReportFile( "old", "crash.dmp" ) ) );
    SW_EXPECT_EQUAL( CrashReportSubsystemTestAccess::countPendingUploads( _service ), 0u );
}

// 오용: 올리는 동안 게임 프로세스가 동의를 거두면(Local), 보고 프로세스가 결과를 쓰며 그 철회를 Sent 로 덮고 덤프를 지웠다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReporterKeepsAWithdrawalMadeDuringUpload )
{
    _service.setConsent( CrashReportConsent::Send );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );

    LocalConsentUploader uploader( _service );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Local );
    SW_EXPECT_TRUE( FileUtil::exists( makeReportFile( "old", "crash.dmp" ) ) );
}

// 오용: 매니페스트는 디스크의 글이라 `files[].name` 에 `..` 를 적으면 묶음 밖 파일을 읽어 올렸다. 묶기가 쓰는 이름이 아니면 묶음째 보내지 않는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReporterRejectsFilesOutsideTheReportFolder )
{
    SW_EXPECT_LOG( "CrashReport.ManifestFileRejected" );
    _service.setConsent( CrashReportConsent::Send );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    const AbsolutePath manifestPath = makeReportFile( "old", CrashReportSubsystem::kManifestFileName );
    string             text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( manifestPath, text ).has_value() );
    JSONDocument manifest;
    SW_REQUIRE_TRUE( manifest.tryParse( text ) );
    manifest.getRoot().get( "files" ).at( size_t{ 0 } ).set( "name" ).setString( "../../crash/App_old.txt" );
    SW_REQUIRE_TRUE( manifest.saveToFile( manifestPath, 2 ) );

    FakeCrashReportUploader uploader( TelemetryUploadResult::Sent );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
    SW_EXPECT_TRUE( uploader._listPayload.empty() );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Queued );
}

// 오용: 못 읽은 파일을 빼고 올려 2xx 를 받으면 Sent 가 되어 덤프를 지웠다. 하나라도 못 읽으면 보내지 않고, 묶음을 그대로 둔 채 실패로 센다.
SW_TEST_CASE_F( CrashReportSubsystemTest, UnreadableFileKeepsTheReportAndCountsAFailure )
{
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "CrashReportUploader.FileUnreadable" );
    _service.setConsent( CrashReportConsent::Send );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    SW_REQUIRE_TRUE( FileUtil::removeFile( makeReportFile( "old", "crash.breadcrumbs.txt" ) ).has_value() );

    CountingHTTPClient      client;
    HTTPCrashReportUploader uploader( client, SecureURL::parse( "https://crash.example/upload" ).value() );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
    SW_EXPECT_EQUAL( client._sendCount, 0 );
    SW_EXPECT_EQUAL( readOnlyReport()._attempts, 1u );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Queued );
    SW_EXPECT_TRUE( FileUtil::exists( makeReportFile( "old", "crash.dmp" ) ) );
}

// 오용: 컨텍스트 파일의 `LogFile` 은 지난 실행이 쓴 글이라 크래시 폴더 밖 파일을 가리킬 수 있고, 그 파일을 묶음에 복사해 올렸다.
SW_TEST_CASE_F( CrashReportSubsystemTest, LogFileOutsideTheCrashFolderIsNotBundled )
{
    SW_EXPECT_LOG( "CrashReport.LogFileOutsideCrashFolder" );
    const AbsolutePath outsideFolder = test::TestRunner::makeScratchPath( "outside" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( outsideFolder ).has_value() );
    const AbsolutePath outsideFile = outsideFolder.join( "secret.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( outsideFile, "secret" ).has_value() );
    StringBuilder<constant::buffer::kMax512> context;
    context.appendFormat( "reason : boom\n%# : %#\n", CrashContextTable::getKeyName( &CrashContextKeys::_pLogFile ), outsideFile.str() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( _crashFolder.join( "crash_old.txt" ), context.view() ).has_value() );

    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    SW_EXPECT_FALSE( FileUtil::exists( makeReportFile( "old", "last.log" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeReportFile( "old", "crash.txt" ) ) );
}

// 세션 로그가 상한보다 크면 뒤 파일의 끝만 담고, 버린 바이트 수(앞 파일 전체 + 뒤 파일의 앞)를 머리에 적는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, SessionLogKeepsOnlyTheTailUnderTheCap )
{
    placeCrash( "old" ); // App_old.txt 는 "session log"(11 바이트)
    string bigLog;
    bigLog.append( static_cast<size_t>( CrashReportSubsystem::kMaxLogBytes ) + 2, 'x' );
    bigLog += "END";
    SW_REQUIRE_TRUE( FileUtil::writeFile( _crashFolder.join( "Game_old.txt" ), bigLog ).has_value() );

    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    string log;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( makeReportFile( "old", "last.log" ), log ).has_value() );
    const string header( "[... 16 earlier bytes dropped ...]\n" );
    SW_EXPECT_EQUAL( log.size(), header.size() + static_cast<size_t>( CrashReportSubsystem::kMaxLogBytes ) );
    SW_EXPECT_TRUE( StringUtil::startsWith( log, header ) );
    SW_EXPECT_TRUE( StringUtil::endsWith( log, "xxEND" ) );
}

// 묶음은 상한까지만 남는다.
SW_TEST_CASE_F( CrashReportSubsystemTest, ReportCapRemovesTheExtraReports )
{
    const uint32 count = CrashReportSubsystem::kMaxReports + 2;
    for ( uint32 index = 0; index < count; ++index )
    {
        fixed_string<constant::buffer::kMax32> sessionID;
        formatstring( sessionID, "s%#", index );
        placeCrash( sessionID );
    }

    SW_EXPECT_EQUAL( _service.collectNewCrashes(), count );

    vector<CrashReportSubsystem::Summary> listReport;
    _service.collectReports( listReport );
    SW_EXPECT_EQUAL( static_cast<uint32>( listReport.size() ), CrashReportSubsystem::kMaxReports );
}

// 다른 프로세스의 보관 개수 정리가 목록을 읽은 뒤에 묶음을 지울 수 있다. 사라진 묶음은 오류 로그 없이 "없음" 이다(로그가 나면 이 테스트가 진다).
SW_TEST_CASE_F( CrashReportSubsystemTest, ReportThatVanishedIsNotAnError )
{
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( _reportsFolder.join( "crash_gone" ) ).has_value() );

    vector<CrashReportSubsystem::Summary> listReport;
    _service.collectReports( listReport );
    SW_EXPECT_TRUE( listReport.empty() );
    SW_EXPECT_FALSE( CrashReportSubsystemTestAccess::decide( _service, "gone", true ) );
    SW_EXPECT_FALSE( CrashReportSubsystemTestAccess::decide( _service, "neverThere", true ) );

    FakeCrashReportUploader uploader( TelemetryUploadResult::Sent );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 0u );
}

/**
 * @brief [CrashReportSubsystemTest] 매니페스트의 키는 파이썬 도구가 읽고 쓰는 키(`ScriptReadKeys.json`)이고, 상태만 바꿔 다시 써도 다른 칸(원문 칸 포함)은 그대로다
 * @details 결함이면 `game_sessions.py` 가 놓은 묶음을 읽지 못하거나, 동의를 바꾼 뒤 컨텍스트 · 파일 목록이 사라진다.
 */
SW_TEST_CASE_F( CrashReportSubsystemTest, ManifestKeysMatchTheScriptsAndSurviveARewrite )
{
    const CrashReportManifest layout;
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kSchema ), XMLFields::getFieldAttributeName( layout, layout._schema ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kSession ), XMLFields::getFieldAttributeName( layout, layout._session ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kCrashTime ), XMLFields::getFieldAttributeName( layout, layout._crashTime ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kReason ), XMLFields::getFieldAttributeName( layout, layout._reason ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kFiles ), XMLFields::getFieldAttributeName( layout, layout._files ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kBreadcrumbCount ), XMLFields::getFieldAttributeName( layout, layout._breadcrumbCount ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kAttempts ), XMLFields::getFieldAttributeName( layout, layout._attempts ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kState ), XMLFields::getFieldAttributeName( layout, layout._state ) );
    const CrashReportFileEntry file;
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kName ), XMLFields::getFieldAttributeName( file, file._name ) );
    SW_EXPECT_EQUAL( string( CrashReportManifestKey::kBytes ), XMLFields::getFieldAttributeName( file, file._bytes ) );

    _service.setConsent( CrashReportConsent::Ask );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    const AbsolutePath manifestPath = makeReportFile( "old", CrashReportSubsystem::kManifestFileName );
    JSONDocument       before;
    SW_REQUIRE_TRUE( before.loadFromFile( manifestPath ) );
    SW_EXPECT_EQUAL( string( "boom" ), before.getRoot().get( "context" ).get( "reason" ).asString() );
    SW_EXPECT_EQUAL( size_t{ 4 }, before.getRoot().get( "files" ).size() );
    SW_EXPECT_TRUE( before.getRoot().get( "system" ).get( "logicalCores" ).isInteger() );

    SW_REQUIRE_TRUE( CrashReportSubsystemTestAccess::decide( _service, "old", true ) );
    JSONDocument after;
    SW_REQUIRE_TRUE( after.loadFromFile( manifestPath ) );
    SW_EXPECT_EQUAL( string( "queued" ), after.getRoot().get( CrashReportManifestKey::kState ).asString() );
    after.getRoot().set( CrashReportManifestKey::kState ).setString( before.getRoot().get( CrashReportManifestKey::kState ).asString() );
    SW_EXPECT_EQUAL( before.getRoot().describe(), after.getRoot().describe() );
}

/**
 * @brief [CrashReportSubsystemTest] 새 판이 남긴 묶음의 모르는 키(매니페스트 · 파일 항목)는 넘기고 물음 · 답 · 보내기가 그대로 돈다
 * @details 결함: 모르는 키 하나에 매니페스트 읽기가 실패해 그 묶음이 목록에서 빠지고 보내지지 않았다.
 */
SW_TEST_CASE_F( CrashReportSubsystemTest, UnknownManifestKeysDoNotDropTheReport )
{
    _service.setConsent( CrashReportConsent::Ask );
    placeCrash( "old" );
    SW_REQUIRE_EQUAL( _service.collectNewCrashes(), 1u );
    const AbsolutePath manifestPath = makeReportFile( "old", CrashReportSubsystem::kManifestFileName );
    JSONDocument       manifest;
    SW_REQUIRE_TRUE( manifest.loadFromFile( manifestPath ) );
    manifest.getRoot().set( "addedByNewerBuild" ).setString( "1" );
    manifest.getRoot().get( CrashReportManifestKey::kFiles ).at( size_t{ 0 } ).set( "addedByNewerBuild" ).setString( "1" );
    SW_REQUIRE_TRUE( manifest.saveToFile( manifestPath, 2 ) );

    SW_EXPECT_EQUAL( readOnlyReport()._sessionID, string( "old" ) );
    SW_EXPECT_TRUE( CrashReportSubsystemTestAccess::decide( _service, "old", true ) );
    SW_EXPECT_TRUE( readOnlyReport()._state == CrashReportState::Queued );

    FakeCrashReportUploader uploader( TelemetryUploadResult::Sent );
    SW_EXPECT_EQUAL( CrashReportSubsystem::runReporter( _reportsFolder, uploader ), 1u );
    SW_REQUIRE_EQUAL( uploader._listPayload.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( uploader._listPayload[0]._listFilePath.size(), size_t{ 4 } );
}

/**
 * @brief [CrashReportSubsystemTest] 필수 칸이 빠진 매니페스트는 알리고 건너뛴다
 */
SW_TEST_CASE_F( CrashReportSubsystemTest, BrokenManifestIsReportedAndSkipped )
{
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( _reportsFolder.join( "crash_broken" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( makeReportFile( "broken", CrashReportSubsystem::kManifestFileName ), R"({ "session": "broken", "state": "queued" })" ).has_value() );
    vector<CrashReportSubsystem::Summary> listReport;
    _service.collectReports( listReport );
    SW_EXPECT_TRUE( listReport.empty() );
}

SW_TEST_CASE( CrashReportSubsystemTest, ConsentTextParses )
{
    CrashReportConsent consent = CrashReportConsent::Local;
    SW_EXPECT_TRUE( CrashReportSubsystem::parseCrashReportConsent( "send", consent ) );
    SW_EXPECT_TRUE( consent == CrashReportConsent::Send );
    SW_EXPECT_TRUE( CrashReportSubsystem::parseCrashReportConsent( CrashReportSubsystem::toString( CrashReportConsent::Ask ), consent ) );
    SW_EXPECT_TRUE( consent == CrashReportConsent::Ask );
    SW_EXPECT_FALSE( CrashReportSubsystem::parseCrashReportConsent( "yes", consent ) );
}

SW_TEST_FILE_END()
