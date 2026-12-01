#include "pch.h"

#include "GameFramework/Kits/Feature/Online/LiveOps/Server/Push/PushProviderManager.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Network/Security/INetSecurityProvider.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "GameFramework/Kits/Feature/Online/LiveOps/Server/Push/Provider/APNS/APNSPushProvider.h"
#include "GameFramework/Kits/Feature/Online/LiveOps/Server/Push/Provider/FCM/FCMPushProvider.h"
#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/HTTP/OwnedHTTP2Client.h"
#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "GameFramework/Runtime/Online/Security/NetSecurity.h"

namespace sw
{
    namespace
    {
        struct PushProviderManagerInternal
        {
            static constexpr const utf8* kKindFCM  = "fcm";
            static constexpr const utf8* kKindAPNS = "apns";

            /** @brief 종류마다 쓸 수 있는 키입니다 — 다른 종류의 키는 철자 오류와 같이 거절한다. */
            static constexpr const utf8* kKeysFCM[]  = { "kind", "serviceAccountEnvironment", "tokenUrl", "sendUrl" };
            static constexpr const utf8* kKeysAPNS[] = { "kind", "keyEnvironment", "keyId", "teamId", "topic", "sendUrl", "tokenRefreshMinSeconds" };
            /** @brief 재서명 최소 간격의 허용 범위(초)입니다. APNs 는 20 분보다 자주 갱신하면 429 로, 60 분을 넘긴 토큰은 403 으로 거절한다. */
            static constexpr int64 kTokenRefreshFloorSeconds = 20 * constant::time::kSecondsPerMinute;
            // 최소 간격은 정기 재서명(`kTokenRefresh`)에도 걸린다 — 그보다 길면 토큰이 남았는데도 배달이 RateLimited 로 밀린다.
            static constexpr int64 kTokenRefreshCeilingSeconds = APNSPushProvider::kTokenRefresh.toNanoseconds() / constant::time::kNanosecondsPerSecond;

            /** @brief 환경 변수의 서비스 계정으로 FCM 제공자를 만들고 HTTP 클라이언트의 TLS 를 준비합니다. */
            [[nodiscard]] static expected<unique_ptr<IPushNotificationProvider>> createFCM( const PushProviderConfig& config, string_view trustFile, OwnedHTTPClient& httpClient )
            {
                SecretText serviceAccountJSON; // 키가 든 글 — 사라질 때 지워진다
                const bool bNamed      = config._serviceAccountEnvironment.empty() == false;
                const bool bSecretRead = bNamed && ServerSecret::read( config._serviceAccountEnvironment, serviceAccountJSON ) && serviceAccountJSON.empty() == false;
                if ( bSecretRead == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the FCM service account environment variable is not set", config._serviceAccountEnvironment } );
                FCMPushSettings      settings;
                const expected<void> read = ServiceAccountCredentials::read( serviceAccountJSON.reveal(), settings._credentials );
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const expected<void> tls = settings._credentials._tokenURL.overrideFromConfig( config._tokenURL )
                                               .and_then( [&]
                { return settings._sendBaseURL.overrideFromConfig( config._sendBaseURL ); } )
                                               .and_then( [&]
                { return httpClient.registerHostTLS( settings._credentials._tokenURL, trustFile, "pushTrustFile" ); } )
                                               .and_then( [&]
                { return httpClient.registerHostTLS( settings._sendBaseURL, trustFile, "pushTrustFile" ); } );
                if ( tls.has_value() == false )
                    return unexpected( tls.error() );
                if ( const expected<SecureURL> sendURL = FCMPushProvider::makeSendURL( settings._sendBaseURL, settings._credentials._projectID ); sendURL.has_value() == false )
                    return unexpected( sendURL.error() ); // 서비스 계정의 프로젝트 id 가 보낼 주소의 출처를 바꾼다
                return unique_ptr<IPushNotificationProvider>( make_unique<FCMPushProvider>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &httpClient.get() ) );
            }

