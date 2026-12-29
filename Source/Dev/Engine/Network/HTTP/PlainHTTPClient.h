/**
 * @file PlainHTTPClient.h
 * @brief 개발 전용 평문 HTTP/1.1 GET 클라이언트입니다(TLS 없음). 장치가 PC 의 팩 폴더를 받는 Fileserve 전송(`FileServeContentSource`)이 쓴다.
 * @details 콘텐츠 소스는 엔진이 첫 팩을 읽기 전(`android_main`)에 걸어야 하는데 실제 HTTP 클라이언트(GameFramework `BlockingHTTPClient`)는
 *          그때 없다 — 그래서 Engine 바로 위 개발 라이브러리(EngineDev)에 막는 GET 하나만 하는 작은 클라이언트를 둔다(`PlatformSocketUtil` 의 TCP 연산 위). 요청마다 연결 하나(`Connection: close`)라 상태가 없고
 *          여러 스레드가 함께 불러도 된다. 리다이렉트 · 압축 · 1xx · keep-alive 는 하지 않는다.
 *          시한은 잇기 · 보내기 · 받기를 덮지만 호스트 이름 해석(`getaddrinfo`, OS 해석기 시한)은 덮지 않는다. `-fileserve` 에는 IP 리터럴(`adb reverse` 면 127.0.0.1)을 준다.
 *          응답은 믿지 않는다. 문법 · 몸 길이 규칙 · 1xx 거절 · chunked 몸 · 머리말 · 본문 · 원시 바이트 상한은 엔진의 HTTP/1.1 파서 하나(`HTTPMessageParser`)가 보고,
 *          여기서는 요청 시한만 본다. 넘치면 그 요청은 전송 실패(상태 0 + 까닭)다. 한도는 `EngineConfig::_fileServe`(`FileServeSettings`).
 *          EngineDev 라 배포 구성은 짓지 않는다. 언리얼 쿡 데이터 네트워크 파일(`FNetworkPlatformFile`)의 개발 전용 전송 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Network/HTTP/IHTTPClient.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 받은 바이트로 응답을 풀어 본 결과입니다. */
    ENUM()
    enum class HTTPResponseParseStatus : uint8
    {
        Incomplete, ///< 더 받아야 한다
        Complete,   ///< 응답 하나가 끝났다(상태 코드 · 본문이 찼다)
        Rejected,   ///< 문법 · 한도 위반이거나 끝나기 전에 닫혔다(전송 실패, `getFailureText` 가 이유다)
    };

    /**
     * @class PlainHTTPClient
     * @brief 평문 HTTP/1.1 GET 하나를 막고 보내는 `IHTTPClient` 입니다. 파일 머리말 참고.
     */
    class SW_DEV_ENGINE_API PlainHTTPClient final : public IHTTPClient
    {
    public:
        /** @param settings 응답 한도 · 시한(복사해 둔다). */
        explicit PlainHTTPClient( const FileServeSettings& settings );

        /** @brief GET 만 받는다(그 밖은 전송 실패). URL 은 `http://<호스트>[:<포트>][/<경로>[?<질의>]]` 이다. */
        HTTPClientResponse send( const HTTPClientRequest& request ) override;

        /** @brief 서버 뿌리 주소(`http://<호스트>[:<포트>]` — 경로 · 질의 · 끝 `/` 없음)이면 true 입니다. 끝점 경로(`/stat` …)를 이 뒤에 붙인다(`-fileserve`). */
        [[nodiscard]] static bool isServerRootURL( string_view url );

    private:
        friend struct PlainHTTPClientTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 받은 바이트 @p bytes 전부로 응답 하나를 풉니다(`send` 와 같은 파서를 한 번에 먹인다 — 테스트 입구).
         * @param bStreamEnded 저쪽이 연결을 닫았으면 true 다. 길이 없는 본문은 닫힘이 끝이고, 그 밖은 끝나기 전 닫힘이 거절이다.
         * @param maxHeaderBytes 상태 줄 + 헤더(빈 줄까지) 상한이고 트레일러 합에도 같은 상한이다(청크 크기 줄은 파서의 고정 상한).
         * @param maxBodyBytes 본문 상한이다. 원시 바이트(머리말 + chunked 틀 포함)는 `maxHeaderBytes + 2 × maxBodyBytes` 까지다.
         */
        [[nodiscard]] static HTTPResponseParseStatus parseResponse( string_view bytes, bool bStreamEnded, uint32 maxHeaderBytes, uint32 maxBodyBytes, HTTPClientResponse& outResponse );
        /**
         * @brief URL 을 연결 대상(`호스트[:포트]`)과 요청 대상(`/경로?질의`)으로 나눕니다.
         * @return `http://` 가 아니거나, 출력 가능한 ASCII(0x21 ~ 0x7E) 밖 글자 · 사용자 정보(`@`) · 조각(`#`)이 있거나 호스트가 비면 false 입니다 — 요청 줄에 CR · LF · 공백이 들어가지 않는다.
         */
        [[nodiscard]] static bool splitURL( string_view url, string& outHostAndPort, string& outTarget );

    private:
        FileServeSettings _settings;
    };
} // namespace sw
