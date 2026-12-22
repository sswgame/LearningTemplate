/**
 * @file IHTTPClient.h
 * @brief 텔레메트리 · 크래시 보고 · Fileserve 가 요청 하나를 보내고 응답까지 막는 HTTP 창구와, 아무것도 보내지 않는 기본 구현입니다.
 * @details 요청 · 응답 형식은 비동기 HTTP 클라이언트와 같은 `HTTPClientRequest` · `HTTPClientResponse` 다. 머리 · 본문이 지우는 버퍼라 키를 실은 요청을 따로 지우지 않는다.
 *          엔진은 배포용 네트워크 클라이언트를 싣지 않습니다(개발 전용 평문 GET 클라이언트 `PlainHTTPClient`(Fileserve 장치 전송)만 `Dev/Engine/Net/Network` 에 있고 배포는 짓지 않는다).
 *          업로더(`HTTPTelemetryUploader` · `HTTPCrashReportUploader`)는 요청을 만들어 이 창구에 넘기기까지만 한다. 게임은 GameFramework 의 `BlockingHTTPClient` 를 끼우고,
 *          테스트는 요청을 받아 적기만 하는 가짜를 끼웁니다.
 */
#pragma once
#include "Core/Base/Macros.h"

namespace sw
{
    struct HTTPClientRequest;
    struct HTTPClientResponse;

    /**
     * @class IHTTPClient
     * @brief 요청 하나를 보내고 응답을 기다리는 창구입니다. 부르는 쪽이 정한 스레드에서 막고 돕니다(텔레메트리는 서비스의 스풀 워커 스레드, 크래시 보고는 보고 프로세스 · 전용 스레드).
     */
    class IHTTPClient
    {
    public:
        IHTTPClient()                                = default;
        IHTTPClient( const IHTTPClient& )            = default;
        IHTTPClient& operator=( const IHTTPClient& ) = default;
        virtual ~IHTTPClient()                       = default;

        /** @brief 보내지 못하면 전송 실패 응답(`HTTPResponseKind::TransportFailed`, 상태 0)입니다. */
        virtual HTTPClientResponse send( const HTTPClientRequest& request ) = 0;
    };
} // namespace sw

namespace sw
{
    /**
     * @class NullHTTPClient
     * @brief 아무것도 보내지 않고 전송 실패("network disabled")로 답합니다.
     */
    class SW_API NullHTTPClient final : public IHTTPClient
    {
    public:
        HTTPClientResponse send( const HTTPClientRequest& request ) override;
    };
} // namespace sw
