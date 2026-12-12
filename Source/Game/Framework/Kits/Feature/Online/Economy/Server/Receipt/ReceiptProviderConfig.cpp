#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderConfig.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Apple/AppleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Google/GoogleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Steam/SteamReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 제공자 파일의 항목은 종류마다 반사 구조체 하나로 읽는다(`JSONFields`). 받는 키는 그 구조체의 칸과 `kind` 뿐이라 다른 스토어의 키도 철자 오류와 같이 거절된다.
// 환불 조회 주기는 1 분 이상이고 적지 않으면 1 시간이다. 구매자 규칙(`buyerBinding`)은 스토어마다 받는 값이 달라 읽은 뒤 `readBuyerRule` 이 본다.
namespace sw
{
    /** @brief `steam` 항목입니다. */
    REFLECT()
    struct SteamReceiptEntry
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "appId" )
        string _appID{};
        PROPERTY( Required )
        string _keySecretEnvironment{};
        PROPERTY()
        bool _bSandbox{ false };
        PROPERTY( Min = 60, Units = s )
        Duration _reportPollSeconds{ Duration::fromSeconds( constant::time::kSecondsPerHour ) };
        PROPERTY( Required )
        string _buyerBinding{};
        PROPERTY()
        string _buyerLoginProvider{};
        PROPERTY( Name = "baseUrl" )
        string _baseURL{};
    };

    /** @brief `google` 항목입니다. */
    REFLECT()
    struct GoogleReceiptEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _packageName{};
        PROPERTY( Required )
        string _serviceAccountEnvironment{};
        PROPERTY( Name = "tokenUrl" )
        string _tokenURL{};
        PROPERTY( Min = 60, Units = s )
        Duration _voidedPollSeconds{ Duration::fromSeconds( constant::time::kSecondsPerHour ) };
        PROPERTY( Required )
        string _buyerBinding{};
        PROPERTY()
        string _buyerLoginProvider{};
        PROPERTY( Name = "baseUrl" )
        string _baseURL{};
    };

    /** @brief `apple` 항목입니다. */
    REFLECT()
    struct AppleReceiptEntry
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "issuerId" )
        string _issuerID{};
        PROPERTY( Required, Name = "keyId" )
        string _keyID{};
        PROPERTY( Required, Name = "bundleId" )
        string _bundleID{};
        PROPERTY( Required )
        string _signingKeySecretEnvironment{};
        PROPERTY( Required )
        string _rootCertificateFile{};
        PROPERTY()
        bool _bSandbox{ false };
        PROPERTY( Min = 60, Units = s )
        Duration _historyPollSeconds{ Duration::fromSeconds( constant::time::kSecondsPerHour ) };
        PROPERTY( Required )
        string _buyerBinding{};
        PROPERTY()
        string _buyerLoginProvider{};
        PROPERTY( Name = "baseUrl" )
        string _baseURL{};
    };

    namespace
    {
        struct ReceiptProviderConfigInternal
        {
            static constexpr const utf8* kKindSteam  = "steam";
            static constexpr const utf8* kKindGoogle = "google";
            static constexpr const utf8* kKindApple  = "apple";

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

            [[nodiscard]] static ValidatorResult createGoogle( const ReceiptProviderConfig& config, string_view trustFile, OnlineProviderClients& clients )
            {
                GoogleReceiptSettings settings;
                settings._packageName        = config._packageName;
                settings._buyerRule          = config._buyerRule;
                settings._voidedPollInterval = config._pollInterval;
                const ServiceAccountClientDesc desc{ config._serviceAccountEnvironment, config._tokenURL, config._baseURL, trustFile, ReceiptProviderConfig::kTrustOption };
                return clients.startServiceAccountClient( desc, settings._credentials, settings._baseURL ).and_then( [&]( OwnedHTTPClient* pClient )
                { return ValidatorResult( make_unique<GoogleReceiptValidator>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &pClient->get() ) ); } );
            }

            /**
             * @brief 읽은 구매자 규칙 글(@p binding · @p loginProvider)을 검사해 담습니다. `buyerBinding` 은 필수 칸이라 묶지 않는 것도 `none` 으로 적어야 한다. 그 스토어가 줄 수 없는 묶기(@p allowedBinding 밖)나 모르는 값은 오류입니다.
             * @details 대응 데이터가 없는 경우를 조용히 넘기지 않으려는 것이다. 키를 빠뜨린 설정이 "먼저 낸 계정이 받는다" 로 뜨면 그 결함을 다시 만든다.
             */
            [[nodiscard]] static expected<void> readBuyerRule( const string& binding, const string& loginProvider, ReceiptBuyerBinding allowedBinding, ReceiptProviderConfig& outConfig )
            {
                outConfig._buyerRule._loginProvider = loginProvider;
                const bool bLinked                  = binding == kBuyerLinkedLogin && allowedBinding == ReceiptBuyerBinding::LinkedLogin;
                const bool bToken                   = binding == kBuyerAccountToken && allowedBinding == ReceiptBuyerBinding::AccountToken;
                const bool bStoreBinding            = bLinked || bToken;
                if ( bStoreBinding == false && binding != kBuyerNone )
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

            /** @brief 키 오류는 JSONFields 가 키 이름과 함께 로그로 남겼다. 기동 오류는 어느 종류인지만 말한다. */
            [[nodiscard]] static Error makeEntryError( const utf8* pNeeds )
            {
                return Error{ ErrorKind::InvalidArgument, "the receipt provider has an unknown, missing or invalid setting (the log names the key)", pNeeds };
            }

            /** @brief 스팀 항목을 읽고 검사합니다. 글 칸의 `Required` 는 빈 글도 받으므로 비었는지는 여기서 본다. */
            [[nodiscard]] static expected<void> readSteamEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                const auto [steam, bRead] = JSONFields::readProperties<SteamReceiptEntry>( entry, "receipt provider steam", { "kind" } );
                const bool bAppGiven      = bRead && SteamReceiptValidator::isOrderID( steam._appID );
                if ( bAppGiven == false || steam._keySecretEnvironment.empty() )
                    return unexpected( makeEntryError( "steam needs a numeric appId and keySecretEnvironment" ) );
                outConfig._appID                = steam._appID;
                outConfig._keySecretEnvironment = steam._keySecretEnvironment;
                outConfig._bSandbox             = steam._bSandbox ? SW_TRUE : SW_FALSE;
                outConfig._pollInterval         = steam._reportPollSeconds;
                outConfig._baseURL              = steam._baseURL;
                return readBuyerRule( steam._buyerBinding, steam._buyerLoginProvider, ReceiptBuyerBinding::LinkedLogin, outConfig );
            }

            /** @brief 애플 항목을 읽고 검사합니다. */
            [[nodiscard]] static expected<void> readAppleEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                const auto [apple, bRead] = JSONFields::readProperties<AppleReceiptEntry>( entry, "receipt provider apple", { "kind" } );
                const bool bIdentityGiven = apple._issuerID.empty() == false && apple._keyID.empty() == false && apple._bundleID.empty() == false;
                const bool bFilesGiven    = apple._signingKeySecretEnvironment.empty() == false && apple._rootCertificateFile.empty() == false;
                const bool bComplete      = bRead && bIdentityGiven && bFilesGiven;
                if ( bComplete == false )
                    return unexpected( makeEntryError( "apple needs issuerId, keyId, bundleId, signingKeySecretEnvironment and rootCertificateFile" ) );
                outConfig._issuerID                    = apple._issuerID;
                outConfig._keyID                       = apple._keyID;
                outConfig._bundleID                    = apple._bundleID;
                outConfig._signingKeySecretEnvironment = apple._signingKeySecretEnvironment;
                outConfig._rootCertificateFile         = apple._rootCertificateFile;
                outConfig._bSandbox                    = apple._bSandbox ? SW_TRUE : SW_FALSE;
                outConfig._pollInterval                = apple._historyPollSeconds;
                outConfig._baseURL                     = apple._baseURL;
                return readBuyerRule( apple._buyerBinding, apple._buyerLoginProvider, ReceiptBuyerBinding::AccountToken, outConfig );
            }

            /** @brief 구글 항목을 읽고 검사합니다. */
            [[nodiscard]] static expected<void> readGoogleEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                const auto [google, bRead] = JSONFields::readProperties<GoogleReceiptEntry>( entry, "receipt provider google", { "kind" } );
                const bool bNamesGiven     = google._packageName.empty() == false && google._serviceAccountEnvironment.empty() == false;
                if ( bRead == false || bNamesGiven == false )
                    return unexpected( makeEntryError( "google needs packageName and serviceAccountEnvironment" ) );
                outConfig._packageName               = google._packageName;
                outConfig._serviceAccountEnvironment = google._serviceAccountEnvironment;
                outConfig._tokenURL                  = google._tokenURL;
                outConfig._pollInterval              = google._voidedPollSeconds;
                outConfig._baseURL                   = google._baseURL;
                return readBuyerRule( google._buyerBinding, google._buyerLoginProvider, ReceiptBuyerBinding::AccountToken, outConfig );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> ReceiptProviderConfig::readEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
    {
        using Internal  = ReceiptProviderConfigInternal;
        outConfig._kind = OnlineProviderFile::readText( entry, "kind" ); // 어느 구조체로 읽을지 정하는 키라 먼저 손으로 읽는다
        if ( outConfig._kind == Internal::kKindSteam )
            return Internal::readSteamEntry( entry, outConfig );
        if ( outConfig._kind == Internal::kKindApple )
            return Internal::readAppleEntry( entry, outConfig );
        if ( outConfig._kind == Internal::kKindGoogle )
            return Internal::readGoogleEntry( entry, outConfig );
        return unexpected( Error{ ErrorKind::InvalidArgument, "the receipt provider kind is unknown (steam, google, apple)", outConfig._kind } );
    }

    expected<unique_ptr<IReceiptValidator>> ReceiptProviderConfig::createProvider( const ReceiptProviderConfig& config, string_view trustFile, OnlineProviderClients& clients )
    {
        using Internal = ReceiptProviderConfigInternal;
        if ( config._buyerRule._binding == ReceiptBuyerBinding::None )
            SW_LOG_WARNING_ID( "ReceiptProviderConfig.ReceiptProviderHasNoBuyerBinding", "Receipt provider '%#' does not bind receipts to buyers - the first account to submit a receipt receives it", config._kind );
        if ( config._kind == Internal::kKindGoogle )
            return Internal::createGoogle( config, trustFile, clients );
        return clients.startHTTPClient( HTTPProtocolMode::Negotiated ).and_then( [&]( OwnedHTTPClient* pClient )
        {
            if ( config._kind == Internal::kKindSteam )
                return Internal::createSteam( config, trustFile, *pClient );
            return Internal::createApple( config, trustFile, *pClient );
        } );
    }
} // namespace sw

#include "ReceiptProviderConfig.cpp.gen.inl"
