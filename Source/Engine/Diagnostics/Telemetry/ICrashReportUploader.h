/**
 * @file ICrashReportUploader.h
 * @brief 크래시 보고 묶음 하나를 바깥으로 보내는 창구입니다. 꼴은 텔레메트리와 같은 `IUploader` · `NullUploader` 이고, 여기에는 HTTP 창구로 multipart 업로드를 만드는 구현만 둡니다.
 * @details 동의(`telemetry.crashReports`)는 `CrashReportStore` 가 지키고, 업로더는 보내기로 정해진(Queued) 묶음에만 불립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Diagnostics/Telemetry/IUploader.h"
#include "Engine/Network/HTTP/SecureURL.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IHTTPClient;

    /** @brief 올릴 묶음 — 묶음 폴더의 매니페스트와 파일들입니다. */
    struct CrashReportPayload
    {
        vector<AbsolutePath> _listFilePath{}; ///< 덤프 · 컨텍스트 · 스택 · 빵부스러기 · 로그(매니페스트 제외)
        string               _folder{};
        string               _sessionID{};
        string               _manifest{}; ///< manifest.json 의 글
    };

    /** @brief 보고 프로세스(`App -crash-reporter=<폴더>`)에서 막고 돌아 게임 프로세스를 세우지 않습니다. */
    extern template class SW_API_EXTERN_TEMPLATE IUploader<CrashReportPayload>; // 인스턴스화는 ICrashReportUploader.cpp 한 곳(IUploader.h 와 같은 까닭)
    using ICrashReportUploader    = IUploader<CrashReportPayload>;
    using NullCrashReportUploader = NullUploader<CrashReportPayload>;

    /**
     * @class HTTPCrashReportUploader
     * @brief `POST <endpoint>` 한 번 — `multipart/form-data` 로 `manifest`(JSON)와 파일마다 한 부분. 덤프는 `upload_file_minidump` 이름으로 넣는다
     *        (Breakpad · Crashpad · Sentry 의 미니덤프 엔드포인트가 받는 이름). 2xx 면 `Sent`, 파일 하나라도 못 읽으면 보내지 않고 `Failed`.
     * @details 보내기는 `IHTTPClient`(빌림)가 합니다.
     */
    class SW_API HTTPCrashReportUploader final : public ICrashReportUploader
    {
    public:
        static constexpr const utf8* kBoundary = "----SwCrashReportBoundary7d1f3a";
        /**
         * @brief 묶음 파일 하나의 읽기 상한입니다. 넘으면 못 읽은 파일과 같이 `Failed` 다(시도 수가 `CrashReportStore::kMaxAttempts` 에 닿으면 더 올리지 않는다).
         * @details 덤프가 가장 크다. Windows 덤프는 `MiniDumpWithDataSegs | MiniDumpWithIndirectlyReferencedMemory` 라 모듈 데이터 구간을 다 담아 수십 MB 가 되므로 넉넉히 잡는다(전체 메모리 덤프는 쓰지 않는다).
         */
        static constexpr uint64 kMaxFileBytes = uint64{ 256 } * 1024u * 1024u;
        /// 올리기 한 번의 시한. 덤프가 수십 MB 라 공용 기본값(10 초)으로는 회선이 느리면 늘 진다. Crashpad 업로드 스레드와 같은 60 초다.
        static constexpr Duration kUploadTimeout = Duration::fromSeconds( 60 );

        /** @param endpoint 기동이 설정 글을 한 번 읽어 담은 주소입니다(`SecureURL::parseFromConfig` — 평문은 개발 빌드의 루프백만). */
        HTTPCrashReportUploader( IHTTPClient& client, SecureURL endpoint );

        TelemetryUploadResult upload( const CrashReportPayload& payload ) override;

    private:
        SecureURL    _endpoint;
        IHTTPClient* _pClient;
    };
} // namespace sw
