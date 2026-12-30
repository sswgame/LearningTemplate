// TelemetrySubsystem — 스풀 쓰기 · 올리기가 부른 스레드 밖(스풀 워커)에서, 서비스 잠금 없이 돌고 실패에 물러서는지(감사 N-6).
#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/Concurrency/condition_variable.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"
#include "Engine/Network/HTTP/IHTTPClient.h"
#include "Engine/Diagnostics/Telemetry/IUploader.h"
#include "Engine/Diagnostics/Telemetry/TelemetryEvent.h"
#include "Engine/Diagnostics/Telemetry/TelemetrySubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestTelemetrySubsystem )

using namespace sw;

namespace
{
    /** @struct TelemetrySubsystemTestAccess @brief `TelemetrySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TelemetrySubsystemTestAccess
    {
        static constexpr const utf8* kMutexField = "_mutex";
        static constexpr const utf8* kSchemaField = "_schema";
        static constexpr const utf8* kListEventOccurrenceField = "_listEventOccurrence";
        static constexpr const utf8* kSpoolField = "_spool";
        static constexpr const utf8* kInitialize = "initialize";
        static constexpr const utf8* kShutdown = "shutdown";
        static constexpr const utf8* kSetConsent = "setConsent";
        static constexpr const utf8* kUpdate = "update";
        static constexpr const utf8* kRecordFrame = "recordFrame";

        static bool loadSchemaText( TelemetrySubsystem& self, string_view xmlText, string_view sourceName )
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>       lock{ test::ReflectedFieldRead::edit<mutex>( self, kMutexField ) };
            const bool              bLoaded = test::ReflectedFieldRead::edit<TelemetrySchema>( self, kSchemaField ).loadFromDetachedText( xmlText, sourceName );
            test::ReflectedFieldRead::edit<vector<uint32>>( self, kListEventOccurrenceField ).resize( test::ReflectedFieldRead::edit<TelemetrySchema>( self, kSchemaField ).getEvents().size(), 0u );
            return bLoaded;
        }
        /** @brief 스풀 폴더의 파일(닫힌 것 · 지금 것)입니다. 스풀 워커가 아직 처리하지 않은 일은 반영되지 않는다(`flush`). */
        static vector<AbsolutePath> collectSpoolFiles( const TelemetrySubsystem& self )
        {
            vector<AbsolutePath> listFilePath;
            test::ReflectedFieldRead::readReference<TelemetrySpool>( self, kSpoolField ).collectFiles( listFilePath );
            return listFilePath;
        }
        static void initialize( TelemetrySubsystem& self,const AbsolutePath& spoolFolder, const TelemetryContext& context ) { test::ReflectedMethod<void( const AbsolutePath&, const TelemetryContext& )>::call( self, kInitialize, spoolFolder, context ); }
        static void shutdown( TelemetrySubsystem& self ) { test::ReflectedMethod<void()>::call( self, kShutdown ); }
        static void setConsent( TelemetrySubsystem& self, bool bEnabled ) { test::ReflectedMethod<void( bool )>::call( self, kSetConsent, bEnabled ); }
        static void update( TelemetrySubsystem& self, RealSeconds deltaTime ) { test::ReflectedMethod<void( RealSeconds )>::call( self, kUpdate, deltaTime ); }
        static void recordFrame( TelemetrySubsystem& self, string_view sceneID, RealSeconds frameTime ) { test::ReflectedMethod<void( string_view, RealSeconds )>::call( self, kRecordFrame, sceneID, frameTime ); }
    };

    // 빵부스러기 0 — 크래시 처리기(엔진 서브시스템)를 부르지 않는다. flush 0 은 update 마다 스풀 워커에 넘긴다.
    constexpr const utf8*          kSchemaText = "<TelemetrySchema version=\"1\"><Pipeline batchEvents=\"64\" flush=\"0\" breadcrumbs=\"0\" uploadRetry=\"10\" uploadRetryMax=\"100\"/>"
                                                 "<Event id=\"test.ping\"/></TelemetrySchema>";
    constexpr Duration kWaitLimit{ Duration::fromSeconds( 10 ) }; ///< 스풀 워커가 이만큼 안에 업로더에 닿지 않으면 실패다(걸려 멈추지 않게)

    /** @brief 스풀 폴더에 지난 실행이 남긴 닫힌 파일 하나를 두고 선 서비스입니다. */
    struct TelemetrySubsystemTest
    {
        TelemetrySubsystem _service;
        AbsolutePath       _folder;
        AbsolutePath       _leftoverFile;

        TelemetrySubsystemTest()
            : _service{}
            , _folder{ test::TestRunner::makeScratchPath( "telemetry" ) }
            , _leftoverFile{}
        {
            (void)FileUtil::ensureFolderExists( _folder );
            _leftoverFile = _folder.join( "telemetry_old_0000.jsonl" );
            (void)FileUtil::writeFile( _leftoverFile, "{\"type\":\"context\"}\n{\"type\":\"event\"}\n" );
            SW_EXPECT_TRUE( TelemetrySubsystemTestAccess::loadSchemaText( _service, kSchemaText, "test.telemetry.xml" ) );
            TelemetryContext context;
            context._sessionID = "now";
            TelemetrySubsystemTestAccess::initialize( _service, _folder, context );
            TelemetrySubsystemTestAccess::setConsent( _service, true );
        }
    };

    /** @brief 문이 열릴 때까지 `upload` 안에서 막히는 업로더입니다. 부른 스레드와 받은 묶음을 기억합니다. */
    class LatchedTelemetryUploader final : public ITelemetryUploader
    {
    public:
        LatchedTelemetryUploader()
            : _mutex{}
            , _changed{}
            , _listBatch{}
            , _uploadThread{}
            , _result{ TelemetryUploadResult::Sent }
            , _bEntered{ SW_FALSE }
            , _bOpen{ SW_FALSE }
        {
        }

        TelemetryUploadResult upload( const TelemetryUploadBatch& batch ) override
        {
            unique_lock<mutex> lock{ _mutex };
            _listBatch.push_back( batch );
            _uploadThread = ThreadUtil::getCurrentThreadID();
            _bEntered     = SW_TRUE;
            _changed.notify_all();
            while ( _bOpen == SW_FALSE )
            {
                _changed.wait( lock );
            }
            return _result;
        }

        [[nodiscard]] bool waitUntilEntered()
        {
            unique_lock<mutex> lock{ _mutex };
            return _changed.wait_for( lock, kWaitLimit.toWaitChrono(), [this]
            { return _bEntered == SW_TRUE; } );
        }

        void open()
        {
            {
                scoped_lock<mutex> lock{ _mutex };
                _bOpen = SW_TRUE;
            }
            _changed.notify_all();
        }

        void setResult( TelemetryUploadResult result )
        {
            scoped_lock<mutex> lock{ _mutex };
            _result = result;
        }

        uint32 getCallCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return static_cast<uint32>( _listBatch.size() );
        }

        TelemetryUploadBatch getBatch( uint32 index ) const
        {
            scoped_lock<mutex> lock{ _mutex };
            return index < _listBatch.size() ? _listBatch[index] : TelemetryUploadBatch{};
        }

        thread::id getUploadThread() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _uploadThread;
        }

    private:
        mutable mutex                _mutex;
        condition_variable  _changed;
        vector<TelemetryUploadBatch> _listBatch;
        thread::id              _uploadThread;
        TelemetryUploadResult        _result;
        uint8                        _bEntered : 1;
        uint8                        _bOpen    : 1;
    };

    /** @brief 받은 요청의 키 머리만 적는 창구입니다. */
    class KeyRecordingHTTPClient final : public IHTTPClient
    {
    public:
        string _apiKey{};
        int32  _callCount{ 0 };

        HTTPClientResponse send( const HTTPClientRequest& request ) override
        {
            ++_callCount;
            const HTTPHeader* const pKey = HTTPHeader::find( request._listHeader, "X-Api-Key" );
            _apiKey                      = pKey != nullptr ? pKey->_value : string{};
            HTTPClientResponse response;
            response.setStatusCode( HTTPConstant::kStatusOk );
            return response;
        }
    };
} // namespace

