/**
 * @file CacheEndpoint.h
 * @brief 서버 설정의 캐시 항목(`ServerCacheEntry`) 하나로 휘발성 저장소를 만듭니다. 캐시 항목은 드라이버 이름, 엔드포인트, 비밀로 이루어집니다.
 * @details - "memory": 이 키트가 만들지 않는다. 서버 조립(`OnlineServerRuntime`)이 기반 계층의 메모리 구현을 직접 만든다(서버 한 대나 개발용).
 *          - "resp": `RESPCacheStore`(Valkey, Garnet)이다. 엔드포인트는 `host:port[?prefix=game1:&timeout=2000&tls=1&ca=<신뢰 PEM 파일>&user=<ACL 사용자>]` 형식이다.
 *            host 는 IPv4 · `[IPv6]` 문자열이나 호스트 이름이다. 이름은 기동 때 한 번 운영체제 해석기로 푼다(`PlatformSocketUtil::tryResolveAddress`).
 *            비밀은 비밀번호 하나다(사용자 이름은 엔드포인트에 둔다, libpq 의 `user=` 와 같다). 이 기계 밖 host 는 `tls=1` 이고 비밀번호가 있어야 한다(`TransportSecurity` · `validateSecret`).
 *          - 그 밖의 이름이나 잘못된 엔드포인트는 분명한 오류를 남기고 기동을 멈춘다. 다른 드라이버로 대신하지 않는다.
 *          만들기는 이 키트의 모듈 서브시스템(`ICacheStoreDriver` 로 공개, CacheEndpoint.cpp)이 하고, 서버 조립은 그 타입으로 찾는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    class ICacheStore;

    /** @brief RESP 엔드포인트 문자열을 해석한 결과입니다. */
    struct SW_KIT_SERVER_API CacheEndpoint
    {
        string     _host{};
        string     _keyPrefix{};
        string     _userName{};  ///< `user=` 값이다. 비면 `AUTH <비밀번호>` 로 보낸다
        string     _trustFile{}; ///< `ca=` 값이다. TLS 신뢰 PEM 이며 비면 Dev 개발용 인증서를 쓴다
        NetAddress _address{};
        Duration   _timeout{ Duration::fromMilliseconds( 2000 ) }; ///< `timeout=` 값이다
        uint8      _bTLS{ SW_FALSE };

        // 캐시 팩토리의 드라이버 이름 · 엔드포인트 해석입니다(만들기는 키트의 모듈 서브시스템 — 파일 머리말).
        static constexpr const utf8* kRESPDriverName  = "resp";
        static constexpr uint16      kDefaultRESPPort = 6379;

        /** @brief 엔드포인트 문자열을 해석합니다. 호스트 이름이면 DNS 를 묻는 막는 호출입니다. 모르는 인자이거나 같은 인자를 두 번 적었거나 값이 깨졌거나 풀리지 않거나 밖 host 에 TLS 가 없으면 실패 이유를 반환합니다. */
        [[nodiscard]] static expected<void> parseEndpoint( string_view endpoint, CacheEndpoint& outEndpoint );

        /**
         * @brief 이 기계 밖 host 에는 AUTH 비밀번호가 있어야 합니다. @p secret 이 비면(설정이 비밀을 주지 않았다) 오류입니다.
         * @details TLS 는 길을 지킬 뿐 누가 붙는지는 가리지 않는다. 비밀번호 없는 캐시는 망 안 누구나 세션 · nonce · 시도 창을 읽고 지울 수 있다(Redis 보안 안내가 요구하는 `requirepass`).
         *          이 기계 안(루프백 · 로컬 경로) 개발 흐름은 비밀번호 없이 붙는다.
         */
        [[nodiscard]] expected<void> validateSecret( string_view secret ) const;
    };
} // namespace sw
