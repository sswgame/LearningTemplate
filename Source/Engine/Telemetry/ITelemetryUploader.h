/**
 * @file ITelemetryUploader.h
 * @brief 묶음을 바깥으로 보내는 업로더 꼴(`IUploader` · `NullUploader`)과, 닫힌 스풀 파일(JSON lines) 하나를 HTTP 창구로 보내는 구현입니다.
 * @details 언리얼 `IAnalyticsProvider` 의 자리입니다(공급자를 갈아 끼운다). 동의 · 표본 · 묶음 · 상한은 `TelemetrySubsystem` 가 지키고,
 *          업로더는 동의가 켜져 있을 때만 불립니다. 크래시 보고(`ICrashReportUploader.h`)도 같은 꼴을 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Network/SecureURL.h"
#include "Engine/Serialization/Serializer/SecretText.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IHTTPClient;

    /** @brief 올리기 결과입니다. 원격 측정 스풀 파일과 크래시 보고 묶음(`ICrashReportUploader`)이 함께 쓴다. */
    ENUM()
    enum class TelemetryUploadResult : uint8
    {
        Sent = 0, ///< 받는 쪽이 받았다. 서비스가 파일 · 묶음을 지운다
        Kept,     ///< 보내지 않고 둔다(기본 업로더). 파일은 상한 안에서 남는다
        Failed    ///< 보내다 실패. 다음 flush 에 다시
    };

    /** @brief 올릴 묶음 하나 — 닫힌 스풀 파일 하나입니다. 첫 줄이 문맥 줄(세션 · 빌드 · 플랫폼)입니다. */
    struct TelemetryUploadBatch
    {
        AbsolutePath _filePath{};
        string       _content{};
        string       _sessionID{};
        uint32       _eventCount{ 0 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class IUploader
     * @brief 묶음 하나를 보냅니다. 텔레메트리 스풀 파일(`TelemetryUploadBatch`)과 크래시 보고 묶음(`CrashReportPayload`)이 같은 꼴을 씁니다.
     * @details 업로더는 동의를 모릅니다. 동의는 서비스가 지키고(`ConsentLink`), 업로더는 보내기로 정해진 것에만 불립니다. 텔레메트리는 스풀 워커 스레드
     *          (`TelemetrySpool`)에서 어느 서비스 잠금도 쥐지 않은 채, 크래시 보고는 보고 프로세스 · 전용 스레드에서 막고 돕니다.
     * @tparam TPayload 올릴 묶음 형식
     */
    template <typename TPayload>
    class IUploader
    {
    public:
        IUploader()                              = default;
        IUploader( const IUploader& )            = default;
        IUploader& operator=( const IUploader& ) = default;
        virtual ~IUploader()                     = default;

        virtual TelemetryUploadResult upload( const TPayload& payload ) = 0;
    };

    /**
     * @class NullUploader
     * @brief 아무것도 보내지 않습니다(`Kept`). 기본 업로더라 동의해도 기계 밖으로 나가는 것은 없습니다.
     */
    template <typename TPayload>
    class NullUploader final : public IUploader<TPayload>
    {
    public:
        TelemetryUploadResult upload( const TPayload& payload ) override
        {
            (void)payload;
            return TelemetryUploadResult::Kept;
        }
    };

    // 기반 형식은 Engine 한 TU 에서 인스턴스화한다(ITelemetryUploader.cpp) — 내보낸 파생(`HTTPTelemetryUploader`)을 쓰는 TU 마다 암묵 인스턴스화하지 않게.
    extern template class SW_API_EXTERN_TEMPLATE IUploader<TelemetryUploadBatch>;
    using ITelemetryUploader    = IUploader<TelemetryUploadBatch>;
    using NullTelemetryUploader = NullUploader<TelemetryUploadBatch>;
} // namespace sw

namespace sw
{
    /**
     * @class HTTPTelemetryUploader
     * @brief 묶음을 `POST <endpoint>` 한 번으로 보냅니다 — 본문은 파일 그대로(`application/x-ndjson`), 헤더에 세션 · 사건 수 · API 키.
     * @details 보내기는 `IHTTPClient`(빌림)가 합니다. 엔진의 기본 창구(`NullHTTPClient`)는 보내지 않으므로 이 업로더도 실제로는 아무 데도 닿지 않습니다.
     *          2xx 면 `Sent`, 그 밖은 `Failed` 입니다.
     */
    class SW_API HTTPTelemetryUploader final : public ITelemetryUploader
    {
    public:
        /**
         * @param endpoint 기동이 설정 글을 한 번 읽어 담은 주소입니다(`SecureURL::parseFromConfig` — 평문은 개발 빌드의 루프백만).
         * @param apiKey   비면 키 머리를 싣지 않습니다. 업로더가 사는 동안 들고 있으므로 사라질 때 지우는 형식으로 받는다.
         */
        HTTPTelemetryUploader( IHTTPClient& client, const SecureURL& endpoint, const SecretText& apiKey );

        TelemetryUploadResult upload( const TelemetryUploadBatch& batch ) override;

    private:
        SecureURL    _endpoint;
        SecretText   _apiKey;
        IHTTPClient* _pClient;
    };
} // namespace sw
