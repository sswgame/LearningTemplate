#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Apple/AppleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Google/GoogleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Steam/SteamReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

namespace sw
{
    namespace
    {
        struct ReceiptProviderConfigInternal
        {
            static constexpr const utf8* kKindSteam  = "steam";
            static constexpr const utf8* kKindGoogle = "google";
            static constexpr const utf8* kKindApple  = "apple";

            static constexpr const utf8* kKnownKeys[] = { "kind", "appId", "keySecretEnvironment", "packageName", "serviceAccountEnvironment",
                                                          "baseUrl", "tokenUrl", "sandbox", "reportPollSeconds", "voidedPollSeconds", "issuerId",
                                                          "keyId", "bundleId", "signingKeySecretEnvironment", "rootCertificateFile", "historyPollSeconds", "buyerBinding",
                                                          "buyerLoginProvider" };

            static constexpr int64 kMinPollSeconds     = 60;
            static constexpr int64 kDefaultPollSeconds = constant::time::kSecondsPerHour;

            static constexpr const utf8* kBuyerNone         = "none";
            static constexpr const utf8* kBuyerLinkedLogin  = "linkedLogin";
            static constexpr const utf8* kBuyerAccountToken = "accountToken";

            using ValidatorResult = expected<unique_ptr<IReceiptValidator>>;

