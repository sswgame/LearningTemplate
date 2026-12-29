#include "pch.h"

#include "Game/Framework/Runtime/Online/HTTP/TelemetryUploadSubsystem.h"

#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Telemetry/CrashReportSubsystem.h"
#include "Engine/Diagnostics/Telemetry/TelemetrySubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameFrameworkThreadAccess.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "sw/config/ScriptReadKeys.gen.h"

namespace sw
{
    namespace
    {
        struct TelemetryUploadSubsystemInternal
        {
            static constexpr const utf8* kTrustOption = "telemetryUploadTrustFile in gamesettings";

            /** @brief @p endpoint 를 기동 때 한 번 읽고 @p client 를 띄워 그 호스트의 TLS 를 등록합니다. 업로더는 돌려준 주소만 쓴다. */
            static expected<SecureURL> startClient( TelemetryUploadSubsystem::BlockingHTTPClient& client, const string& endpoint, string_view trustFile )
            {
                expected<SecureURL> endpointURL = SecureURL::parseFromConfig( endpoint );
                if ( endpointURL.has_value() == false )
                    return endpointURL;
                if ( client.initialize() == false )
                    return unexpected( Error{ Error::Type::ExternalFailure, "the HTTP client could not start" } );
                const expected<void> tls = client.registerHostTLS( *endpointURL, trustFile, kTrustOption );
                if ( tls.has_value() == false )
                    return unexpected( tls.error() );
                return endpointURL;
            }
        };
    } // namespace

    TelemetryUploadSubsystem::TelemetryUploadSubsystem( const GameSettings& settings )
        : _settings{ settings }
        , _telemetryClient{}
        , _crashClient{}
        , _pTelemetryUploader{}
        , _pCrashUploader{}
        , _crashWorker{}
        , _pTelemetry{ nullptr }
    {
    }

    TelemetryUploadSubsystem::~TelemetryUploadSubsystem()
    {
        shutdownSubsystem();
    }

    SubsystemInitResult TelemetryUploadSubsystem::initializeSubsystem()
    {
        // 개발 구성의 실행 인자 덮어쓰기(로컬 수신기)는 게임 인스턴스가 이미 넣었다(`IGameSettingsOverride`).
        const string& telemetryAddress = _settings._telemetryUploadEndpoint;
        const string& crashAddress     = _settings._crashUploadEndpoint;
        if ( telemetryAddress.empty() == false )
        {
            const expected<void> linked = linkTelemetry( telemetryAddress );
            if ( linked.has_value() == false )
            {
                SW_LOG_ERROR_ID( "TelemetryUploadSubsystem.TelemetryNotLinked", "[TelemetryUpload] telemetry uploads to '%#' could not be set up - %#", telemetryAddress.c_str(), linked.error() );
                return SubsystemInitResult::Failed;
            }
        }
        if ( crashAddress.empty() == false )
        {
            const expected<void> linked = linkCrashReports( crashAddress );
            if ( linked.has_value() == false )
            {
                SW_LOG_ERROR_ID( "TelemetryUploadSubsystem.CrashNotLinked", "[TelemetryUpload] crash report uploads to '%#' could not be set up - %#", crashAddress.c_str(), linked.error() );
                return SubsystemInitResult::Failed;
            }
        }
        return SubsystemInitResult::Succeeded;
    }

    void TelemetryUploadSubsystem::shutdownSubsystem()
    {
        if ( _pTelemetry != nullptr )
        {
            _pTelemetry->releaseUploader( *_pTelemetryUploader ); // 지금 스풀 파일을 닫아 보낸 뒤 기본 업로더로 되돌린다
            _pTelemetry = nullptr;
        }
        _crashWorker.stop(); // 받은 묶음은 끝까지 보낸다(`uploadCrashReports`)
        _pTelemetryUploader.reset();
        _pCrashUploader.reset();
        _telemetryClient.shutdown();
        _crashClient.shutdown();
    }

