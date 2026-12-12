#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/PlatformLoginProviderConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/HTTPMessageParser.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/OidcLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/ProfileAPILoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/Provider/Apple/AppleLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

// 제공자 파일의 항목은 방식(`kind`)마다 반사 구조체 하나로 읽는다(`JSONFields`). 받는 키는 그 구조체의 칸과 `kind` 뿐이라 다른 방식의 키도 철자 오류와 같이 거절된다.
// 주체 경로의 기본값은 방식마다 다르다(OIDC 토큰은 `sub`, 프로필 응답은 `id`). 빈 글 · 이름 규칙 · 주소 규칙은 읽은 뒤 `isValidSettings` · `parseURL` 이 본다.
namespace sw
{
    /** @brief `Oidc` 항목입니다. */
    REFLECT()
    struct OidcLoginEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        string _issuer{};
        PROPERTY( Required, Name = "jwksUrl" )
        string _jwksURL{};
        PROPERTY( Required, Name = "clientIds" )
        vector<string> _listClientID{};
        PROPERTY()
        bool _bRequireNonce{ false };
        PROPERTY( DefaultName ) // OIDC 표준 주체 클레임
        string _subjectPath{ "sub" };
        PROPERTY()
        string _displayNamePath{};
    };

    /** @brief `AppleSignIn` 항목입니다. OIDC 칸에 client secret 서명 키와 교환 · 철회 주소가 붙는다. */
    REFLECT()
    struct AppleSignInLoginEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        string _issuer{};
        PROPERTY( Required, Name = "jwksUrl" )
        string _jwksURL{};
        PROPERTY( Required, Name = "clientIds" )
        vector<string> _listClientID{};
        PROPERTY()
        bool _bRequireNonce{ false };
        PROPERTY( DefaultName ) // OIDC 표준 주체 클레임
        string _subjectPath{ "sub" };
        PROPERTY()
        string _displayNamePath{};
        PROPERTY( Required, Name = "teamId" )
        string _teamID{};
        PROPERTY( Required, Name = "signingKeyId" )
        string _signingKeyID{};
        PROPERTY( Required )
        string _keySecretEnvironment{};
        PROPERTY( Name = "tokenUrl" )
        string _tokenURL{};
        PROPERTY( Name = "revokeUrl" )
        string _revokeURL{};
    };

    /** @brief `AccessTokenProfile` 항목입니다. 토큰을 받은 앱을 대조할 경로와 앱 id 가 필수다. */
    REFLECT()
    struct AccessTokenProfileLoginEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required, Name = "profileUrl" )
        string _profileURL{};
        PROPERTY( Required )
        string _audiencePath{};
        PROPERTY( Required, Name = "clientIds" )
        vector<string> _listClientID{};
        PROPERTY( DefaultName ) // 프로필 응답의 흔한 사용자 id 칸
        string _subjectPath{ "id" };
        PROPERTY()
        string _displayNamePath{};
    };

    /** @brief `TicketQuery` 항목입니다. */
    REFLECT()
    struct TicketQueryLoginEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required, Name = "profileUrl" )
        string _profileURL{};
        PROPERTY( Required )
        string _ticketParam{};
        PROPERTY( Required )
        string _keyParam{};
        PROPERTY( Required )
        string _keySecretEnvironment{};
        PROPERTY( Required )
        string _identityParam{};
        PROPERTY( Required )
        string _identity{};
        PROPERTY( Required )
        string _resultPath{};
        PROPERTY( Required )
        string _resultValue{};
        PROPERTY( DefaultName ) // 프로필 응답의 흔한 사용자 id 칸
        string _subjectPath{ "id" };
        PROPERTY()
        string _displayNamePath{};
    };

    namespace
    {
        struct PlatformLoginProviderSettingsInternal
        {

            /**
             * @brief 프로필 API 가 토큰을 받은 앱을 알려 주는지 공식 문서로 확인하지 못한 호스트입니다. 이 호스트의 액세스 토큰 로그인은 세우지 않는다.
             * @details 네이버(`openapi.naver.com/v1/nid/me`)는 응답의 앱 id 칸을 확인하지 못했다(2026-11-27, developers.naver.com 에 닿지 못함). 앱을 모르면 다른 앱이 받은
             *          피해자의 토큰으로 로그인할 수 있다(토큰 치환). 문서로 칸을 확인하면 여기서 빼고 `audiencePath` 를 적는다. 카카오는 `access_token_info` 의 `app_id` 로 확인했다.
             */
            static constexpr const utf8* kArrUnverifiedAudienceHost[] = { "openapi.naver.com" };

            [[nodiscard]] static bool hasUnverifiedAudience( const PlatformLoginProviderConfig& settings )
            {
                return settings._kind == PlatformLoginProviderKind::AccessTokenProfile && settings._profileURL.empty() == false &&
                       VectorUtil::contains( kArrUnverifiedAudienceHost, StringUtil::toLower( settings._profileURL.getAddress()._host ) );
            }

            /** @brief 읽은 주소 글 @p url(칸 @p key)을 나눕니다. 빈 글은 빈 주소이고, 규칙 밖 글이면 제공자 이름을 붙인 오류입니다. */
            [[nodiscard]] static expected<void> parseURL( const string& url, const utf8* key, const string& providerName, SecureURL& outURL )
            {
                outURL = SecureURL{};
                if ( url.empty() )
                    return {};
                expected<SecureURL> parsed = SecureURL::parseFromConfig( url );
                if ( parsed.has_value() == false )
                {
                    Error error{ ErrorKind::InvalidArgument, "the login provider URL must be https", providerName };
                    error.appendDetail( " " ).appendDetail( key );
                    return unexpected( error );
                }
                outURL = std::move( *parsed );
                return {};
            }

            [[nodiscard]] static expected<void> apply( const OidcLoginEntry& entry, PlatformLoginProviderConfig& outSettings )
            {
                outSettings._issuer        = entry._issuer;
                outSettings._listClientID  = entry._listClientID;
                outSettings._bRequireNonce = entry._bRequireNonce ? SW_TRUE : SW_FALSE;
                return parseURL( entry._jwksURL, "jwksUrl", entry._name, outSettings._jwksURL );
            }

            [[nodiscard]] static expected<void> apply( const AppleSignInLoginEntry& entry, PlatformLoginProviderConfig& outSettings )
            {
                outSettings._issuer               = entry._issuer;
                outSettings._listClientID         = entry._listClientID;
                outSettings._bRequireNonce        = entry._bRequireNonce ? SW_TRUE : SW_FALSE;
                outSettings._teamID               = entry._teamID;
                outSettings._signingKeyID         = entry._signingKeyID;
                outSettings._keySecretEnvironment = entry._keySecretEnvironment;
                return parseURL( entry._jwksURL, "jwksUrl", entry._name, outSettings._jwksURL )
                    .and_then( [&]
                { return parseURL( entry._tokenURL, "tokenUrl", entry._name, outSettings._tokenURL ); } )
                    .and_then( [&]
                { return parseURL( entry._revokeURL, "revokeUrl", entry._name, outSettings._revokeURL ); } );
            }

            [[nodiscard]] static expected<void> apply( const AccessTokenProfileLoginEntry& entry, PlatformLoginProviderConfig& outSettings )
            {
                outSettings._audiencePath = entry._audiencePath;
                outSettings._listClientID = entry._listClientID;
                return parseURL( entry._profileURL, "profileUrl", entry._name, outSettings._profileURL );
            }

            [[nodiscard]] static expected<void> apply( const TicketQueryLoginEntry& entry, PlatformLoginProviderConfig& outSettings )
            {
                outSettings._ticketParam          = entry._ticketParam;
                outSettings._keyParam             = entry._keyParam;
                outSettings._keySecretEnvironment = entry._keySecretEnvironment;
                outSettings._identityParam        = entry._identityParam;
                outSettings._identity             = entry._identity;
                outSettings._resultPath           = entry._resultPath;
                outSettings._resultValue          = entry._resultValue;
                return parseURL( entry._profileURL, "profileUrl", entry._name, outSettings._profileURL );
            }

            /** @brief 항목을 방식의 구조체 @p TEntry 로 읽어 @p outSettings 에 담습니다. 모르는 키 · 빠진 필수 키 · 읽지 못한 값은 로그에 키 이름이 남고 오류입니다. */
            template <typename TEntry>
            [[nodiscard]] static expected<void> readAs( const JSONValue& entry, const string& providerName, PlatformLoginProviderConfig& outSettings )
            {
                StringBuilder<constant::buffer::kMax128> sourceBuilder;
                sourceBuilder.appendFormat( "login provider '%#'", providerName );
                const auto [read, bValid] = JSONFields::readProperties<TEntry>( entry, sourceBuilder.view(), { "kind" } );
                if ( bValid == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the login provider has an unknown, unreadable or missing setting", providerName } );
                outSettings._name            = read._name;
                outSettings._subjectPath     = read._subjectPath;
                outSettings._displayNamePath = read._displayNamePath;
                return apply( read, outSettings );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    unique_ptr<IPlatformLoginProvider> PlatformLoginProviderConfig::create( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pProvider,
                                                                            HTTPClient* pHTTPClient )
    {
        if ( isValidSettings( settings ) == false || pHTTPClient == nullptr )
            return nullptr;
        if ( settings._kind == PlatformLoginProviderKind::Oidc )
        {
            if ( pProvider == nullptr )
                return nullptr;
            return make_unique<OidcLoginProvider>( settings, pProvider, pHTTPClient );
        }
        if ( settings._kind == PlatformLoginProviderKind::AppleSignIn )
            return nullptr;                                              // HTTP 클라이언트가 둘 필요해 `createProvider` 가 `AppleLoginProvider::create` 로 만든다
        return ProfileAPILoginProvider::create( settings, pHTTPClient ); // `TicketQuery` 는 비밀 키를 읽지 못하면 nullptr(그 함수가 알린다)
    }

    expected<unique_ptr<IPlatformLoginProvider>> PlatformLoginProviderConfig::createProvider( const PlatformLoginProviderConfig& settings, string_view trustFile, OnlineProviderClients& clients )
    {
        const expected<OwnedHTTPClient*> started = clients.startHTTPClient( HTTPProtocolMode::Negotiated );
        if ( started.has_value() == false )
            return unexpected( started.error() );
        OwnedHTTPClient& oidcClient = **started;
        // 주소는 설정을 읽을 때 검사했다(`readEntry`). 빈 주소는 그 방식이 쓰지 않는 칸이라 등록이 건너뛴다.
        const expected<void> tls = oidcClient.registerHostTLS( settings._jwksURL, trustFile, kTrustOption ).and_then( [&]
        { return oidcClient.registerHostTLS( settings._profileURL, trustFile, kTrustOption ); } );
        if ( tls.has_value() == false )
            return unexpected( tls.error() );
        INetSecurityProvider* const pSecurity = &game::getSubsystem<INetSecurityProvider>();
        if ( settings._kind != PlatformLoginProviderKind::AppleSignIn )
            return create( settings, pSecurity, &oidcClient.get() ); // 설정이 틀려 nullptr 이면 그룹이 오류로 바꾼다

        // 교환 · 철회는 JWKS 와 다른 클라이언트로 한다(클라이언트의 응답은 소유한 쪽이 모두 회수한다).
        const expected<OwnedHTTPClient*> exchangeStarted = clients.startHTTPClient( HTTPProtocolMode::Negotiated );
        if ( exchangeStarted.has_value() == false )
            return unexpected( exchangeStarted.error() );
        OwnedHTTPClient&     exchangeClient        = **exchangeStarted;
        const expected<void> registerHostTLSResult = exchangeClient.registerHostTLS( AppleLoginProvider::resolveTokenURL( settings ), trustFile, kTrustOption ).and_then( [&]
        { return exchangeClient.registerHostTLS( AppleLoginProvider::resolveRevokeURL( settings ), trustFile, kTrustOption ); } );
        if ( registerHostTLSResult.has_value() == false )
            return unexpected( registerHostTLSResult.error() );
        return AppleLoginProvider::create( settings, pSecurity, &oidcClient.get(), &exchangeClient.get() );
    }

    expected<void> PlatformLoginProviderConfig::readEntry( const JSONValue& entry, PlatformLoginProviderConfig& outSettings )
    {
        using Internal                                     = PlatformLoginProviderSettingsInternal;
        const string                              name     = OnlineProviderFile::readText( entry, "name" ); // 아래 오류 글의 대상이다. 값은 방식의 구조체가 읽는다
        const string                              kindText = OnlineProviderFile::readText( entry, "kind" );
        const optional<PlatformLoginProviderKind> kind     = tryParseEnum<PlatformLoginProviderKind>( kindText );
        if ( kind.has_value() == false )
        {
            Error error{ ErrorKind::InvalidArgument, "the login provider has an unknown kind (Oidc, AccessTokenProfile, TicketQuery, AppleSignIn)", name };
            error.appendDetail( " " ).appendDetail( kindText );
            return unexpected( error );
        }
        outSettings._kind = *kind;
        expected<void> read{};
        switch ( *kind )
        {
            case PlatformLoginProviderKind::Oidc:
                read = Internal::readAs<OidcLoginEntry>( entry, name, outSettings );
                break;
            case PlatformLoginProviderKind::AccessTokenProfile:
                read = Internal::readAs<AccessTokenProfileLoginEntry>( entry, name, outSettings );
                break;
            case PlatformLoginProviderKind::TicketQuery:
                read = Internal::readAs<TicketQueryLoginEntry>( entry, name, outSettings );
                break;
            case PlatformLoginProviderKind::AppleSignIn:
                read = Internal::readAs<AppleSignInLoginEntry>( entry, name, outSettings );
                break;
        }
        if ( read.has_value() == false )
            return read;
        if ( Internal::hasUnverifiedAudience( outSettings ) )
            return unexpected( Error{ ErrorKind::InvalidArgument, "this access token provider cannot tell which app a token was issued to - use its OpenID Connect login (kind oidc) instead", outSettings._name } );
        if ( isValidSettings( outSettings ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the login provider is missing a required setting or has an invalid name", outSettings._name } );
        return {};
    }

    bool PlatformLoginProviderConfig::isValidSettings( const PlatformLoginProviderConfig& settings )
    {
        if ( AccountUtil::isValidLowerToken( settings._name, LoginConstant::kMaxProviderNameSize ) == false || settings._subjectPath.empty() )
            return false;
        if ( settings._kind == PlatformLoginProviderKind::Oidc )
            return settings._issuer.empty() == false && settings._jwksURL.empty() == false && settings._listClientID.empty() == false;
        if ( settings._kind == PlatformLoginProviderKind::AppleSignIn )
        {
            const bool bOidcOk = settings._issuer.empty() == false && settings._jwksURL.empty() == false && settings._listClientID.empty() == false;
            const bool bKeyOk  = settings._teamID.empty() == false && settings._signingKeyID.empty() == false && settings._keySecretEnvironment.empty() == false;
            return bOidcOk && bKeyOk;
        }
        if ( settings._kind == PlatformLoginProviderKind::TicketQuery )
        {
            const bool bHasQuery  = settings._profileURL.empty() == false && settings._ticketParam.empty() == false;
            const bool bHasKey    = settings._keyParam.empty() == false && settings._keySecretEnvironment.empty() == false;
            const bool bHasResult = settings._resultPath.empty() == false && settings._resultValue.empty() == false;
            // 스팀 웹 API 티켓(`GetAuthTicketForWebApi`)은 받을 서비스 이름(identity)으로 묶인다 — 이름 없이 물으면 그 티켓은 확인되지 않는다(partner.steamgames.com ISteamUserAuth 문서).
            const bool bHasIdentity = ProfileAPILoginProvider::isQuerySafe( settings._identityParam ) && ProfileAPILoginProvider::isQuerySafe( settings._identity );
            return bHasQuery && bHasKey && bHasResult && bHasIdentity;
        }
        // AccessTokenProfile — 토큰을 받은 앱을 확인할 경로와 받아들일 앱 id 가 없거나, 앱 id 칸을 문서로 확인하지 못한 호스트면 제공자를 세우지 않는다(폴백 없음).
        return settings._profileURL.empty() == false && settings._audiencePath.empty() == false && settings._listClientID.empty() == false &&
               PlatformLoginProviderSettingsInternal::hasUnverifiedAudience( settings ) == false;
    }
} // namespace sw

#include "PlatformLoginProviderConfig.cpp.gen.inl"
