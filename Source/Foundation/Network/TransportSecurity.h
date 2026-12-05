/**
 * @file TransportSecurity.h
 * @brief 서버가 밖 저장소(SQL · 캐시)에 붙을 때의 전송 보안 판정입니다. 이 기계 밖으로 나가는 연결은 인증서와 서버 이름을 확인하는 TLS 만 받습니다.
 * @details 드라이버마다 판정을 따로 두면 한쪽만 느슨해진다. 드라이버는 자기 설정을 `TransportProtection` 으로 바꿔 넘기고, 설정 글을 판정에 그대로 넘기는 길은 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

namespace sw
{
    /** @brief 연결의 보호 수준입니다. 인증서만 보고 이름을 보지 않는 TLS(libpq `verify-ca` · `require`)는 `Plaintext` 로 친다. 가로채는 쪽이 제 인증서를 내밀 수 있다. */
    enum class TransportProtection : uint8
    {
        Plaintext = 0,
        VerifiedTLS ///< 신뢰 체인과 서버 이름(또는 고정한 인증서)을 확인한다
    };

    /**
     * @struct TransportSecurity
     * @brief 파일 머리말을 참고하세요.
     */
    struct SW_API TransportSecurity
    {
        /**
         * @brief 호스트 글이 이 기계를 가리키면 true 입니다: `localhost`, 루프백 주소(`127.0.0.0/8` · `::1`, `NetAddress::isLoopback`), 로컬 소켓 경로(`/…`, Windows 드라이브 절대 경로 `C:\…` · `C:/…`).
         * @details 주소로 읽히는 글은 경로로 보지 않는다(`a::1` 은 드라이브 `a:` 가 아닌 IPv6). `127.0.0.1.example` 같은 이름은 루프백이 아니다.
         */
        [[nodiscard]] static bool isLocalHost( string_view host );
        /** @brief @p host 가 이 기계 밖인데 @p protection 이 `VerifiedTLS` 가 아니면 @p pMessage 를 글로 하는 오류입니다(대상은 @p host). */
        [[nodiscard]] static expected<void> validate( string_view host, TransportProtection protection, const utf8* pMessage );
    };
} // namespace sw
