/**
 * @file CrashReportUploader.h
 * @brief 크래시 보고 묶음 하나를 바깥으로 보내는 창구 — 인터페이스, 보내지 않는 기본값, HTTP 창구로 multipart 업로드를 만드는 구현입니다.
 * @details 업로더는 동의를 모릅니다 — 동의(`telemetry.crashReports`)는 `CrashReportSubsystem` 가 지키고, 업로더는 보내기로 정해진(Queued) 묶음에만 불립니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Network/SecureURL.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    class IHTTPClient;

    /** @brief 올리기 결과입니다. */
    ENUM()
    enum class CrashReportUploadResult : uint8
    {
        Sent = 0, ///< 받는 쪽이 받았다
        Kept,     ///< 보내지 않고 둔다(기본 업로더)
        Failed    ///< 보내다 실패
    };

    /** @brief 올릴 묶음 — 묶음 폴더의 매니페스트와 파일들입니다. */
    struct CrashReportUploadBundle
    {
        vector<AbsolutePath> _listFilePath{}; ///< 덤프 · 컨텍스트 · 스택 · 빵부스러기 · 로그(매니페스트 제외)
        string               _folder{};
        string               _sessionID{};
        string               _manifest{}; ///< manifest.json 의 글
    };
} // namespace sw

namespace sw
{
    /**
     * @class ICrashReportUploader
     * @brief 묶음 하나를 보냅니다. 보고 프로세스(`App -crash-reporter=<폴더>`)에서 막고 돕니다 — 게임 프로세스를 세우지 않는다.
     */
    class SW_API ICrashReportUploader
    {
    public:
        ICrashReportUploader()                                         = default;
        ICrashReportUploader( const ICrashReportUploader& )            = default;
        ICrashReportUploader& operator=( const ICrashReportUploader& ) = default;
        virtual ~ICrashReportUploader()                                = default;

        virtual CrashReportUploadResult upload( const CrashReportUploadBundle& bundle ) = 0;
    };
} // namespace sw

namespace sw
{
    /**
     * @class NullCrashReportUploader
     * @brief 아무것도 보내지 않습니다(`Kept`). 기본 업로더입니다.
     */
    class SW_API NullCrashReportUploader final : public ICrashReportUploader
    {
    public:
        CrashReportUploadResult upload( const CrashReportUploadBundle& bundle ) override;
    };
} // namespace sw

namespace sw
{
    /**
     * @class HTTPCrashReportUploader
     * @brief `POST <endpoint>` 한 번 — `multipart/form-data` 로 `manifest`(JSON)와 파일마다 한 부분. 덤프는 `upload_file_minidump` 이름으로 넣는다
     *        (Breakpad · Crashpad · Sentry 의 미니덤프 엔드포인트가 받는 이름). 2xx 면 `Sent`.
     * @details 보내기는 `IHTTPClient`(빌림)가 합니다. 엔진의 기본 창구(`NullHTTPClient`)는 보내지 않습니다.
     */
    class SW_API HTTPCrashReportUploader final : public ICrashReportUploader
    {
    public:
        static constexpr const utf8* kBoundary = "----SwCrashReportBoundary7d1f3a";

        /** @param endpoint 기동이 설정 글을 한 번 읽어 담은 주소입니다(`SecureURL::parseFromConfig` — 평문은 개발 빌드의 루프백만). */
        HTTPCrashReportUploader( IHTTPClient& client, const SecureURL& endpoint );

        CrashReportUploadResult upload( const CrashReportUploadBundle& bundle ) override;

    private:
        SecureURL    _endpoint;
        IHTTPClient* _pClient;
    };
} // namespace sw