/**
 * @brief [TelemetrySubsystemTest] 올리기가 끝점에서 막혀도 기록 · 시계 · 조회는 돌아온다 — 올리기는 스풀 워커 스레드에서 서비스 잠금 없이 돈다.
 *        업로더를 떼면 남은 묶음을 그 업로더로 보낸 뒤에야 돌아오고, 그 뒤 올리기는 기본 업로더로 간다.
 */
SW_TEST_CASE( TelemetrySubsystemTest, UploadDoesNotBlockRecordOrFrame )
{
    TelemetrySubsystemTest   fixture;
    LatchedTelemetryUploader uploader;
    fixture._service.setUploader( uploader );

    SW_EXPECT_TRUE( fixture._service.record( TelemetryEvent{ hashed_string( "test.ping" ) } ) == TelemetryRecordResult::Recorded );
    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 0.5f } ); // 줄을 쓰고 지난 실행의 닫힌 파일을 올린다 — 업로더에서 막힌다
    SW_REQUIRE_TRUE( uploader.waitUntilEntered() );
    SW_EXPECT_TRUE( uploader.getUploadThread() != ThreadUtil::getCurrentThreadID() );

    // 올리기가 막힌 동안 게임 스레드의 일은 모두 돌아온다(전에는 같은 잠금에서 HTTP 시한만큼 기다렸다).
    SW_EXPECT_TRUE( fixture._service.record( TelemetryEvent{ hashed_string( "test.ping" ) } ) == TelemetryRecordResult::Recorded );
    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 0.5f } );
    TelemetrySubsystemTestAccess::recordFrame( fixture._service, "scene", RealSeconds{ 0.016f } );
    SW_EXPECT_EQUAL( uint32{ 2 }, fixture._service.getStats()._recorded );
    SW_EXPECT_EQUAL( uint32{ 0 }, fixture._service.getStats()._spool._uploadedFiles );

    uploader.open();
    fixture._service.releaseUploader( uploader ); // 지금 파일을 닫아 이 업로더로 보낸 뒤 돌아온다
    SW_EXPECT_EQUAL( uint32{ 2 }, uploader.getCallCount() );
    SW_EXPECT_EQUAL( string( "telemetry_old_0000.jsonl" ), PathUtil::getFileNamePart( uploader.getBatch( 0 )._filePath.str() ) ); // 지난 실행의 파일부터(오래된 것부터)
    SW_EXPECT_EQUAL( uint32{ 2 }, uploader.getBatch( 1 )._eventCount );
    SW_EXPECT_EQUAL( uint32{ 2 }, fixture._service.getStats()._spool._uploadedFiles );
    SW_EXPECT_FALSE( FileUtil::exists( fixture._leftoverFile ) );
    SW_EXPECT_TRUE( TelemetrySubsystemTestAccess::collectSpoolFiles( fixture._service ).empty() );

    // 뗀 뒤에는 기본 업로더(보내지 않는다)로 간다 — 뗀 업로더는 다시 불리지 않는다.
    SW_EXPECT_TRUE( fixture._service.record( TelemetryEvent{ hashed_string( "test.ping" ) } ) == TelemetryRecordResult::Recorded );
    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 0.5f } );
    fixture._service.flush();
    SW_EXPECT_EQUAL( uint32{ 2 }, uploader.getCallCount() );
    TelemetrySubsystemTestAccess::shutdown( fixture._service );
}

