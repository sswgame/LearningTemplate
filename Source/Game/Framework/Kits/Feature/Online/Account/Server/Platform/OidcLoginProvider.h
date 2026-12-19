/**
 * @file OidcLoginProvider.h
 * @brief OIDC ID 토큰 제공자입니다. JWT 서명(RS256, ES256, JWKS 캐시)과 `iss`, `aud`, `exp`, `iat`, `nonce` 를 확인해 주체(`sub`)를 돌려줍니다. 구글, 애플, 카카오는 설정만으로 쓸 수 있습니다.
 * @details - JWKS 는 처음 확인할 때, `_jwksRefreshInterval` 마다, 모르는 kid 가 올 때 다시 받는다. 모르는 kid 는 키 회전일 수 있으며 `_minRefetchInterval` 이상 간격을 두고 받는다. 받는 동안 도착한 티켓은 기다린다.
 *          - JWKS 서버에 닿지 못해도 캐시된 키로 확인할 수 있는 티켓은 계속 확인한다. 캐시에 없는 kid 는 받기가 실패했으면 `_bUnavailable`, 받았는데도 없으면 `_bRejected` 이다.
 *          - 티켓 문자열은 ID 토큰이거나 `ID 토큰|nonce` 이다. nonce 는 클라이언트가 인증 요청에 실은 값 그대로이며 토큰의 `nonce` 와 같아야 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/IPlatformLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/PlatformLoginProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/JWTUnverified.h"

namespace sw
{
    class HTTPClient;
    class INetSecurityProvider;

    /**
     * @class OidcLoginProvider
     * @brief OIDC ID 토큰 제공자입니다.
     */
    class SW_KIT_SERVER_API OidcLoginProvider final : public IPlatformLoginProvider
    {
    public:
        /** @brief 티켓 `ID 토큰[|nonce[|인가 코드]]` 의 조각입니다. 원본 티켓 글을 가리키므로 그 수명 안에서만 씁니다. */
        struct TicketParts
        {
            string_view _idToken{};
            string_view _nonce{};
            string_view _code{}; ///< 애플만 싣는다(`AppleLoginProvider`)
        };

        /** @brief @p pProvider 와 @p pHTTPClient 는 빌려 씁니다. @p pHTTPClient 의 응답은 이 객체만 회수합니다. */
        OidcLoginProvider( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pProvider, HTTPClient* pHTTPClient );

        /** @brief 티켓을 조각으로 나눕니다. 티켓을 나누는 곳은 여기 하나다. */
        static TicketParts splitTicket( string_view ticket );

        const utf8* getName() const override { return _settings._name.c_str(); }
        /** @brief `_bRequireNonce` 면 티켓의 nonce 칸을 꺼냅니다(서버가 낸 nonce 를 한 번 쓴다). */
        bool   findServerNonce( const SecretBytes& ticketBytes, string& outNonce ) const override;
        uint64 submitVerification( const SecretBytes& ticketBytes, UnixMilliseconds now ) override;
        /** @brief 나눈 ID 토큰 · nonce 로 확인을 겁니다. 인가 코드를 떼어 든 애플 제공자가 부른다. */
        uint64 submitVerificationByParts( string_view idToken, string_view nonce );
        int32  pollVerifications( vector<PlatformLoginVerification>& outListVerification ) override;
        void   update( UnixMilliseconds now ) override;

        const JWKSKeyCache& getKeyCache() const { return _keyCache; }
        int32               getJWKSFetchCount() const { return _jwksFetchCount; }

    private:
        struct PendingTicket
        {
            SecretText _token{}; ///< 외부 티켓이라 확인이 끝나 사라질 때 지운다(`IPlatformLoginProvider` 계약)
            SecretText _nonce{};
            uint64     _verificationID{ 0 };
            uint32     _waitedFetchGeneration{ 0 }; ///< 이 세대의 받기가 끝나면 다시 확인한다. 0이면 기다리지 않는다
        };

        enum class Decision : uint8
        {
            Done = 0,
            NeedKey
        };

        void startJWKSFetch( UnixMilliseconds now );
        /** @brief 토큰 하나를 확인합니다. @p now 는 `exp` · `iat` 와 견주는 유닉스 시각입니다(형식이 단조 시각을 막는다). */
        Decision evaluate( const PendingTicket& pending, UnixMilliseconds now, PlatformLoginVerification& outVerification );

    private:
        PlatformLoginProviderConfig            _settings;
        JWKSKeyCache                           _keyCache;
        vector<PendingTicket>                  _listPending;
        EventBuffer<PlatformLoginVerification> _verificationBuffer;
        INetSecurityProvider*                  _pProvider;
        HTTPClient*                            _pHTTPClient;
        IDAllocator<uint64>                    _verificationIDAllocator;
        uint64                                 _jwksRequestID;
        UnixMilliseconds                       _lastFetchStart;
        uint32                                 _fetchGeneration; ///< 끝난 받기의 횟수이다
        int32                                  _jwksFetchCount;
        uint8                                  _bLastFetchFailed;
    };
} // namespace sw
