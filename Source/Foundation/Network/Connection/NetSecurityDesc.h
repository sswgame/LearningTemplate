/**
 * @file NetSecurityDesc.h
 * @brief UDP 연결의 보안 설정 — 방식(평문 · 암호화), 서버의 세션 토큰 인증기, 클라이언트가 연결 때 내미는 자격입니다.
 * @details 암호화(`NetSecurityMode::Encrypted`)는 연결 수립에 일회 X25519 키 교환, 그 뒤 데이터 · 끊기 패킷마다 AEAD(nonce = 방향 IV XOR 64 비트 패킷 번호,
 *          1024 재전송 방지 창)다 — Valve GameNetworkingSockets · 언리얼 AESGCMHandlerComponent 와 같은 모양. 방식 · 토큰 결속 여부는 프로토콜 id 에 섞여
 *          협상하지 않는다(`NetProtocolFeature` — 한쪽만이면 SecurityMismatch).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Network/Security/NetSecurityConstant.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class INetSecurityProvider;

    /** @brief UDP 보안 방식입니다 — 양쪽이 같아야 한다(다르면 `SecurityMismatch` 로 거절, 협상 없음 = 다운그레이드 없음). */
    ENUM()
    enum class NetSecurityMode : uint8
    {
        LanUnsecured = 0, ///< 평문 — 테스트 · 루프백 · LAN 전용임을 이름이 말한다. Shipping 서버는 루프백 리슨일 때만 연다(`NetSessionParams::tryMakeServer`)
        Encrypted,        ///< X25519 + AEAD. 인증기가 있으면 세션 비밀에 묶이고(중간자 불가), 없으면 일회 키만(도청만 막는다 — 개발 빌드 전용, Shipping 서버는 listen 실패)
    };

    /** @brief 접속 인증의 결과입니다. */
    ENUM()
    enum class NetAuthenticationResult : uint8
    {
        Rejected = 0, ///< 모르는 토큰이거나 받지 않는 주체다.
        Pending,      ///< 토큰은 맞지만 받을지 아직 모른다(배정 명단을 읽는 중). 서버는 답하지 않고, 클라이언트가 되풀이한 응답에 다시 묻는다(언리얼 `PreLoginAsync` 가 답을 미루는 자리)
        Accepted,
    };

    /**
     * @class INetConnectAuthenticator
     * @brief 서버 — 클라이언트가 내민 세션 토큰으로 세션 비밀과 주체(계정)를 찾습니다(로그인 키트가 구현).
     * @warning 네트워크 스레드(`NetEndpoint::update` 를 도는 스레드)에서 `NetEndpoint` 잠금을 쥔 채 불린다 — `NetEndpoint` 를 부르지 말고 빨라야 하며 스레드 안전해야 한다.
     */
    class INetConnectAuthenticator
    {
    public:
        INetConnectAuthenticator()          = default;
        virtual ~INetConnectAuthenticator() = default;

        INetConnectAuthenticator( const INetConnectAuthenticator& )            = delete;
        INetConnectAuthenticator& operator=( const INetConnectAuthenticator& ) = delete;

        /** @brief 토큰을 보고 받을지 정합니다. `Rejected` 가 아니면 @p outSecret 을 채웁니다(엔드포인트가 보류한 응답의 증명도 확인한다). @p outPrincipalID 는 `Accepted` 일 때만 채웁니다. */
        [[nodiscard]] virtual NetAuthenticationResult authenticate( const uint8* pToken, int32 tokenSize, NetSessionSecret& outSecret, uint64& outPrincipalID ) = 0;
    };

    /** @brief `NetEndpointDesc::_security` 입니다. */
    struct NetSecurityDesc
    {
        INetSecurityProvider*     _pProvider{ nullptr };      ///< Encrypted 면 필수(GameFramework 가 공개한 `INetSecurityProvider` 서브시스템)
        INetConnectAuthenticator* _pAuthenticator{ nullptr }; ///< 서버 — 있으면 토큰 없는 · 모르는 토큰 · 증명이 틀린 연결을 거절한다
        NetSecurityMode           _mode{ NetSecurityMode::LanUnsecured };
        NetAEADAlgorithm          _algorithm{ NetAEADAlgorithm::AES256Gcm };
    };

    /** @brief 클라이언트가 연결 때 내미는 것 — 로그인 키트가 TLS 로 받은 세션 토큰과 세션 비밀입니다. */
    struct NetConnectCredentials
    {
        uint8            _arrToken[NetSecurityConstant::kMaxTokenSize]{};
        int32            _tokenSize{ 0 };
        NetSessionSecret _secret{};

        /** @brief 토큰 · 세션 비밀을 지웁니다(키를 유도한 뒤 · 연결을 닫은 뒤). 값 대입은 컴파일러가 없앨 수 있어 `Memory::secureZero` 로 지운다. */
        void secureZero()
        {
            Memory::secureZero( _arrToken, sizeof( _arrToken ) );
            Memory::secureZero( _secret._arrByte, sizeof( _secret._arrByte ) );
            _tokenSize = 0;
        }
    };
} // namespace sw