/**
 * @brief [TelemetrySubsystemTest] 올리기가 실패하면 세션 시계로 지수 물러서기만큼 다시 보내지 않고, 지나면 다시 보내 성공하면 파일을 지운다.
 */
SW_TEST_CASE( TelemetrySubsystemTest, FailedUploadBacksOff )
{
    TelemetrySubsystemTest   fixture;
    LatchedTelemetryUploader uploader;
    uploader.open();
    uploader.setResult( TelemetryUploadResult::Failed );
    fixture._service.setUploader( uploader );

    fixture._service.flush(); // 첫 실패: 0 ~ 10 초 물러선다(시각 0 에 한 번만 넘긴다. 첫 지터가 0 이어도 다시 보내지 않는다)
    SW_EXPECT_EQUAL( uint32{ 1 }, uploader.getCallCount() );

    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 100.0f } ); // 첫 물러서기를 넘는다 — 둘째 실패, 5 ~ 10 초 물러선다
    fixture._service.flush();
    SW_EXPECT_EQUAL( uint32{ 2 }, uploader.getCallCount() );

    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 1.0f } ); // 아직 물러서는 중 — 보내지 않는다
    fixture._service.flush();
    SW_EXPECT_EQUAL( uint32{ 2 }, uploader.getCallCount() );
    SW_EXPECT_TRUE( FileUtil::exists( fixture._leftoverFile ) );

    uploader.setResult( TelemetryUploadResult::Sent );
    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 10.0f } ); // 물러서기가 끝났다 — 다시 보내 받아들여진다
    fixture._service.flush();
    SW_EXPECT_EQUAL( uint32{ 3 }, uploader.getCallCount() );
    SW_EXPECT_EQUAL( uint32{ 1 }, fixture._service.getStats()._spool._uploadedFiles );
    SW_EXPECT_FALSE( FileUtil::exists( fixture._leftoverFile ) );
    fixture._service.releaseUploader( uploader );
    TelemetrySubsystemTestAccess::shutdown( fixture._service );
}

