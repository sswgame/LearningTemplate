/**
 * @file SecureURL.h
 * @brief 나눈 URL(`HTTPAddress`)과 비밀을 싣는 요청의 주소 형식(`SecureURL`)입니다.
 * @details 엔진의 HTTP 창구(`IHTTPClient` · 텔레메트리 · 크래시 보고 · Fileserve)와 GameFramework 의 HTTP 클라이언트(제공자 · 로그인 · 영수증 · 푸시)가 같은 형식을 쓴다.
 *          층마다 주소 규칙을 따로 두면 한쪽만 평문을 받는 틈이 생기므로 아래 층(엔진)에 하나로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

namespace sw
{
    /** @brief 나눈 URL 입니다. */
    struct SW_API HTTPAddress
    {
        static constexpr uint16 kDefaultHTTPPort  = 80;
        static constexpr uint16 kDefaultHTTPSPort = 443;

        string _host{};        ///< 소문자 이름 · IPv4 · 대괄호 없는 IPv6(TLS 서버 이름 · 주소 풀이가 그대로 쓴다). 머리에 쓸 때는 `makeAuthority`
        string _target{ "/" }; ///< 경로 + 쿼리(요청 줄에 그대로)
        uint16 _port{ 0 };
        uint8  _bSecure{ SW_FALSE };

        /**
         * @brief `http(s)://호스트[:포트][/경로][?쿼리]` 를 나눕니다. 사용자 정보, 조각(`#`), 빈 호스트, 틀린 포트가 있으면 false 입니다. 방식은 대소문자를 가리지 않고 호스트는 소문자로 둡니다.
         * @details IPv6 호스트는 대괄호로 감싼다(`https://[2001:db8::1]:8443/`, RFC 3986) — 대괄호 없는 쌍점 여럿 · 닫지 않은 대괄호 · IPv6 가 아닌 대괄호 글은 false 다.
         *          `isWritable` 이 아닌 주소(공백 · 제어 문자가 든 경로, 이름 글자가 아닌 호스트)도 false 다.
         */
        [[nodiscard]] static bool parse( string_view url, HTTPAddress& outAddress );
        /**
         * @brief `호스트[:포트]` 를 @p inoutAddress 의 `_host` · `_port` 로 읽습니다. 포트가 없으면 `_port` 는 그대로입니다. 규칙은 `parse` 의 출처 부분과 같다.
         * @details 서버가 받은 요청의 `Host` 값(RFC 9110 7.2, `uri-host [ ":" port ]`)도 이것으로 본다. 이름 글자는 `isWritable` 의 호스트 규칙이라 RFC 3986 reg-name 보다 좁다.
         */
        [[nodiscard]] static bool parseAuthority( string_view authority, HTTPAddress& inoutAddress );
        /**
         * @brief 요청 줄 · `Host` 머리에 그대로 써도 되면 true 입니다: 경로에 공백 · 제어 문자(0x00~0x20, 0x7F)가 없고, 호스트가 영숫자 · `-` · `.` · `_` · (IPv6 의) `:` 뿐이다.
         * @details 칸이 열려 있어 `parse` 뒤에 바뀔 수 있으므로 쓰는 쪽(`HTTPClientRequest::write`)이 한 번 더 본다. CR LF 가 지나가면 요청 줄 뒤에 머리나 두 번째 요청이 끼어든다.
         */
        [[nodiscard]] bool isWritable() const;
        /** @brief `Host` · `:authority` 머리의 글입니다 — IPv6 는 대괄호로 감싸고, 그 방식의 기본 포트면 포트를 뺍니다. */
        [[nodiscard]] string makeAuthority() const;
    };

    /**
     * @class SecureURL
     * @brief 바깥에 닿는 주소입니다(제공자 · 텔레메트리 · 크래시 보고 · Fileserve). `parse` 는 `https://` 만 받습니다.
     * @details 비밀(서명 어서션 · 액세스 토큰 · 출판사 키 · 텔레메트리 키)을 싣는 요청의 주소라, 설정 글 하나가 `http://` 여도 평문으로 나가지 않게 형식으로 막는다.
     *          평문은 개발 빌드가 설정 글을 읽을 때(`parseFromConfig`) 루프백 호스트만 받는다. 그 길은 `SW_DEV_ONLY_FUNCTION` 을 거치므로 배포 빌드에는 없다.
     */
    class SW_API SecureURL
    {
    public:
        /** @brief `https://` 주소면 그 값입니다. `http://` 와 틀린 주소는 오류입니다(대상은 @p url). */
        [[nodiscard]] static expected<SecureURL> parse( string_view url );
        /**
         * @brief 설정 · 서비스 계정 파일 · 실행 인자의 주소 글을 읽습니다. 배포 빌드는 `parse` 와 같습니다.
         * @details 개발 빌드는 루프백 호스트(`127.0.0.1` · `::1` · `localhost`)의 `http://` 도 받는다(테스트 · 자동화 세션의 평문 가짜 서버 · `adb reverse` 로 건 Fileserve).
         *          같은 기계 밖으로 나가지 않는 주소라 길목에서 엿보거나 바꿀 수 없다.
         */
        [[nodiscard]] static expected<SecureURL> parseFromConfig( string_view url );

        /** @brief 빈 주소입니다(요청을 채우기 전). HTTP 클라이언트는 빈 주소의 요청을 보내지 않고 전송 실패로 끝냅니다. */
        SecureURL() = default;

        /**
         * @brief 이 주소와 방식 · 호스트 · 포트가 같은 @p url 을 읽습니다. 기반 주소에 경로 · 쿼리를 붙인 요청 주소가 씁니다.
         * @details 붙인 글(거래 id · 토큰)이 호스트를 바꾸면(`https://a` + `.evil/…`) 오류다. 평문 기반(개발 빌드의 루프백)이면 결과도 그 호스트의 평문이다.
         *          방식 · 호스트의 대소문자와 생략한 기본 포트는 `HTTPAddress::parse` 가 맞춘 뒤 견준다. 오류의 대상 글은 출처(호스트 · 포트)뿐이고 쿼리의 키 · 토큰은 싣지 않는다.
         *          부르는 쪽은 실패를 빈 주소로 바꿔 넘기지 말고 오류로 끝낸다. 빈 주소는 전송 실패로 보여 원인이 가려진다.
         */
        [[nodiscard]] expected<SecureURL> parseSameOrigin( string_view url ) const;
        /** @brief 설정 글 @p url 이 있으면 이 값을 `parseFromConfig` 로 바꿉니다. 비면 공식 주소(지금 값)를 둡니다. 규칙 밖 글이면 오류이고 값은 그대로입니다. */
        [[nodiscard]] expected<void> overrideFromConfig( string_view url );

        bool               empty() const { return _text.empty(); }
        const string&      str() const { return _text; }
        const HTTPAddress& getAddress() const { return _address; }

    private:
        [[nodiscard]] static expected<SecureURL> parseDevelopmentLoopback( string_view url );

    private:
        string      _text{};
        HTTPAddress _address{};
    };
} // namespace sw
