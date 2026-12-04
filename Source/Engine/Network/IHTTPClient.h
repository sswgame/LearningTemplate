/**
 * @file IHTTPClient.h
 * @brief 텔레메트리 · 크래시 보고가 바깥으로 보낼 때 쓰는 HTTP 창구 — 요청 · 응답 값과 인터페이스, 그리고 아무것도 보내지 않는 기본 구현입니다.
 * @details 엔진은 배포용 네트워크 클라이언트를 싣지 않습니다(개발 전용 평문 GET 클라이언트 `PlainHTTPClient`(Fileserve 장치 전송)만 `Net/Dev` 에 있고 배포는 짓지 않는다). 업로더(`HTTPTelemetryUploader` · `HTTPCrashReportUploader`)는 요청을 만들어 이 창구에
 *          넘기기까지만 하고, 기본 창구(`NullHTTPClient`)는 보내지 않고 거절합니다. 배포 게임은 플랫폼 HTTP(WinHTTP · libcurl · 콘솔 SDK)로
 *          `IHTTPClient` 를 구현해 끼웁니다. 테스트는 요청을 받아 적기만 하는 가짜를 끼웁니다.
 */
#pragma once
#include "Core/Container/pair.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Network/SecureURL.h"

namespace sw
{
    /** @brief HTTP 요청 하나입니다. */
    struct HTTPRequest
    {
        vector<pair<string, string>> _listHeader{};
        string                       _method{ "POST" };
        SecureURL                    _url{}; ///< `https://` 만(개발 빌드는 루프백의 `http://` 도). 비면 창구가 보내지 않는다
        string                       _body{};

        /** @brief 이름의 헤더 값입니다(대소문자 무시). 없으면 빈 글입니다. */
        SW_API string_view findHeader( string_view name ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief HTTP 응답입니다. `_status` 0 은 보내지 못함(연결 · 거절)입니다. */
    struct HTTPResponse
    {
        vector<uint8> _body{}; ///< 응답 본문(내려받기 — Fileserve). 보내기만 하는 쪽(텔레메트리 · 크래시 보고)은 보지 않는다
        string        _error{};
        int32         _status{ 0 };

        bool isSuccess() const { return 200 <= _status && _status < 300; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class IHTTPClient
     * @brief 요청 하나를 보내고 응답을 기다리는 창구입니다. 부르는 쪽이 정한 스레드에서 막고 돕니다(텔레메트리는 서비스의 스풀 워커 스레드, 크래시 보고는 보고 프로세스 · 전용 스레드).
     */
    class SW_API IHTTPClient
    {
    public:
        IHTTPClient()                                = default;
        IHTTPClient( const IHTTPClient& )            = default;
        IHTTPClient& operator=( const IHTTPClient& ) = default;
        virtual ~IHTTPClient()                       = default;

        virtual HTTPResponse send( const HTTPRequest& request ) = 0;
    };
} // namespace sw

namespace sw
{
    /**
     * @class NullHTTPClient
     * @brief 아무것도 보내지 않고 거절합니다(`_status` 0, "network disabled"). 엔진의 기본 창구입니다.
     */
    class SW_API NullHTTPClient final : public IHTTPClient
    {
    public:
        HTTPResponse send( const HTTPRequest& request ) override;
    };
} // namespace sw