/**
 * @brief [TelemetrySubsystemTest] 동의를 거두면 앞서 넘긴 쓰기 뒤에 스풀 파일이 모두 지워진다(지우기도 스풀 워커가 순서대로 한다).
 */
SW_TEST_CASE( TelemetrySubsystemTest, WithdrawnConsentRemovesAfterQueuedWrites )
{
    TelemetrySubsystemTest fixture;
    SW_EXPECT_TRUE( fixture._service.record( TelemetryEvent{ hashed_string( "test.ping" ) } ) == TelemetryRecordResult::Recorded );
    fixture._service.flush();
    TelemetrySubsystemTestAccess::setConsent( fixture._service, false );
    fixture._service.flush(); // 동의가 없어 넘기지 않고 지우기까지 기다린다
    SW_EXPECT_TRUE( TelemetrySubsystemTestAccess::collectSpoolFiles( fixture._service ).empty() );
    SW_EXPECT_FALSE( FileUtil::exists( fixture._leftoverFile ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, fixture._service.getStats()._spool._removedFiles ); // 지난 실행의 파일 + 방금 쓴 파일
    TelemetrySubsystemTestAccess::shutdown( fixture._service );
}

/**
 * @brief [TelemetrySubsystemTest] 올리기가 끝점에서 막힌 동안 동의를 거두면, 그 올리기가 끝난 뒤 줄에 남은 파일은 보내지 않고 지운다.
 * @details 오용: 거두기 전에 넘긴 쓰기 일이 닫힌 파일을 차례로 올리므로, 지우기 일이 닿기 전에 남은 파일이 끝점으로 나갔다.
 */
SW_TEST_CASE( TelemetrySubsystemTest, WithdrawnConsentStopsQueuedUploads )
{
    TelemetrySubsystemTest fixture;
    TelemetrySubsystemTestAccess::shutdown( fixture._service );
    const AbsolutePath secondFile = fixture._folder.join( "telemetry_old_0001.jsonl" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( secondFile, "{\"type\":\"context\"}\n{\"type\":\"event\"}\n" ).has_value() );
    TelemetryContext context;
    context._sessionID = "now";
    TelemetrySubsystemTestAccess::initialize( fixture._service, fixture._folder, context ); // 지난 실행의 닫힌 파일 둘을 이어 받는다
    TelemetrySubsystemTestAccess::setConsent( fixture._service, true );
    LatchedTelemetryUploader uploader;
    fixture._service.setUploader( uploader );

    SW_EXPECT_TRUE( fixture._service.record( TelemetryEvent{ hashed_string( "test.ping" ) } ) == TelemetryRecordResult::Recorded );
    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 0.5f } ); // 첫 파일을 올리다 막힌다
    SW_REQUIRE_TRUE( uploader.waitUntilEntered() );
    TelemetrySubsystemTestAccess::setConsent( fixture._service, false );
    uploader.open(); // 첫 올리기가 끝나고 워커가 둘째 파일로 넘어간다
    fixture._service.flush();

    SW_EXPECT_EQUAL( uint32{ 1 }, uploader.getCallCount() );
    SW_EXPECT_FALSE( FileUtil::exists( secondFile ) );
    SW_EXPECT_TRUE( TelemetrySubsystemTestAccess::collectSpoolFiles( fixture._service ).empty() );
    fixture._service.releaseUploader( uploader );
    TelemetrySubsystemTestAccess::shutdown( fixture._service );
}