            [[nodiscard]] static ValidatorResult createSteam( const ReceiptProviderConfig& config, string_view trustFile, OwnedHTTPClient& httpClient )
            {
                SecretText key;
                if ( ServerSecret::read( config._keySecretEnvironment, key ) == false || key.empty() )
                    return unexpected( Error{ ErrorKind::NotFound, "the steam publisher key environment variable is not set", config._keySecretEnvironment } );
                if ( key.reveal().find_first_of( "&=?# %+/" ) != string_view::npos )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the steam publisher key has characters that cannot go into a query" } );
                SteamReceiptSettings settings;
                settings._key                = key; // 검증기가 요청마다 쓰는 사본 하나만 남긴다(지우는 형식)
                settings._appID              = config._appID;
                settings._buyerRule          = config._buyerRule;
                settings._bSandbox           = config._bSandbox;
                settings._reportPollInterval = config._pollInterval;
                expected<void> tls           = settings._baseURL.overrideFromConfig( config._baseURL ).and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, ReceiptProviderConfig::kTrustOption ); } );
                if ( tls.has_value() == false )
                    return unexpected( tls.error() );
                return ValidatorResult( make_unique<SteamReceiptValidator>( std::move( settings ), &httpClient.get() ) );
            }

            [[nodiscard]] static ValidatorResult createApple( const ReceiptProviderConfig& config, string_view trustFile, OwnedHTTPClient& httpClient )
            {
                SecretText privateKeyPem;
                const bool bNamed      = config._signingKeySecretEnvironment.empty() == false;
                const bool bSecretRead = bNamed && ServerSecret::read( config._signingKeySecretEnvironment, privateKeyPem ) && privateKeyPem.empty() == false;
                if ( bSecretRead == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the apple signing key environment variable is not set", config._signingKeySecretEnvironment } );
                AppleReceiptSettings settings;
                settings._privateKeyPem               = privateKeyPem;
                const expected<AbsolutePath> rootPath = NetSecurity::resolveProjectPath( config._rootCertificateFile );
                if ( rootPath.has_value() == false )
                    return unexpected( rootPath.error() );
                if ( FileUtil::readTextFile( *rootPath, settings._trustedRootsPem ).has_value() == false || settings._trustedRootsPem.empty() )
                    return unexpected( Error{ ErrorKind::NotFound, "cannot read the apple root certificate file", rootPath->str() } );
                settings._issuerID            = config._issuerID;
                settings._keyID               = config._keyID;
                settings._bundleID            = config._bundleID;
                settings._buyerRule           = config._buyerRule;
                settings._baseURL             = SecureURL::parse( config._bSandbox == SW_TRUE ? AppleReceiptSettings::kSandboxBaseURL : AppleReceiptSettings::kProductionBaseURL ).value();
                settings._bSandboxServer      = config._bSandbox;
                settings._historyPollInterval = config._pollInterval;
                expected<void> tls            = settings._baseURL.overrideFromConfig( config._baseURL ).and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, ReceiptProviderConfig::kTrustOption ); } );
                if ( tls.has_value() == false )
                    return unexpected( tls.error() );
                return ValidatorResult( make_unique<AppleReceiptValidator>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &httpClient.get() ) );
            }

            [[nodiscard]] static ValidatorResult createGoogle( const ReceiptProviderConfig& config, string_view trustFile, OwnedHTTPClient& httpClient )
            {
                SecretText serviceAccountJSON; // 키가 든 글 — 사라질 때 지워진다
                if ( ServerSecret::read( config._serviceAccountEnvironment, serviceAccountJSON ) == false || serviceAccountJSON.empty() )
                    return unexpected( Error{ ErrorKind::NotFound, "the google service account environment variable is not set", config._serviceAccountEnvironment } );
                GoogleReceiptSettings settings;
                const expected<void>  read = ServiceAccountCredentials::read( serviceAccountJSON.reveal(), settings._credentials );
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                settings._packageName        = config._packageName;
                settings._buyerRule          = config._buyerRule;
                settings._voidedPollInterval = config._pollInterval;
                const expected<void> tls     = settings._credentials._tokenURL.overrideFromConfig( config._tokenURL )
                                               .and_then( [&]
                { return settings._baseURL.overrideFromConfig( config._baseURL ); } )
                                               .and_then( [&]
                { return httpClient.registerHostTLS( settings._credentials._tokenURL, trustFile, ReceiptProviderConfig::kTrustOption ); } )
                                               .and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, ReceiptProviderConfig::kTrustOption ); } );
                if ( tls.has_value() == false )
                    return unexpected( tls.error() );
                return ValidatorResult( make_unique<GoogleReceiptValidator>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &httpClient.get() ) );
            }

            /** @brief 항목의 `sandbox`(참 · 거짓, 없으면 거짓)를 읽습니다. 참 · 거짓이 아니면 대상이 제공자 종류인 오류입니다. */
            [[nodiscard]] static expected<void> readSandbox( const JSONValue& entry, const utf8* pKind, ReceiptProviderConfig& outConfig )
            {
                bool bSandbox = false;
                if ( entry.readMember( "sandbox", Requirement::Optional, bSandbox ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the receipt provider has a sandbox that is not true or false", pKind } );
                outConfig._bSandbox = bSandbox ? SW_TRUE : SW_FALSE;
                return {};
            }

            /**
             * @brief 항목의 구매자 규칙을 읽습니다. 필수 키입니다 — 묶지 않는 것도 `none` 으로 적어야 한다. 그 스토어가 줄 수 없는 묶기(@p allowedBinding 밖)나 모르는 값은 오류입니다.
             * @details 대응 데이터가 없는 경우를 조용히 넘기지 않으려는 것이다 — 키를 빠뜨린 설정이 "먼저 낸 계정이 받는다" 로 뜨면 그 결함을 다시 만든다.
             */
            [[nodiscard]] static expected<void> readBuyerRule( const JSONValue& entry, ReceiptBuyerBinding allowedBinding, ReceiptProviderConfig& outConfig )
            {
                const string binding                = OnlineProviderFile::readText( entry, "buyerBinding" );
                outConfig._buyerRule._loginProvider = OnlineProviderFile::readText( entry, "buyerLoginProvider" );
                const bool bLinked                  = binding == kBuyerLinkedLogin && allowedBinding == ReceiptBuyerBinding::LinkedLogin;
                const bool bToken                   = binding == kBuyerAccountToken && allowedBinding == ReceiptBuyerBinding::AccountToken;
                if ( bLinked == false && bToken == false && binding != kBuyerNone )
                {
                    StringBuilder<constant::buffer::kMax128> detailBuilder;
                    detailBuilder.appendFormat( "%# needs '%#' or '%#'", outConfig._kind, allowedBinding == ReceiptBuyerBinding::LinkedLogin ? kBuyerLinkedLogin : kBuyerAccountToken, kBuyerNone );
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the receipt provider has a buyerBinding its store cannot give", detailBuilder.view() } );
                }
                if ( bLinked != ( outConfig._buyerRule._loginProvider.empty() == false ) )
                {
                    Error error{ ErrorKind::InvalidArgument, "the receipt provider needs buyerLoginProvider exactly when buyerBinding is linkedLogin", outConfig._kind };
                    return unexpected( error );
                }
                outConfig._buyerRule._binding = bLinked ? ReceiptBuyerBinding::LinkedLogin : ( bToken ? ReceiptBuyerBinding::AccountToken : ReceiptBuyerBinding::None );
                return {};
            }

            /** @brief 스팀 항목의 설정을 읽고 검사합니다. 틀리면 오류를 남기고 false 입니다. */
            [[nodiscard]] static expected<void> readSteamEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                outConfig._appID                = OnlineProviderFile::readText( entry, "appId" );
                outConfig._keySecretEnvironment = OnlineProviderFile::readText( entry, "keySecretEnvironment" );
                expected<void> read             = readSandbox( entry, kKindSteam, outConfig ).and_then( [&]
                { return readBuyerRule( entry, ReceiptBuyerBinding::LinkedLogin, outConfig ); } );
                if ( read.has_value() == false )
                    return read;
                if ( SteamReceiptValidator::isOrderID( outConfig._appID ) == false || outConfig._keySecretEnvironment.empty() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "receipt provider 'steam' needs a numeric appId and keySecretEnvironment" } );
                return {};
            }

            /** @brief 애플 항목의 설정을 읽고 검사합니다. 틀리면 오류를 남기고 false 입니다. */
            [[nodiscard]] static expected<void> readAppleEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                outConfig._issuerID                    = OnlineProviderFile::readText( entry, "issuerId" );
                outConfig._keyID                       = OnlineProviderFile::readText( entry, "keyId" );
                outConfig._bundleID                    = OnlineProviderFile::readText( entry, "bundleId" );
                outConfig._signingKeySecretEnvironment = OnlineProviderFile::readText( entry, "signingKeySecretEnvironment" );
                outConfig._rootCertificateFile         = OnlineProviderFile::readText( entry, "rootCertificateFile" );
                expected<void> read                    = readSandbox( entry, kKindApple, outConfig ).and_then( [&]
                { return readBuyerRule( entry, ReceiptBuyerBinding::AccountToken, outConfig ); } );
                if ( read.has_value() == false )
                    return read;
                const bool bIdentityGiven = outConfig._issuerID.empty() == false && outConfig._keyID.empty() == false && outConfig._bundleID.empty() == false;
                const bool bFilesGiven    = outConfig._signingKeySecretEnvironment.empty() == false && outConfig._rootCertificateFile.empty() == false;
                if ( bIdentityGiven == false || bFilesGiven == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "receipt provider 'apple' needs issuerId, keyId, bundleId, signingKeySecretEnvironment and rootCertificateFile" } );
                return {};
            }

            /** @brief 구글 항목의 설정을 읽고 검사합니다. 틀리면 오류를 남기고 false 입니다. */
            [[nodiscard]] static expected<void> readGoogleEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                outConfig._packageName               = OnlineProviderFile::readText( entry, "packageName" );
                outConfig._serviceAccountEnvironment = OnlineProviderFile::readText( entry, "serviceAccountEnvironment" );
                outConfig._tokenURL                  = OnlineProviderFile::readText( entry, "tokenUrl" );
                expected<void> result                = readBuyerRule( entry, ReceiptBuyerBinding::AccountToken, outConfig );
                if ( result.has_value() == false )
                    return result;
                if ( outConfig._packageName.empty() || outConfig._serviceAccountEnvironment.empty() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "receipt provider 'google' needs packageName and serviceAccountEnvironment" } );
                return {};
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> ReceiptProviderConfig::readEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
    {
        using Internal = ReceiptProviderConfigInternal;
        for ( const string& key : entry.getMemberNames() )
        {
            if ( VectorUtil::contains( Internal::kKnownKeys, key ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "unknown receipt provider setting", key } );
        }
        outConfig._kind       = OnlineProviderFile::readText( entry, "kind" );
        outConfig._baseURL    = OnlineProviderFile::readText( entry, "baseUrl" );
        const bool bSteam     = outConfig._kind == Internal::kKindSteam;
        const bool bGoogle    = outConfig._kind == Internal::kKindGoogle;
        const bool bApple     = outConfig._kind == Internal::kKindApple;
        const bool bKnownKind = bSteam || bGoogle || bApple;
        if ( bKnownKind == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the receipt provider kind is unknown (steam, google, apple)", outConfig._kind } );
        const utf8* pPollKey     = bSteam ? "reportPollSeconds" : ( bGoogle ? "voidedPollSeconds" : "historyPollSeconds" );
        Duration    pollInterval = Duration::fromSeconds( Internal::kDefaultPollSeconds );
        if ( entry.readMember( pPollKey, Requirement::Optional, pollInterval ) == false || pollInterval < Duration::fromSeconds( Internal::kMinPollSeconds ) )
        {
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "%# needs %# of at least %#", outConfig._kind, pPollKey, Internal::kMinPollSeconds );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the receipt provider poll interval is too short or not a number", detailBuilder.view() } );
        }
        outConfig._pollInterval = pollInterval;
        if ( bSteam )
            return Internal::readSteamEntry( entry, outConfig );
        if ( bApple )
            return Internal::readAppleEntry( entry, outConfig );
        return Internal::readGoogleEntry( entry, outConfig );
    }

    expected<unique_ptr<IReceiptValidator>> ReceiptProviderConfig::createProvider( const ReceiptProviderConfig& config, string_view trustFile, OnlineProviderClients& clients )
    {
        using Internal = ReceiptProviderConfigInternal;
        if ( config._buyerRule._binding == ReceiptBuyerBinding::None )
            SW_LOG_WARNING_ID( "ReceiptProviderConfig.ReceiptProviderHasNoBuyerBinding", "Receipt provider '%#' does not bind receipts to buyers - the first account to submit a receipt receives it", config._kind );
        return clients.startHTTPClient().and_then( [&]( OwnedHTTPClient* pClient )
        {
            if ( config._kind == Internal::kKindSteam )
                return Internal::createSteam( config, trustFile, *pClient );
            if ( config._kind == Internal::kKindApple )
                return Internal::createApple( config, trustFile, *pClient );
            return Internal::createGoogle( config, trustFile, *pClient );
        } );
    }
} // namespace sw
