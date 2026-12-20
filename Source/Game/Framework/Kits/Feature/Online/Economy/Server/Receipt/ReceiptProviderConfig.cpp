#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/ReceiptProviderConfig.h"

#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDevExtension.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Apple/AppleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Google/GoogleReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/Provider/Steam/SteamReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/DevOnlineExtension.h"

namespace sw
{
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

            /** @brief @p kind 가 개발 기능 DLL 이 올린 가짜 종류이면 그 확장점이고, 아니면 nullptr 입니다. 배포는 DLL 이 없어 늘 nullptr 이라 그 종류는 "모르는 종류" 오류가 된다. */
            [[nodiscard]] static const EconomyDevExtension* findDevKind( string_view kind )
            {
                const EconomyDevExtension* const pDevExtension = DevOnlineExtension<EconomyDevExtension>::find();
                const bool                       bDevKind      = pDevExtension != nullptr && pDevExtension->_pKind != nullptr && kind == pDevExtension->_pKind;
                return bDevKind ? pDevExtension : nullptr;
            }

            [[nodiscard]] static ValidatorResult createSteam( const ReceiptProviderConfig& config, const SteamReceiptEntry& steam, string_view trustFile, OwnedHTTPClient& httpClient )
            {
                SecretText key;
                if ( ServerSecret::read( steam._keySecretEnvironment, Requirement::Required, key ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the steam publisher key environment variable is not set", steam._keySecretEnvironment } );
                if ( key.reveal().find_first_of( "&=?# %+/" ) != string_view::npos )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the steam publisher key has characters that cannot go into a query" } );
                SteamReceiptSettings settings;
                settings._key                = key; // 검증기가 요청마다 쓰는 사본 하나만 남긴다(지우는 형식)
                settings._appID              = steam._appID;
                settings._buyerRule          = config._buyerRule;
                settings._bSandbox           = steam._bSandbox ? SW_TRUE : SW_FALSE;
                settings._reportPollInterval = steam._reportPoll;
                expected<void> tls           = settings._baseURL.overrideFromConfig( steam._baseURL ).and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, ReceiptProviderConfig::kTrustOption ); } );
                if ( tls.has_value() == false )
                    return unexpected( tls.error() );
                return ValidatorResult( make_unique<SteamReceiptValidator>( std::move( settings ), &httpClient.get() ) );
            }

            [[nodiscard]] static ValidatorResult createApple( const ReceiptProviderConfig& config, const AppleReceiptEntry& apple, string_view trustFile, OwnedHTTPClient& httpClient )
            {
                SecretText privateKeyPem;
                if ( ServerSecret::read( apple._signingKeySecretEnvironment, Requirement::Required, privateKeyPem ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the apple signing key environment variable is not set", apple._signingKeySecretEnvironment } );
                AppleReceiptSettings settings;
                settings._privateKeyPem               = privateKeyPem;
                const expected<AbsolutePath> rootPath = NetSecurity::resolveProjectPath( apple._rootCertificateFile );
                if ( rootPath.has_value() == false )
                    return unexpected( rootPath.error() );
                if ( FileUtil::readTextFile( *rootPath, settings._trustedRootsPem ).has_value() == false || settings._trustedRootsPem.empty() )
                    return unexpected( Error{ ErrorKind::NotFound, "cannot read the apple root certificate file", rootPath->str() } );
                settings._issuerID            = apple._issuerID;
                settings._keyID               = apple._keyID;
                settings._bundleID            = apple._bundleID;
                settings._buyerRule           = config._buyerRule;
                settings._baseURL             = SecureURL::parse( apple._bSandbox ? AppleReceiptSettings::kSandboxBaseURL : AppleReceiptSettings::kProductionBaseURL ).value();
                settings._bSandboxServer      = apple._bSandbox ? SW_TRUE : SW_FALSE;
                settings._historyPollInterval = apple._historyPoll;
                expected<void> tls            = settings._baseURL.overrideFromConfig( apple._baseURL ).and_then( [&]
                { return httpClient.registerHostTLS( settings._baseURL, trustFile, ReceiptProviderConfig::kTrustOption ); } );
                if ( tls.has_value() == false )
                    return unexpected( tls.error() );
                return ValidatorResult( make_unique<AppleReceiptValidator>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &httpClient.get() ) );
            }

            [[nodiscard]] static ValidatorResult createGoogle( const ReceiptProviderConfig& config, const GoogleReceiptEntry& google, string_view trustFile, OnlineProviderClients& clients )
            {
                GoogleReceiptSettings settings;
                settings._packageName        = google._packageName;
                settings._buyerRule          = config._buyerRule;
                settings._voidedPollInterval = google._voidedPoll;
                const ServiceAccountClientDesc desc{ google._serviceAccountEnvironment, google._tokenURL, google._baseURL, trustFile, ReceiptProviderConfig::kTrustOption };
                return clients.startServiceAccountClient( desc, settings._credentials, settings._baseURL ).and_then( [&]( OwnedHTTPClient* pClient )
                { return ValidatorResult( make_unique<GoogleReceiptValidator>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &pClient->get() ) ); } );
            }

            /**
             * @brief 읽은 항목 @p entry 의 구매자 규칙 글을 검사해 담습니다. `buyerBinding` 은 필수 칸이라 묶지 않는 것도 `none` 으로 적어야 한다. 그 스토어가 줄 수 없는 묶기(@p allowedBinding 밖)나 모르는 값은 오류입니다.
             * @details 대응 데이터가 없는 경우를 조용히 넘기지 않으려는 것이다. 키를 빠뜨린 설정이 "먼저 낸 계정이 받는다" 로 뜨면 그 결함을 다시 만든다.
             */
            [[nodiscard]] static expected<void> readBuyerRule( const ReceiptStoreEntry& entry, ReceiptBuyerBinding allowedBinding, ReceiptProviderConfig& outConfig )
            {
                const string& binding               = entry._buyerBinding;
                outConfig._buyerRule._loginProvider = entry._buyerLoginProvider;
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
                auto [steam, bRead]  = JSONFields::readProperties<SteamReceiptEntry>( entry, "receipt provider steam" );
                const bool bAppGiven = bRead && StoreReceiptValidator::isNumericID( steam._appID );
                if ( bAppGiven == false || steam._keySecretEnvironment.empty() )
                    return unexpected( makeEntryError( "steam needs a numeric appId and keySecretEnvironment" ) );
                outConfig._entry = std::move( steam );
                return readBuyerRule( std::get<SteamReceiptEntry>( outConfig._entry ), ReceiptBuyerBinding::LinkedLogin, outConfig );
            }

            /** @brief 애플 항목을 읽고 검사합니다. */
            [[nodiscard]] static expected<void> readAppleEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                auto [apple, bRead]       = JSONFields::readProperties<AppleReceiptEntry>( entry, "receipt provider apple" );
                const bool bIdentityGiven = apple._issuerID.empty() == false && apple._keyID.empty() == false && apple._bundleID.empty() == false;
                const bool bFilesGiven    = apple._signingKeySecretEnvironment.empty() == false && apple._rootCertificateFile.empty() == false;
                const bool bComplete      = bRead && bIdentityGiven && bFilesGiven;
                if ( bComplete == false )
                    return unexpected( makeEntryError( "apple needs issuerId, keyId, bundleId, signingKeySecretEnvironment and rootCertificateFile" ) );
                outConfig._entry = std::move( apple );
                return readBuyerRule( std::get<AppleReceiptEntry>( outConfig._entry ), ReceiptBuyerBinding::AccountToken, outConfig );
            }

            /** @brief 구글 항목을 읽고 검사합니다. */
            [[nodiscard]] static expected<void> readGoogleEntry( const JSONValue& entry, ReceiptProviderConfig& outConfig )
            {
                auto [google, bRead]   = JSONFields::readProperties<GoogleReceiptEntry>( entry, "receipt provider google" );
                const bool bNamesGiven = google._packageName.empty() == false && google._serviceAccountEnvironment.empty() == false;
                if ( bRead == false || bNamesGiven == false )
                    return unexpected( makeEntryError( "google needs packageName and serviceAccountEnvironment" ) );
                outConfig._entry = std::move( google );
                return readBuyerRule( std::get<GoogleReceiptEntry>( outConfig._entry ), ReceiptBuyerBinding::AccountToken, outConfig );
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
        if ( Internal::findDevKind( outConfig._kind ) != nullptr )
            return OnlineProviderFile::validateKindOnly( entry, outConfig._kind ); // 가짜 스토어는 키가 없다. 구매자 규칙은 검증기가 정한다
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
        using Internal                            = ReceiptProviderConfigInternal;
        const EconomyDevExtension* const pDevKind = Internal::findDevKind( config._kind );
        if ( pDevKind != nullptr )
            return Internal::ValidatorResult( pDevKind->_pCreateFakeReceiptValidator() );
        if ( config._buyerRule._binding == ReceiptBuyerBinding::None )
            SW_LOG_WARNING_ID( "ReceiptProviderConfig.ReceiptProviderHasNoBuyerBinding", "Receipt provider '%#' does not bind receipts to buyers - the first account to submit a receipt receives it", config._kind );
        const GoogleReceiptEntry* const pGoogle = std::get_if<GoogleReceiptEntry>( &config._entry );
        if ( pGoogle != nullptr )
            return Internal::createGoogle( config, *pGoogle, trustFile, clients );
        return clients.startHTTPClient( HTTPProtocolMode::Negotiated ).and_then( [&]( OwnedHTTPClient* pClient )
        {
            const SteamReceiptEntry* const pSteam = std::get_if<SteamReceiptEntry>( &config._entry );
            if ( pSteam != nullptr )
                return Internal::createSteam( config, *pSteam, trustFile, *pClient );
            return Internal::createApple( config, std::get<AppleReceiptEntry>( config._entry ), trustFile, *pClient );
        } );
    }
} // namespace sw
