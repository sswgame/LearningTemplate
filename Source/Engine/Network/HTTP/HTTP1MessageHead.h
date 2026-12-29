/**
 * @file HTTP1MessageHead.h
 * @brief HTTP/1.1 메시지 머리(시작 줄 + 머리 줄)를 읽고 몸 길이를 정하는 파서입니다.
 * @details 쓰는 곳은 증분 메시지 파서 `HTTPMessageParser` 하나다(그 위에 바깥 HTTPS 호출 · 개발 전용 평문 GET · HTTP 서버 · 운영 엔드포인트).
 *          앞단과 길이를 다르게 고르게 되는 규칙(요청 밀반입)은 여기 한 곳에서 지킨다.
 *          - 머리 줄 문법(RFC 9110 5.1 · 5.5, RFC 9112 5): 이름은 tchar 만(앞 공백 = 접힌 줄 obs-fold, 이름 뒤 공백 모두 거절), 값에 CR · LF · NUL 이 없다. 이름은 대소문자를 가리지 않는다.
 *          - 몸 길이(RFC 9112 6.1 · 6.3): Content-Length 와 Transfer-Encoding 이 함께 오면 거절, 값이 다른 Content-Length 여럿 · 목록 · 숫자 아닌 값 거절,
 *            Transfer-Encoding 은 `chunked` 하나만 받는다(chunked 가 마지막이 아니거나 다른 코딩이 겹치면 거절 — 압축 해제기가 없다).
 *          - 요청의 Host(RFC 9112 3.2): HTTP/1.1 요청에 없거나, 두 줄이거나, `호스트[:포트]` 가 아니면 거절(400)한다(`HTTPAddress::parseAuthority`).
 *          - 머리 상한: `findEnd` 가 빈 줄을 찾기 전에도 상한을 넘으면 기다리지 않는다.
 *          언리얼은 클라이언트를 libcurl · WinHttp 에, 서버(HTTPServer 모듈)를 자체 파서에 맡겨 규칙이 둘로 갈린다. 여기는 한 곳에 둔다.
 *          결과의 글은 입력 바이트를 가리키므로 입력보다 오래 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 읽는 메시지의 방향입니다. */
    ENUM()
    enum class HTTPMessageType : uint8
    {
        Request = 0, ///< 서버가 받는 요청(요청 줄)
        Response,    ///< 클라이언트가 받는 응답(상태 줄)
    };

    /** @brief 머리 뒤 몸을 어떻게 읽을지입니다(RFC 9112 6.3). */
    ENUM()
    enum class HTTPBodyFraming : uint8
    {
        None = 0,      ///< 몸이 없다(길이 머리 없는 요청, 1xx · 204 · 304 응답)
        ContentLength, ///< `_contentLength` 바이트
        Chunked,       ///< chunked 구간들(`parseChunkSize`)
        UntilClose,    ///< 길이를 알리지 않은 응답 — 연결이 닫힐 때까지
    };

    /** @brief 받은 바이트에서 머리 끝(빈 줄)을 찾은 결과입니다. */
    ENUM()
    enum class HTTPHeadScan : uint8
    {
        NeedMore = 0, ///< 아직 빈 줄이 없고 상한 안이다
        Found,        ///< 머리가 끝났다
        TooLarge,     ///< 머리가 상한을 넘었다(빈 줄을 찾았든 아니든)
    };

    /** @brief 머리 줄 하나입니다. 두 글은 `parse` 에 준 바이트를 가리킨다(값 앞뒤 공백은 뺐다). */
    struct HTTP1Field
    {
        string_view _name{};
        string_view _value{};
    };

    /** @struct HTTP1MessageHead @brief 읽은 머리입니다. 파일 머리말 참고. */
    struct SW_API HTTP1MessageHead
    {
        static constexpr string_view kLineEnd = "\r\n";
        static constexpr string_view kHeadEnd = "\r\n\r\n";

        vector<HTTP1Field> _listHeader{};
        string_view        _method{};           ///< 요청만: 방법 토큰(대소문자 그대로)
        string_view        _target{};           ///< 요청만: origin-form 대상(`/` 로 시작, 질의 포함)
        uint64             _contentLength{ 0 }; ///< `_framing` 이 ContentLength 일 때 몸 길이
        const utf8*        _pError{ nullptr };  ///< `parse` 가 false 면 이유(정적 글)
        int32              _statusCode{ 0 };    ///< 응답만: 100 ~ 599
        HTTPBodyFraming    _framing{ HTTPBodyFraming::None };

        /**
         * @brief @p bytes 앞에서 머리 끝을 찾습니다. 찾으면 @p outHeadBytes 가 빈 줄 앞까지의 길이다(몸은 그 뒤 `kHeadEnd.size()` 부터).
         * @param maxHeadBytes 빈 줄까지 포함한 머리 상한이다.
         */
        [[nodiscard]] static HTTPHeadScan findEnd( string_view bytes, size_t maxHeadBytes, size_t& outHeadBytes );
        /** @brief 빈 줄 앞까지의 머리 @p head 를 읽습니다. 문법 · 길이 규칙을 어기면 false 이고 `_pError` 가 이유다. */
        [[nodiscard]] static bool parse( string_view head, HTTPMessageType type, HTTP1MessageHead& outValue );
        /** @brief chunked 구간 머리 줄(CRLF 앞까지)의 크기를 읽습니다. 16 진 1 ~ 15 자리 뒤에는 끝이나 `;확장` 만 온다(공백 거절 — 밀반입 기법이 흔히 쓰는 자리). */
        [[nodiscard]] static bool parseChunkSize( string_view line, uint64& outSize );
        /**
         * @brief 상태 코드 글(`3DIGIT`, RFC 9110 15 절)을 읽습니다. 숫자 세 자리이고 100 ~ 599 일 때만 true 이며, 아니면 @p outStatus 는 그대로입니다.
         * @details HTTP/2 `:status`(RFC 9113 8.3.2)도 이 함수로 읽는다. 0 은 `HTTPClientResponse` 에서 "응답 없음" 이라 받은 값이 그 자리에 들면 안 된다.
         */
        [[nodiscard]] static bool parseStatusCode( string_view text, int32& outStatus );
        /** @brief RFC 9110 token(tchar 한 자 이상)이면 true 입니다. 받는 머리 이름 · 방법과 쓰는 머리 이름(`HTTPHeader::isWritable`)이 같은 규칙을 쓴다. */
        [[nodiscard]] static bool isToken( string_view text );
        /** @brief CR · LF · NUL 이 있으면 true 입니다. 받는 머리 줄과 쓰는 머리 값이 같은 규칙으로 줄 주입을 막는다. */
        [[nodiscard]] static bool hasLineBreakOrNul( string_view text );

        /** @brief 이름이 같은(대소문자 무시) 첫 머리 줄입니다. 없으면 null 이다. */
        const HTTP1Field* findField( string_view name ) const;
    };
} // namespace sw
