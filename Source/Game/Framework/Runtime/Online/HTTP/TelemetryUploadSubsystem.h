/**
 * @file TelemetryUploadSubsystem.h
 * @brief 엔진의 텔레메트리 · 크래시 보고 업로더에 TLS 를 붙인 HTTP 클라이언트(`TelemetryUploadSubsystem::BlockingHTTPClient`)를 끼우는 게임 인스턴스 서브시스템입니다.
 * @details - 엔진은 업로더 계약(`ITelemetryUploader` · `ICrashReportUploader`)과 HTTP 창구 계약(`IHTTPClient`)만 갖고 실제 전송을 모른다(층). 이 서브시스템이
 *            팩 gamesettings 의 끝점(`GameSettings::_telemetryUploadEndpoint` · `_crashUploadEndpoint`)을 읽어 `TelemetryUploadSubsystem::BlockingHTTPClient` 를 업로더에 넘긴다.
 *          - 끝점을 적지 않으면 아무것도 하지 않는다 — 동의해도 기계 밖으로 나가지 않는다(엔진 기본). 끝점은 운영자의 값이라 저장소의 팩은 적지 않고,
 *            로컬 확인은 개발 구성의 `-gv_telemetryUploadEndpoint` · `-gv_crashUploadEndpoint`(게임 인스턴스가 gamesettings 에 넣는다 — `IGameSettingsOverride`)로
 *            루프백 수신기를 가리킨다(`Scripts/network_sessions/game_sessions.py`).
 *          - 동의 · 표본 · 묶음 · 상한은 엔진 서비스가 지킨다. 텔레메트리는 서비스의 스풀 워커 스레드(`TelemetrySpool`)가 보내고, 크래시 보고는 기동 때 전용 스레드 하나가
 *            보낼 줄의 묶음을 올린다(`CrashReportSubsystem::runReporter`). 묶음은 지난 실행의 크래시를 이번 기동이 묶은 것이라 크래시 난 프로세스가 보낼 일이 없다.
 *          - 종료 때 텔레메트리 업로더를 떼며 지금 스풀 파일을 닫아 보낸다(`TelemetrySubsystem::releaseUploader`. 워커가 그 업로더로 보내는 중인 것이 끝날 때까지 기다린다). 빌린 참조가 엔진 서비스에 남지 않는다.
 *          언리얼은 `IAnalyticsProvider` 를 설정(`[Analytics]`)으로 고르고 크래시는 `CrashReportClient` 가 `DataRouterUrl` 로 보낸다(기억에 의존). 끝점이 설정인 것은 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Task/DedicatedWorker.h"
#include "Core/Time/IClock.h"

#include "Engine/Diagnostics/Telemetry/ICrashReportUploader.h"
#include "Engine/Diagnostics/Telemetry/IUploader.h"
#include "Engine/Network/HTTP/IHTTPClient.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

namespace sw
{
    struct GameSettings;

    class TelemetrySubsystem;

    /**
     * @class TelemetryUploadSubsystem
     * @brief 텔레메트리 · 크래시 업로드 연결 하나입니다. 게임 인스턴스가 소유하고 게임 스레드에서 서고 내립니다.
     */
    class SW_GAME_API TelemetryUploadSubsystem final : public GameInstanceSubsystem
    {
    public:
        /**
         * @class BlockingHTTPClient
         * @brief `IHTTPClient` 를 구현해 요청 하나를 `HTTPClient` 로 보내고 응답을 기다립니다.
         * @details - 암호 제공자(OpenSSL)는 GameFramework 가 들어 엔진의 업로더는 `IHTTPClient` 계약만 보고, 실제 전송은 이 어댑터를 게임이 끼워 넣어 얻습니다.
         *            게임은 `initialize` 한 어댑터를 업로더(`HTTPTelemetryUploader`, `HTTPCrashReportUploader`)에 넘깁니다.
         *          - `send` 는 부른 스레드에서 응답이 올 때까지 막습니다. 안에서 `HTTPClient` 를 직접 돌리므로(`update`, `pollResponses`)
         *            다른 스레드가 같은 `HTTPClient` 를 돌리면 안 됩니다. 그래서 플랫폼 전송 · TLS 컨텍스트와 함께(`OwnedHTTPClient`) 이 객체가 소유하고 밖에 내놓지 않습니다.
         *            제공자 클라이언트와 같은 묶음이라 `https://` 끝점은 신뢰 파일이 있어야 하고, 없으면 `registerHostTLS` 가 오류입니다(개발 인증서로 바꾸지 않는다).
         *            여러 스레드가 동시에 `send` 를 부르면 잠금 하나로 한 번에 하나씩 보냅니다.
         *          - 시한은 요청마다 `HTTPClientRequest::_timeout` 기본값이며, 넘으면 `HTTPClient` 가 전송 실패로 끝냅니다.
         *          언리얼의 `FHttpModule` 위에 막는 호출을 감싸는 것과 같은 구조입니다.
         */
        class SW_GAME_API BlockingHTTPClient final : public IHTTPClient
        {
        public:
            BlockingHTTPClient();
            ~BlockingHTTPClient() override;

            BlockingHTTPClient( const BlockingHTTPClient& )            = delete;
            BlockingHTTPClient& operator=( const BlockingHTTPClient& ) = delete;

            /** @brief 플랫폼 전송으로 안의 `HTTPClient` 를 띄웁니다. 실패하면 false 입니다. */
            [[nodiscard]] bool initialize();
            void               shutdown();

            /** @brief @p url 호스트의 TLS 컨텍스트를 @p trustFile(CA 번들 PEM)로 만들어 등록합니다(`OwnedHTTPClient::registerHostTLS`). 실패하면 오류입니다. */
            [[nodiscard]] expected<void> registerHostTLS( const SecureURL& url, string_view trustFile, string_view trustOption );

            /** @brief 요청 하나를 보내고 응답까지 막습니다. 보내지 못하면 전송 실패 응답입니다. */
            HTTPClientResponse send( const HTTPClientRequest& request ) override;

        private:
            mutex                   _sendMutex; ///< `send` 를 한 번에 하나로 묶는다
            SystemMonotonicClock    _clock;     ///< 시한을 재는 시계. `_client` 가 빌리므로 먼저 선언한다
            OwnedHTTPClient _client SW_GUARDED_BY( _sendMutex );
        };

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 진단 업로드
        SW_SUBSYSTEM_NAME( "TelemetryUploadSubsystem", MemoryTag::Game );

        /** @param settings 팩 설정입니다. 게임 인스턴스의 칸이라 이 객체보다 오래 삽니다. */
        explicit TelemetryUploadSubsystem( const GameSettings& settings );
        ~TelemetryUploadSubsystem() override;

        TelemetryUploadSubsystem( const TelemetryUploadSubsystem& )            = delete;
        TelemetryUploadSubsystem& operator=( const TelemetryUploadSubsystem& ) = delete;

        // Subsystem - 끝점이 없으면 아무 일도 하지 않고 성공이다. 끝점이 있는데 클라이언트를 세우지 못하면(TLS 신뢰 파일 · 키 환경 변수) 실패다.
        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;

    private:
        /** @brief 크래시 보고 일 하나 — 묶음 폴더입니다. */
        struct CrashUploadJob
        {
            AbsolutePath _reportsFolder{};
        };

        [[nodiscard]] expected<void> linkTelemetry( const string& endpoint );
        [[nodiscard]] expected<void> linkCrashReports( const string& endpoint );
        /** @brief 전용 스레드에서 묶음을 올립니다. 정지 중에 꺼낸 일도 끝까지 보낸다(이미 받은 묶음이라 다음 기동까지 미룰 까닭이 없다). */
        void uploadCrashReports( CrashUploadJob& job, bool bStopping );

    private:
        const GameSettings&                 _settings;
        BlockingHTTPClient                  _telemetryClient; ///< 텔레메트리 스풀 워커 스레드가 쓴다
        BlockingHTTPClient                  _crashClient;     ///< 크래시 보고 전용 스레드가 쓴다(요청 하나가 덤프만큼 길어 텔레메트리와 나누지 않는다)
        unique_ptr<HTTPTelemetryUploader>   _pTelemetryUploader;
        unique_ptr<HTTPCrashReportUploader> _pCrashUploader;
        DedicatedWorker<CrashUploadJob>     _crashWorker; ///< 업로더보다 뒤에 선언해 먼저 멈춘다
        TelemetrySubsystem*                 _pTelemetry;  ///< 업로더를 꽂은 엔진 서비스(꽂지 않았으면 nullptr)
    };
} // namespace sw
