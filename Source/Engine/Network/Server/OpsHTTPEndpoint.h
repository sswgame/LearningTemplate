/**
 * @file OpsHTTPEndpoint.h
 * @brief 운영 HTTP 엔드포인트 — `HTTPServer` 위의 GET 경로 셋: `/metrics`(Prometheus 텍스트) · `/healthz` · `/readyz`.
 * @details - 서버는 `HTTPServerDispatch::OnReceive` 로 띄워 I/O 스레드에서 바로 답한다(서비스 스레드를 기다리지 않는다. 지표는 원자 값, 상태는 잠금 하나).
 *          - 요청 문법 · 상한은 `HTTPMessageParser` 가 본다. 머리가 `_maxRequestBytes` 를 넘으면 431, 몸이 있으면 413, 머리가 깨지거나 길이가 모순이면 400,
 *            GET 이 아니면 405, 모르는 경로는 404 이고 모두 답한 뒤 닫는다. HTTP/1.1 요청에 Host 가 없거나 둘이거나 틀리면 400(RFC 9112 3.2),
 *            루프백 바인드에 이 기계 이름이 아닌 Host 가 오면 421 이다(RFC 9110 7.4 — Jupyter · webpack-dev-server 의 Host 검사와 같은 DNS 리바인딩 막기).
 *          - 평문 · 따로 포트 · 기본 바인드는 이 기계만(`NetAddress::makeLoopback`)이다. Prometheus 스크레이프 · 감시자는 같은 기계나 사설망에서 온다.
 *            토큰 없이는 루프백 · 사설 주소에만 묶인다(`initialize` 가 그 밖을 거절). 모든 인터페이스 · 공용 주소는 Bearer 토큰이 있어야 열리고, 그때 요청마다 401 로 거른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Network/HTTP/HTTPServer.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class MetricRegistry;
    class ServiceHealthRegistry;

    /** @brief 운영 HTTP 엔드포인트 설정입니다. */
    struct OpsHTTPEndpointDesc
    {
        NetAddress _bindAddress{ NetAddress::makeLoopback( 9100 ) }; ///< 받을 주소 — 기본은 이 기계만. 포트 0 = 아무 포트(테스트)
        int32      _maxRequestBytes{ 8 * 1024 };                     ///< 요청 머리 상한(넘으면 431)
        Duration   _requestTimeout{};                                ///< 필수. 요청 하나의 마감(`ServerOpsPolicy::_requestTimeout`, 넘으면 408)
        /**
         * @brief 요청마다 요구하는 `Authorization: Bearer <토큰>` 의 토큰입니다. 비면 인증하지 않는다 — 그때 바인드는 루프백 · 사설 주소만 받는다(`initialize` 가 거절).
         * @details 모든 인터페이스(0.0.0.0) · 공용 주소에 열려면 토큰이 있어야 한다(Prometheus `authorization.credentials_file` 자리). 토큰은 설정 파일이 아니라 환경에서 읽는다(`ServerConfig::_opsTokenEnvironment`).
         */
        SecretText _bearerToken{};
    };

    /** @class OpsHTTPEndpoint @brief 운영 HTTP 엔드포인트입니다. */
    REFLECT( DevReflect )
    class SW_API OpsHTTPEndpoint final
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @param clock 요청 마감을 재는 시계입니다(`HTTPServer` 와 같다). */
        explicit OpsHTTPEndpoint( ClockReference clock );
        ~OpsHTTPEndpoint();

        OpsHTTPEndpoint( const OpsHTTPEndpoint& )            = delete;
        OpsHTTPEndpoint& operator=( const OpsHTTPEndpoint& ) = delete;

        /** @brief 전송(넘겨받는다) 위에 서버를 띄워 설정의 주소에서 받습니다. 레지스트리 둘은 빌려 쓴다(지표는 필수, 상태가 null 이면 탐침 경로는 404). */
        [[nodiscard]] bool initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const OpsHTTPEndpointDesc& settings,
                                       const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry );
        /** @brief 서버와 전송을 내립니다. 두 번 불러도 됩니다. */
        void shutdown();
        /** @brief 마감이 지난 요청에 408 로 답하고 닫습니다. 서버 루프가 주기적으로 부른다(답은 I/O 스레드가 한다). */
        void update() { _server.update(); }

        /** @brief 토큰 없이 열어도 되는 바인드(루프백 · 사설)면 true 입니다. 모든 인터페이스 · 공용 주소는 토큰이 있어야 한다. */
        [[nodiscard]] static bool isBindAllowedWithoutToken( const NetAddress& bindAddress ) { return bindAddress.isLoopbackOrPrivate(); }

    private:
        /** @brief 서버 처리기입니다. I/O 스레드에서 불린다. */
        void onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse );

        /**
         * @brief 요청 머리(빈 줄 앞까지) 하나를 서버와 같은 파서 · 상한으로 읽어 응답 전체를 @p outResponse 에 씁니다. 전송 없이 테스트한다.
         * @details 바인드는 기본값(루프백)이라 `Host` 는 이 기계 이름이어야 한다.
         * @return HTTP 상태 코드
         */
        FUNCTION( TestCallable )
        static int32 makeResponse( string_view requestHead, const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry, MonotonicNanoseconds now,
                                   const SecretText& bearerToken, string& outResponse );

        /**
         * @brief 받은 요청 하나에 답을 채웁니다(서버 처리기의 몸).
         * @param bindAddress 받는 주소. 루프백이면 `Host` 가 이 기계 이름(`localhost` · 루프백 IP)이어야 하고 아니면 421 이다(DNS 리바인딩 — 브라우저가 공격자의 이름으로
         *                    이 포트에 닿는다). 사설 · 모든 인터페이스 바인드는 스크레이프 대상을 이름으로 적는 설정이 있어 보지 않는다.
         * @param now 상태 판정 시각(단조)
         * @param bearerToken 비지 않으면 요청 머리의 `Authorization: Bearer` 가 같아야 한다(길이에만 시간이 드는 비교). 틀리거나 없으면 `/metrics` 는 401,
         *                    탐침 경로(`/healthz` · `/readyz`)는 상태 코드와 짧은 글만 준다(kubelet 탐침은 비밀 머리를 실을 수 없어 서비스별 보고는 숨긴다)
         */
        FUNCTION( TestCallable )
        static void respond( const HTTPServerRequest& request, const NetAddress& bindAddress, const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry,
                             MonotonicNanoseconds now, const SecretText& bearerToken, HTTPServerResponse& outResponse );

    private:
        PROPERTY( NoSave )
        HTTPServer                             _server;
        OnceInit<OpsHTTPEndpointDesc>          _settings;
        OnceInit<const MetricRegistry*>        _pMetricRegistry;
        OnceInit<const ServiceHealthRegistry*> _pHealthRegistry;
    };
} // namespace sw
