#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderManager.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "GameFramework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Apple/AppleReceiptValidator.h"
#include "GameFramework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Google/GoogleReceiptValidator.h"
#include "GameFramework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Steam/SteamReceiptValidator.h"
#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "GameFramework/Runtime/Online/Security/NetSecurity.h"

namespace sw
{
    namespace
    {
        struct ReceiptProviderManagerInternal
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
                if ( expected<void> tls = settings._baseURL.overrideFromConfig( config._baseURL ).and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, "receiptTrustFile" ); } );
                     tls.has_value() == false )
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
                if ( expected<void> tls = settings._baseURL.overrideFromConfig( config._baseURL ).and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, "receiptTrustFile" ); } );
                     tls.has_value() == false )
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
                { return httpClient.registerHostTLS( settings._credentials._tokenURL, trustFile, "receiptTrustFile" ); } )
                                               .and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, "receiptTrustFile" ); } );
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
                if ( expected<void> read = readSandbox( entry, kKindSteam, outConfig ).and_then( [&]
                { return readBuyerRule( entry, ReceiptBuyerBinding::LinkedLogin, outConfig ); } );
                     read.has_value() == false )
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
                if ( expected<void> read = readSandbox( entry, kKindApple, outConfig ).and_then( [&]
                { return readBuyerRule( entry, ReceiptBuyerBinding::AccountToken, outConfig ); } );
                     read.has_value() == false )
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
                if ( expected<void> result = readBuyerRule( entry, ReceiptBuyerBinding::AccountToken, outConfig ); result.has_value() == false )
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
    ReceiptProviderManager::ReceiptProviderManager()
        : _listEntry{}
    {
    }

    ReceiptProviderManager::~ReceiptProviderManager()
    {
        shutdown();
    }

    expected<void> ReceiptProviderManager::readEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
    {
        using Internal = ReceiptProviderManagerInternal;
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

    expected<void> ReceiptProviderManager::initialize( const vector<ReceiptProviderConfig>& listSettings, string_view trustFile, const IClock& clock )
    {
        using Internal = ReceiptProviderManagerInternal;
        shutdown();
        for ( const ReceiptProviderConfig& config : listSettings )
        {
            if ( config._buyerRule._binding == ReceiptBuyerBinding::None )
                SW_LOG_WARNING_ID( "ReceiptProviderManager.ReceiptProviderHasNoBuyerBinding", "Receipt provider '%#' does not bind receipts to buyers - the first account to submit a receipt receives it", config._kind );
            Entry& entry      = _listEntry.emplace_back();
            entry._httpClient = make_unique<OwnedHTTPClient>( clock );
            if ( entry._httpClient->initialize() == false )
            {
                shutdown();
                return unexpected( Error{ ErrorKind::ExternalFailure, "cannot start the HTTP client of the receipt provider", config._kind } );
            }
            Internal::ValidatorResult provider = config._kind == Internal::kKindSteam ? Internal::createSteam( config, trustFile, *entry._httpClient )
                                               : config._kind == Internal::kKindApple ? Internal::createApple( config, trustFile, *entry._httpClient )
                                                                                      : Internal::createGoogle( config, trustFile, *entry._httpClient );
            if ( provider.has_value() == false )
            {
                const Error error = OnlineProviderFile::makeProviderError( provider.error(), config._kind );
                shutdown();
                return unexpected( error );
            }
            entry._provider = std::move( *provider );
        }
        return {};
    }

    void ReceiptProviderManager::shutdown()
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._httpClient != nullptr )
                entry._httpClient->shutdown(); // 날아가던 요청을 끝내고 TLS 컨텍스트를 놓는다
        }
        _listEntry.clear();
    }
} // namespace sw