/**
 * @brief [TelemetrySubsystemTest] 세션 시계 · flush · 프레임 기록은 실제 시간만 받는다. 게임 시간(정지면 0)이나 맨 float 를 넘기면 컴파일되지 않는다
 * @details 음성 대조: `update` · `recordFrame` 이 float32 를 받으면 아래 단언이 진다. 그때는 일시정지 동안 flush · 올리기가 멈추고 배속에서 성능 요약이 틀렸다.
 */
SW_TEST_CASE( TelemetrySubsystemTest, ClocksTakeRealTimeOnly )
{
    static_assert( std::is_invocable_v<decltype( &TelemetrySubsystemTestAccess::update ), TelemetrySubsystem&, RealSeconds>, "update takes real time" );
    static_assert( std::is_invocable_v<decltype( &TelemetrySubsystemTestAccess::update ), TelemetrySubsystem&, GameSeconds> == false, "game time must not reach the session clock" );
    static_assert( std::is_invocable_v<decltype( &TelemetrySubsystemTestAccess::update ), TelemetrySubsystem&, float32> == false, "a bare float has no clock" );
    static_assert( std::is_invocable_v<decltype( &TelemetrySubsystemTestAccess::recordFrame ), TelemetrySubsystem&, string_view, GameSeconds> == false, "frame stats are real time" );

    TelemetrySubsystemTest   fixture;
    LatchedTelemetryUploader uploader;
    uploader.open();
    fixture._service.setUploader( uploader );
    TelemetrySubsystemTestAccess::update( fixture._service, RealSeconds{ 0.5f } ); // flush 0 — 실제 시간이 흐르면 넘겨 지난 파일을 올린다
    fixture._service.flush();
    SW_EXPECT_EQUAL( uint32{ 1 }, uploader.getCallCount() );
    fixture._service.releaseUploader( uploader );
    TelemetrySubsystemTestAccess::shutdown( fixture._service );
}

/**
 * @brief [TelemetrySubsystemTest] HTTP 업로더는 `SecretText` 로 받은 키를 머리에 싣고, 빈 키면 머리를 싣지 않는다.
 */
SW_TEST_CASE( TelemetrySubsystemTest, HTTPUploaderSendsTheKeyFromASecretText )
{
    KeyRecordingHTTPClient client;
    const SecureURL        endpoint = SecureURL::parse( "https://telemetry.example.com/v1" ).value();
    TelemetryUploadBatch   batch;
    HTTPTelemetryUploader  keyed{ client, endpoint, SecretText{ "test-key" } };
    SW_EXPECT_TRUE( keyed.upload( batch ) == TelemetryUploadResult::Sent );
    SW_EXPECT_TRUE( client._apiKey == "test-key" );

    HTTPTelemetryUploader withoutKey{ client, endpoint, SecretText{} };
    SW_EXPECT_TRUE( withoutKey.upload( batch ) == TelemetryUploadResult::Sent );
    SW_EXPECT_TRUE( client._apiKey.empty() );
    SW_EXPECT_EQUAL( 2, client._callCount );
}

SW_TEST_FILE_END()