    expected<void> TelemetryUploadSubsystem::linkTelemetry( const string& endpoint )
    {
        TelemetrySubsystem* const pTelemetry = GameInstanceSubsystem::findSubsystem<TelemetrySubsystem>();
        if ( pTelemetry == nullptr )
        {
            // 텔레메트리는 클라이언트 호스트 서브시스템다(`TelemetrySubsystem::getSubsystemHost`). 전용 서버는 운영 지표를 따로 낸다(`ServerObservability`).
            SW_LOG_INFO_ID( "TelemetryUploadSubsystem.NoTelemetryHost", "[TelemetryUpload] this host has no telemetry service - '%#' is not used", endpoint.c_str() );
            return {};
        }
        SecretText apiKey;
        if ( _settings._telemetryUploadKeyEnvironment.empty() == false && SecretText::tryReadEnvironmentNonEmpty( _settings._telemetryUploadKeyEnvironment, apiKey ) == false )
            return unexpected( Error{ Error::Type::NotFound, "the API key environment variable (telemetryUploadKeyEnvironment) is empty", _settings._telemetryUploadKeyEnvironment } );
        const expected<SecureURL> endpointURL = TelemetryUploadSubsystemInternal::startClient( _telemetryClient, endpoint, _settings._telemetryUploadTrustFile );
        if ( endpointURL.has_value() == false )
            return unexpected( endpointURL.error() );
        _pTelemetryUploader = make_unique<HTTPTelemetryUploader>( _telemetryClient, *endpointURL, apiKey );
        pTelemetry->setUploader( *_pTelemetryUploader );
        _pTelemetry = pTelemetry;
        SW_LOG_INFO_ID( "TelemetryUploadSubsystem.TelemetryLinked", "[TelemetryUpload] telemetry uploads go to '%#' (sent only with consent)", endpoint.c_str() );
        return {};
    }

    expected<void> TelemetryUploadSubsystem::linkCrashReports( const string& endpoint )
    {
        const CrashReportSubsystem* const pCrashReports = GameInstanceSubsystem::findSubsystem<CrashReportSubsystem>();
        const AbsolutePath                reportsFolder = pCrashReports != nullptr ? pCrashReports->getReportsFolder() : AbsolutePath{};
        if ( reportsFolder.empty() )
        {
            // 묶음 폴더는 텔레메트리 기동이 정한다(크래시 처리기가 있는 클라이언트). 없으면 보낼 묶음도 없다.
            SW_LOG_INFO_ID( "TelemetryUploadSubsystem.NoCrashReports", "[TelemetryUpload] this host bundles no crash reports - '%#' is not used", endpoint.c_str() );
            return {};
        }
        const expected<SecureURL> endpointURL = TelemetryUploadSubsystemInternal::startClient( _crashClient, endpoint, _settings._telemetryUploadTrustFile );
        if ( endpointURL.has_value() == false )
            return unexpected( endpointURL.error() );
        _pCrashUploader = make_unique<HTTPCrashReportUploader>( _crashClient, *endpointURL );
        _crashWorker.start( GameFrameworkThreadAccess::getKey(), "CrashUpload", SW_DELEGATE_METHOD( DedicatedWorker<CrashUploadJob>::ProcessDelegate, &TelemetryUploadSubsystem::uploadCrashReports, this ) );
        CrashUploadJob job;
        job._reportsFolder = reportsFolder;
        if ( _crashWorker.submit( job ) == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "the crash upload thread did not take the job" } );
        return {};
    }

    void TelemetryUploadSubsystem::uploadCrashReports( CrashUploadJob& job, bool /*bStopping*/ )
    {
        // 받은 묶음은 정지 중에도 보낸다 — 시도 수 상한과 상태는 매니페스트가 지킨다
        // 동의는 묶을 때 정해져 보낼 줄(Queued)에 선 묶음만 올라간다. 보고 프로세스(기본 업로더)와 같은 폴더를 보아도 그쪽은 매니페스트를 쓰지 않는다.
        const uint32 sentCount = CrashReportSubsystem::runReporter( job._reportsFolder, *_pCrashUploader );
        string       folder;
        StringUtil::appendJSONEscaped( folder, job._reportsFolder.str() );
        // 본문은 JSON 이다 — `Scripts telemetry-session` 이 묶음 폴더를 읽는다.
        SW_LOG_INFO_ID( "TelemetryUploadSubsystem.CrashReportsSent", "{\"sent\":%#,\"%#\":\"%#\"}", sentCount, CrashReportsSentKey::kFolder, folder.c_str() );
    }
} // namespace sw