            /** @brief 환경 변수의 인증 키로 APNs 제공자를 만들고 HTTP/2 클라이언트의 TLS(ALPN h2)를 준비합니다. 키가 ES256 서명에 못 쓰이면 기동을 멈춘다. */
            [[nodiscard]] static expected<unique_ptr<IPushNotificationProvider>> createAPNS( const PushProviderConfig& config, string_view trustFile, OwnedHTTP2Client& httpClient )
            {
                SecretText privateKeyPem;
                const bool bNamed      = config._keyEnvironment.empty() == false;
                const bool bSecretRead = bNamed && ServerSecret::read( config._keyEnvironment, privateKeyPem ) && privateKeyPem.empty() == false;
                if ( bSecretRead == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the APNs authentication key environment variable is not set", config._keyEnvironment } );
                APNSPushSettings settings;
                settings._privateKeyPem   = privateKeyPem;
                settings._keyID           = config._keyID;
                settings._teamID          = config._teamID;
                settings._topic           = config._topic;
                settings._tokenRefreshMin = config._tokenRefreshMin;
                if ( config._sendBaseURL.empty() == false )
                {
                    expected<SecureURL> baseURL = SecureURL::parse( config._sendBaseURL ); // HTTP/2 라 개발 빌드의 평문 루프백도 받지 않는다
                    if ( baseURL.has_value() == false )
                        return unexpected( baseURL.error() );
                    settings._baseURL = std::move( *baseURL );
                }
                vector<uint8>        probeSignature;
                const uint8          probe      = 0;
                const bool           bKeyUsable = game::getSubsystem<INetSecurityProvider>().signData( NetSignatureAlgorithm::EcdsaP256Sha256, settings._privateKeyPem.reveal(), &probe, 1, probeSignature );
                const expected<void> ready      = bKeyUsable ? httpClient.registerHostTLS( settings._baseURL, trustFile, "pushTrustFile" ) // 실패 이유는 등록이 채운다
                                                             : expected<void>{ unexpected( Error{ ErrorKind::InvalidArgument, "the APNs authentication key is not a usable ES256 private key (.p8 PEM)",
                                                                                             config._keyEnvironment } ) };
                if ( ready.has_value() == false )
                    return unexpected( ready.error() ); // 키는 settings 의 소멸자가 지운다
                return unique_ptr<IPushNotificationProvider>( make_unique<APNSPushProvider>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &httpClient.get() ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    PushProviderManager::PushProviderManager()
        : _listEntry{}
    {
    }

    PushProviderManager::~PushProviderManager()
    {
        shutdown();
    }

    expected<void> PushProviderManager::readEntry( const JSONValue& entry, PushProviderConfig& outConfig )
    {
        using Internal  = PushProviderManagerInternal;
        outConfig._kind = OnlineProviderFile::readText( entry, "kind" );
        const bool bFCM = outConfig._kind == Internal::kKindFCM;
        if ( bFCM == false && outConfig._kind != Internal::kKindAPNS )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the push provider kind is unknown (fcm, apns)", outConfig._kind } );
        for ( const string& key : entry.getMemberNames() )
        {
            const bool bKnown = bFCM ? VectorUtil::contains( Internal::kKeysFCM, key ) : VectorUtil::contains( Internal::kKeysAPNS, key );
            if ( bKnown == false )
            {
                Error error{ ErrorKind::InvalidArgument, "unknown push provider setting", outConfig._kind };
                error.appendDetail( " " ).appendDetail( key );
                return unexpected( error );
            }
        }
        outConfig._sendBaseURL = OnlineProviderFile::readText( entry, "sendUrl" );
        if ( bFCM )
        {
            outConfig._serviceAccountEnvironment = OnlineProviderFile::readText( entry, "serviceAccountEnvironment" );
            outConfig._tokenURL                  = OnlineProviderFile::readText( entry, "tokenUrl" );
            if ( outConfig._serviceAccountEnvironment.empty() )
                return unexpected( Error{ ErrorKind::InvalidArgument, "push provider 'fcm' needs serviceAccountEnvironment" } );
            return {};
        }
        outConfig._keyEnvironment               = OnlineProviderFile::readText( entry, "keyEnvironment" );
        outConfig._keyID                        = OnlineProviderFile::readText( entry, "keyId" );
        outConfig._teamID                       = OnlineProviderFile::readText( entry, "teamId" );
        outConfig._topic                        = OnlineProviderFile::readText( entry, "topic" );
        const optional<int64> refreshMinSeconds = entry.get( "tokenRefreshMinSeconds" ).read<int64>();
        if ( refreshMinSeconds.has_value() == false || *refreshMinSeconds < Internal::kTokenRefreshFloorSeconds || *refreshMinSeconds > Internal::kTokenRefreshCeilingSeconds )
            return unexpected( Error{ ErrorKind::InvalidArgument, "push provider 'apns' needs tokenRefreshMinSeconds in [1200, 2400] (APNs refuses refreshes more often than every 20 minutes, and the token is re-signed every 40 minutes)" } );
        outConfig._tokenRefreshMin  = Duration::fromSeconds( *refreshMinSeconds ); // 범위를 본 뒤에 바꾼다(큰 초를 먼저 나노초로 곱하면 넘쳐 범위 검사를 지나친다)
        const bool bKeyMissing      = outConfig._keyEnvironment.empty() || outConfig._keyID.empty();
        const bool bIdentityMissing = outConfig._teamID.empty() || outConfig._topic.empty();
        if ( bKeyMissing || bIdentityMissing )
            return unexpected( Error{ ErrorKind::InvalidArgument, "push provider 'apns' needs keyEnvironment, keyId, teamId and topic" } );
        return {};
    }

    expected<void> PushProviderManager::initialize( const vector<PushProviderConfig>& listSettings, string_view trustFile, const IClock& clock )
    {
        using Internal = PushProviderManagerInternal;
        shutdown();
        for ( const PushProviderConfig& config : listSettings )
        {
            Entry&     entry        = _listEntry.emplace_back();
            const bool bFCM         = config._kind == Internal::kKindFCM;
            bool       bHTTPStarted = false;
            if ( bFCM )
            {
                entry._httpClient = make_unique<OwnedHTTPClient>( clock );
                bHTTPStarted      = entry._httpClient->initialize();
            }
            else
            {
                entry._http2Client = make_unique<OwnedHTTP2Client>( clock );
                bHTTPStarted       = entry._http2Client->initialize();
            }
            if ( bHTTPStarted == false )
            {
                shutdown();
                return unexpected( Error{ ErrorKind::ExternalFailure, "cannot start the HTTP client of the push provider", config._kind } );
            }
            expected<unique_ptr<IPushNotificationProvider>> provider =
                bFCM ? Internal::createFCM( config, trustFile, *entry._httpClient ) : Internal::createAPNS( config, trustFile, *entry._http2Client );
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

    void PushProviderManager::shutdown()
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._httpClient != nullptr )
                entry._httpClient->shutdown(); // 날아가던 요청을 끝내고 TLS 컨텍스트를 놓는다
            if ( entry._http2Client != nullptr )
                entry._http2Client->shutdown();
        }
        _listEntry.clear();
    }
} // namespace sw
