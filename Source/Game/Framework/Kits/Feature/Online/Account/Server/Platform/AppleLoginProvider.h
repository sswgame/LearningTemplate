/**
 * @file AppleLoginProvider.h
 * @brief 애플 로그인 제공자입니다(OnlineKits A4). ID 토큰 확인은 공통 OIDC 구현(`OIDCLoginProvider`)이 하고, 인가 코드 교환과 탈퇴 때 토큰 철회를 더합니다.
 * @details 애플은 탈퇴한 계정의 토큰을 철회하라고 요구한다(App Store 심사 지침 5.1.1(v)). 철회에는 ID 토큰이 아니라 인가 코드를 교환해 받은 refresh token 이 필요하다.
 *          - 티켓은 `ID 토큰|nonce|인가 코드`다(nonce 가 없으면 `ID 토큰||인가 코드`, 인가 코드가 없으면 `OIDCLoginProvider` 와 같은 `ID 토큰[|nonce]` — 그때는 연동 비밀이 없어 철회할 것이 없다).
 *          - client secret 은 서버가 서명 키(.p8 PEM)로 만드는 JWT 다(`JWTUtil::tryMakeSigned`, ES256): `kid` = 서명 키 id, `iss` = 팀 id, `sub` = client id(`clientIDs` 의 첫 값),
 *            `aud` = `https://appleid.apple.com`, 수명 24 시간(애플 상한 6 개월보다 짧다). 만료 1 시간 전에 다시 만든다.
 *          - 인가 코드 교환(`POST /auth/token`, form `grant_type=authorization_code`)의 `refresh_token` 이 `PlatformLoginVerification::_linkSecret` 이다. 교환이 실패해도 로그인은
 *            성공한다(ID 토큰은 이미 확인했다) — 연동 비밀만 없다.
 *          - 철회(`POST /auth/revoke`, form `token` · `token_type_hint=refresh_token`): 200 이면 철회, 400 `invalid_grant` 는 이미 무효라 철회한 것으로 본다. 5xx · 전송 실패 · `invalid_client`(설정 문제)는
 *            `_bUnavailable` — 대기열에 남아 다시 시도한다.
 *          HTTP 클라이언트가 둘이다(ID 토큰의 JWKS 용과 이 제공자의 교환 · 철회 용) — 클라이언트의 응답은 소유한 쪽이 모두 회수하기 때문이다. 서비스 스레드 하나에서 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Network/HTTP/HTTPMessageParser.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/IPlatformLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/OIDCLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/PlatformLoginProviderConfig.h"
#include "Game/Framework/Runtime/Online/Service/PendingRequestTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HTTPClient;
    class INetSecurityProvider;

    /**
     * @class AppleLoginProvider
     * @brief 애플 로그인 제공자입니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API AppleLoginProvider final : public IPlatformLoginProvider
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr const utf8* kAudience         = "https://appleid.apple.com";
        static constexpr const utf8* kDefaultTokenURL  = "https://appleid.apple.com/auth/token";
        static constexpr const utf8* kDefaultRevokeURL = "https://appleid.apple.com/auth/revoke";

        /** @brief 인가 코드 교환 주소입니다. 설정이 비었으면 공식 주소(`kDefaultTokenURL`)입니다. */
        static SecureURL resolveTokenURL( const PlatformLoginProviderConfig& settings );
        /** @brief 토큰 철회 주소입니다. 설정이 비었으면 공식 주소(`kDefaultRevokeURL`)입니다. */
        static SecureURL resolveRevokeURL( const PlatformLoginProviderConfig& settings );

        /**
         * @brief 서명 키를 환경 변수(`settings._keySecretEnvironment`)에서 읽어 만듭니다. 읽지 못하면 오류를 남기고 nullptr 입니다.
         * @param pOIDCClient ID 토큰 확인(JWKS)용. @param pAppleHTTPClient 교환 · 철회용. 둘 다 빌려 쓰며 서로 다른 객체여야 합니다.
         */
        static unique_ptr<IPlatformLoginProvider> create( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pSecurity, HTTPClient* pOIDCClient,
                                                          HTTPClient* pAppleHTTPClient );
        /** @brief 서명 키를 이미 가진 쪽(테스트)이 만듭니다. */
        AppleLoginProvider( const PlatformLoginProviderConfig& settings, const SecretText& signingKeyPEM, INetSecurityProvider* pSecurity, HTTPClient* pOIDCClient,
                            HTTPClient* pAppleHTTPClient );
        ~AppleLoginProvider() override;

        const utf8* getName() const override { return _settings._name.c_str(); }
        /** @brief `_bRequireNonce` 면 티켓의 가운데 칸(nonce)을 꺼냅니다. 쪼개기는 안쪽 OIDC 와 같다(`OIDCLoginProvider::splitTicket`). */
        bool   tryGetServerNonce( const SecretBytes& ticketBytes, string& outNonce ) const override;
        uint64 submitVerification( const SecretBytes& ticketBytes, UnixMilliseconds now ) override;
        int32  pollVerifications( vector<PlatformLoginVerification>& outListVerification ) override;
        void   update( UnixMilliseconds now ) override;
        bool   supportsRevocation() const override { return true; }
        uint64 submitRevocation( string_view linkSecret, UnixMilliseconds now ) override;
        int32  pollRevocations( vector<PlatformLoginRevocation>& outListRevocation ) override;

    private:
        /** @brief ID 토큰 확인이 끝났습니다. 확인됐고 인가 코드가 있으면 교환으로 잇고, 아니면 그대로 끝냅니다. */
        void   onVerified( PlatformLoginVerification verified, const SecretText& code );
        void   submitExchange( PlatformLoginVerification verified, const SecretText& code );
        void   finishExchange( PlatformLoginVerification verified, const HTTPClientResponse& response );
        void   finishRevocation( uint64 revocationID, const HTTPClientResponse& response );
        uint64 submitForm( const SecureURL& url, const vector<HTTPHeader>& listForm );
        /** @brief 교환 · 철회 · client secret 이 쓰는 client id 입니다(`clientIDs` 의 첫 값). 설정 검사(`isValidSettings`)가 빈 목록을 막는다. */
        const string& getClientID() const;
        /** @brief 지금 쓸 client secret(JWT)을 반환합니다. 서명하지 못하면 빈 값입니다. 테스트가 봅니다. @p now 는 `iat` · `exp` 의 유닉스 시각입니다. */
        FUNCTION( TestCallable )
        SecretText makeClientSecret( UnixMilliseconds now );

    private:
        PlatformLoginProviderConfig                            _settings;
        OIDCLoginProvider                                      _oidc;
        SecretText                                             _signingKeyPEM; ///< 사라질 때 지운다
        SecretText                                             _clientSecret;  ///< 서명한 JWT 다(수명 24 시간). 사라질 때 지운다
        SecureURL                                              _tokenURL;
        SecureURL                                              _revokeURL;
        PendingRequestTable<uint64, PlatformLoginVerification> _innerVerifications; ///< 안쪽 OIDC 확인을 기다리는 티켓(안쪽 번호 → 인가 코드)이다
        EventBuffer<PlatformLoginVerification>                 _verificationBuffer;
        EventBuffer<PlatformLoginRevocation>                   _revocationBuffer;
        vector<PlatformLoginVerification>                      _listInnerScratch;
        PendingRequestTable<uint64, HTTPClientResponse>        _exchangeTable; ///< 애플 서버의 답을 기다리는 교환 · 철회 요청이다
        INetSecurityProvider*                                  _pSecurity;
        HTTPClient*                                            _pAppleHTTPClient;
        UnixMilliseconds                                       _secretExpires;
        UnixMilliseconds                                       _now; ///< 마지막 `update` 의 시각이다(교환의 client secret 서명)
        IDAllocator<uint64>                                    _verificationIDAllocator;
        IDAllocator<uint64>                                    _revocationIDAllocator;
    };
} // namespace sw
