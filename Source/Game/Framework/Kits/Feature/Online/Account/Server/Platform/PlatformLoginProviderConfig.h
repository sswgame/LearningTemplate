/**
 * @file PlatformLoginProviderConfig.h
 * @brief 외부 로그인 제공자의 설정입니다. 제공자는 코드가 아니라 데이터로 정의합니다.
 * @details 설정은 이름, 방식(OIDC 또는 액세스 토큰으로 프로필 조회), 발급자와 JWKS 주소 또는 프로필 주소, client id(aud), 주체 필드 경로로 이루어진다.
 *          팩토리가 설정에서 공통 구현(`OIDCLoginProvider`, `ProfileAPILoginProvider`)을 만들고, 서버 설정 JSON 의 목록을 읽는다.
 *          구글, 애플, 카카오는 OIDC ID 토큰을 쓰므로 OIDC 이다. AccessTokenProfile 은 토큰 정보 응답에 앱 id 가 있는 제공자만 받는다(받은 앱을 확인할 수 없으면 토큰 치환이 열린다).
 *          코드가 필요한 예외(애플의 client secret JWT 서명, 탈퇴 때 토큰 철회)만 `Provider/<제품>/` 폴더에 둔다.
 *          실제 제공자 등록(앱 등록, client id)은 쓰는 게임이 생기면 한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/IPlatformLoginProvider.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HTTPClient;
    class INetSecurityProvider;
    class OnlineProviderClients;

    struct OnlineProviderEntry;

    /** @brief 제공자 방식입니다. 설정의 `type` 글은 열거자 이름 그대로다(`EnumNameCache::tryParseEnum`). */
    ENUM()
    enum class PlatformLoginProviderType : uint8
    {
        OIDC = 0, ///< 티켓이 OIDC ID 토큰(JWT, 선택적으로 `|<nonce>`)이며 JWKS 로 서명을 확인한다
        /**
         * @brief 티켓이 액세스 토큰이다. 토큰 정보 API 를 `Authorization: Bearer` 로 호출해 토큰을 받은 앱 id 와 주체 id 를 얻는다.
         * @details 앱 id(`audiencePath` 의 값)가 `clientIds` 중 하나여야 한다. 다른 앱이 받은 토큰을 우리 로그인에 쓰는 치환을 막는다(OAuth 토큰 치환).
         *          응답에 앱 id 가 없는 제공자는 이 방식으로 설정할 수 없다. 예: 카카오 `GET https://kapi.kakao.com/v1/user/access_token_info` → `{"id","expires_in","app_id"}`
         *          (https://developers.kakao.com/docs/latest/en/kakaologin/rest-api#get-token-info, 2026-11-27 확인).
         */
        AccessTokenProfile,
        /**
         * @brief 티켓(16 진 글)과 서버 비밀 키를 확인 API 의 쿼리 인자로 보내 주체 id 를 얻는다(`ProfileAPILoginProvider`).
         * @details 세션 티켓을 웹 API 로 확인하는 제공자(예: 게임 플랫폼의 사용자 인증 티켓)를 데이터로 정의한다 — 주소 · 인자 이름 · 결과 경로가 설정이다.
         */
        TicketQuery,
        /**
         * @brief OIDC ID 토큰(`OIDC` 와 같다)에 인가 코드를 교환해 받은 refresh token 을 연동 비밀로 보관하고 탈퇴 때 철회한다(`AppleLoginProvider`, OnlineKits A4).
         * @details 티켓은 `ID 토큰|nonce|인가 코드`(nonce 가 없으면 `ID 토큰||인가 코드`)다. client secret 은 서명 키(`keySecretEnvironment` 의 PEM)로 서버가 JWT(ES256)로 만든다.
         */
        AppleSignIn,
    };

    /**
     * @brief 제공자 하나의 설정입니다. 계정 키트 서버 조립이 옵션 `_platformProvidersFile` · `_platformTrustFile` 로 그룹(`OnlineProviderGroup<PlatformLoginProviderConfig>`)을 채웁니다.
     * @details `https://` 주소(JWKS, 프로필 API, 애플의 교환 · 철회)의 호스트마다 클라이언트 TLS 컨텍스트를 만들고 서버 체인을 신뢰 파일(CA 번들 PEM)로 검증한다.
     *          `https://` 주소가 있는데 신뢰 파일이 없으면 오류다. 개발용 인증서로 조용히 바꾸면 실제 제공자에 닿지 못한 채 기동이 끝나기 때문이다.
     */
    REFLECT( DevReflect )
    struct SW_KIT_SERVER_API PlatformLoginProviderConfig
    {
        REFLECT_BODY( DevReflect );
        using Provider = IPlatformLoginProvider;

        static constexpr const utf8* kProvidersOption = "_platformProvidersFile";
        static constexpr const utf8* kTrustOption     = "_platformTrustFile";

        vector<string>            _listClientID{};                           ///< OIDC 에서 `aud` 로, AccessTokenProfile 에서 `_audiencePath` 의 값으로 받아들이는 client(앱) id 이다. 플랫폼마다 다를 수 있다
        string                    _name{};                                   ///< `[a-z0-9_]` 형식이며 16자 이하이다. 저장 키에 들어간다
        string                    _issuer{};                                 ///< OIDC 에서 `iss` 와 같아야 한다
        SecureURL                 _jwksURL{};                                ///< OIDC. 네 주소 칸은 설정을 읽을 때 한 번 검사한다(`SecureURL::parseFromConfig`)
        SecureURL                 _profileURL{};                             ///< AccessTokenProfile · TicketQuery. TicketQuery 의 요청 주소는 이 주소의 `parseSameOrigin` 으로만 만든다
        string                    _subjectPath{ "sub" };                     ///< 프로필 응답 JSON 이나 OIDC 토큰 본문에서 주체 id 를 찾는 점 경로이다(예: "response.id")
        string                    _displayNamePath{};                        ///< 표시 이름 힌트의 점 경로이다. 비우면 힌트가 없다
        string                    _audiencePath{};                           ///< AccessTokenProfile(필수) — 응답에서 토큰을 받은 앱 id 의 점 경로(카카오 "app_id")
        string                    _ticketParam{};                            ///< TicketQuery — 티켓을 싣는 쿼리 인자 이름
        string                    _keyParam{};                               ///< TicketQuery — 서버 비밀 키를 싣는 쿼리 인자 이름
        string                    _keySecretEnvironment{};                   ///< TicketQuery — 서버 비밀 키를 담은 환경 변수 이름(키는 설정 파일에 쓰지 않는다)
        string                    _identityParam{};                          ///< TicketQuery — 티켓을 받을 서비스의 이름을 싣는 쿼리 인자 이름(스팀 AuthenticateUserTicket 의 `identity`, 필수)
        string                    _identity{};                               ///< TicketQuery 의 서비스 이름. 클라이언트가 티켓을 만들 때 같은 글을 넘긴다(스팀 `GetAuthTicketForWebApi( pchIdentity )` — 다르면 확인이 실패한다)
        string                    _resultPath{};                             ///< TicketQuery — 확인 결과 글의 점 경로(예: "response.params.result")
        string                    _resultValue{};                            ///< TicketQuery — 성공일 때 그 경로의 글(예: "OK")
        string                    _teamID{};                                 ///< AppleSignIn — 개발자 팀 id(client secret 의 `iss`)
        string                    _signingKeyID{};                           ///< AppleSignIn — 서명 키 id(client secret 헤더의 `kid`). 서명 키 PEM 은 `_keySecretEnvironment` 의 환경 변수에서 읽는다
        SecureURL                 _tokenURL{};                               ///< AppleSignIn — 인가 코드 교환 주소. 비우면 제공자의 공식 주소이고 가짜 서버(테스트)를 가리킬 때만 쓴다
        SecureURL                 _revokeURL{};                              ///< AppleSignIn — 토큰 철회 주소. 비우면 제공자의 공식 주소
        Duration                  _clockSkew{ Duration::fromSeconds( 60 ) }; ///< exp 와 iat 의 허용 오차이다
        Duration                  _jwksRefreshInterval{ Duration::fromHours( 1 ) };
        Duration                  _minRefetchInterval{ Duration::fromSeconds( 30 ) }; ///< 모르는 kid 때문에 JWKS 를 다시 받는 최소 간격이다. 키 회전에 대응하면서 요청이 몰리는 것을 막는다
        Duration                  _requestTimeout{ HTTPConstant::kDefaultTimeout };
        PlatformLoginProviderType _type{ PlatformLoginProviderType::OIDC };
        uint8                     _bRequireNonce{ SW_FALSE }; ///< OIDC 에서 티켓에 `|<nonce>` 가 있고 토큰의 `nonce` 와 같아야 한다

        /**
         * @brief 제공자 파일(`OnlineProviderFile::read`)의 항목 하나 `{"name","type":"OIDC|AccessTokenProfile|TicketQuery|AppleSignIn","issuer","jwksUrl","clientIds":[…],"requireNonce","profileUrl",
         *        "subjectPath","displayNamePath","audiencePath","ticketParam","keyParam","keySecretEnvironment","identityParam","identity","resultPath","resultValue","teamId","signingKeyId","tokenUrl","revokeUrl"}` 를 읽습니다.
         * @details 받는 키는 방식마다 다르다(방식별 반사 구조체, PlatformLoginProviderConfig.cpp). 모르는 키(다른 방식의 키 포함), 빠진 필수 키, 규칙에 맞지 않는 이름,
         *          `https://` 가 아닌 주소(개발 빌드는 루프백 평문도 받는다)는 오류로 처리한다. 철자가 틀린 설정이 조용히 기본값이 되지 않게 하려는 것이다.
         */
        [[nodiscard]] static expected<void> readEntry( const OnlineProviderEntry& entry, PlatformLoginProviderConfig& outSettings );
        /**
         * @brief HTTP 클라이언트를 시작해 TLS 를 등록하고 제공자를 만듭니다. 제공자는 응답을 자기만 회수하므로 클라이언트를 따로 받고, 애플 로그인은 JWKS 용과 교환 · 철회 용 둘을 받습니다.
         * @return 설정이 틀리면 빈 포인터이고 그룹이 오류로 바꿉니다.
         */
        [[nodiscard]] static expected<unique_ptr<IPlatformLoginProvider>> createProvider( const PlatformLoginProviderConfig& settings, string_view trustFile, OnlineProviderClients& clients );

        [[nodiscard]] string_view getProviderName() const { return _name; }

    private:
        // 설정에서 제공자를 만들고 설정 목록을 읽는 팩토리입니다.
        /** @brief 설정으로 공통 구현을 만듭니다. @p pHTTPClient 는 빌려 쓰며 이 제공자만 응답을 회수합니다. 응답을 다른 쪽과 나누지 않습니다. 설정이 틀리면 nullptr 을 반환합니다. */
        FUNCTION( TestCallable )
        static unique_ptr<IPlatformLoginProvider> create( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pProvider, HTTPClient* pHTTPClient );
        /** @brief 설정을 쓸 수 있으면 true 입니다. 이름 규칙과 방식별 필수 항목을 검사합니다. */
        FUNCTION( TestCallable )
        static bool isValidSettings( const PlatformLoginProviderConfig& settings );
    };
} // namespace sw
