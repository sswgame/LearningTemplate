#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushProviderConfig.h"

#include "Core/Base/Constants.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/Provider/APNS/APNSPushProvider.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/Provider/FCM/FCMPushProvider.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 제공자 파일의 `fcm` 항목입니다. 받는 키는 이 칸들과 `kind` 뿐이라 다른 종류의 키는 철자 오류와 같이 거절된다(`JSONFields`). */
    REFLECT()
    struct FCMPushEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _serviceAccountEnvironment{};
        PROPERTY( Name = "tokenUrl" )
        string _tokenURL{};
        PROPERTY( Name = "sendUrl" )
        string _sendBaseURL{};
    };

    /**
     * @brief 제공자 파일의 `apns` 항목입니다.
     * @details 재서명 최소 간격은 [20 분, 40 분]이다. APNs 는 20 분보다 자주 갱신하면 429 로 거절하고, 정기 재서명(`APNSPushProvider::kTokenRefresh`)보다 길면 토큰이 남았는데도 배달이 RateLimited 로 밀린다.
     */
    REFLECT()
    struct APNSPushEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _keyEnvironment{};
        PROPERTY( Required, Name = "keyId" )
        string _keyID{};
        PROPERTY( Required, Name = "teamId" )
        string _teamID{};
        PROPERTY( Required )
        string _topic{};
        PROPERTY( Name = "sendUrl" )
        string _sendBaseURL{};
        PROPERTY( Required, Min = 1200, Max = 2400, Units = s )
        Duration _tokenRefreshMinSeconds{};
    };

    namespace
    {
        struct PushProviderConfigInternal
        {
            /** @brief `APNSPushEntry::_tokenRefreshMinSeconds` 의 `Max` 입니다. PROPERTY 인자는 글자 그대로라 정기 재서명 간격과 같은지 여기서 묶는다. */
            static constexpr int64 kTokenRefreshMaxSeconds = 2400;
            static_assert( APNSPushProvider::kTokenRefresh.toNanoseconds() / constant::time::kNanosecondsPerSecond == kTokenRefreshMaxSeconds,
                           "APNSPushEntry::_tokenRefreshMinSeconds Max follows APNSPushProvider::kTokenRefresh" );

            static constexpr const utf8* kKindFCM  = "fcm";
            static constexpr const utf8* kKindAPNS = "apns";

            /** @brief 환경 변수의 서비스 계정으로 FCM 제공자를 만들고 HTTP 클라이언트의 TLS 를 준비합니다. */
            [[nodiscard]] static expected<unique_ptr<IPushNotificationProvider>> createFCM( const PushProviderConfig& config, string_view trustFile, OnlineProviderClients& clients )
            {
                FCMPushSettings                  settings;
                const ServiceAccountClientDesc   desc{ config._serviceAccountEnvironment, config._tokenURL, config._sendBaseURL, trustFile, PushProviderConfig::kTrustOption };
                const expected<OwnedHTTPClient*> started = clients.startServiceAccountClient( desc, settings._credentials, settings._sendBaseURL );
                if ( started.has_value() == false )
                    return unexpected( started.error() );
                const expected<SecureURL> sendURL = FCMPushProvider::makeSendURL( settings._sendBaseURL, settings._credentials._projectID );
                if ( sendURL.has_value() == false )
                    return unexpected( sendURL.error() ); // 서비스 계정의 프로젝트 id 가 보낼 주소의 출처를 바꾼다
                return unique_ptr<IPushNotificationProvider>( make_unique<FCMPushProvider>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &( *started )->get() ) );
            }

            /** @brief 환경 변수의 인증 키로 APNs 제공자를 만들고 HTTP/2 만 받는 클라이언트의 TLS(ALPN h2)를 준비합니다. 키가 ES256 서명에 못 쓰이면 기동을 멈춘다. */
            [[nodiscard]] static expected<unique_ptr<IPushNotificationProvider>> createAPNS( const PushProviderConfig& config, string_view trustFile, OwnedHTTPClient& httpClient )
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
                const expected<void> ready      = bKeyUsable ? httpClient.registerHostTLS( settings._baseURL, trustFile, PushProviderConfig::kTrustOption ) // 실패 이유는 등록이 채운다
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
    expected<void> PushProviderConfig::readEntry( const JSONValue& entry, PushProviderConfig& outConfig )
    {
        using Internal  = PushProviderConfigInternal;
        outConfig._kind = OnlineProviderFile::readText( entry, "kind" ); // 어느 구조체로 읽을지 정하는 키라 먼저 손으로 읽는다
        // 키 이름 · 오류 칸은 JSONFields 가 로그로 남긴다. 글 칸의 `Required` 는 빈 글도 받으므로 비었는지는 여기서 본다.
        if ( outConfig._kind == Internal::kKindFCM )
        {
            const auto [fcm, bRead] = JSONFields::readProperties<FCMPushEntry>( entry, "push provider fcm", { "kind" } );
            if ( bRead == false || fcm._serviceAccountEnvironment.empty() )
                return unexpected( Error{ ErrorKind::InvalidArgument, "push provider 'fcm' has an unknown, missing or invalid setting (the log names the key)" } );
            outConfig._serviceAccountEnvironment = fcm._serviceAccountEnvironment;
            outConfig._tokenURL                  = fcm._tokenURL;
            outConfig._sendBaseURL               = fcm._sendBaseURL;
            return {};
        }
        if ( outConfig._kind != Internal::kKindAPNS )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the push provider kind is unknown (fcm, apns)", outConfig._kind } );
        const auto [apns, bRead] = JSONFields::readProperties<APNSPushEntry>( entry, "push provider apns", { "kind" } );
        const bool bEmpty        = apns._keyEnvironment.empty() || apns._keyID.empty() || apns._teamID.empty() || apns._topic.empty();
        if ( bRead == false || bEmpty )
            return unexpected( Error{ ErrorKind::InvalidArgument, "push provider 'apns' has an unknown, missing or invalid setting (the log names the key)" } );
        outConfig._keyEnvironment  = apns._keyEnvironment;
        outConfig._keyID           = apns._keyID;
        outConfig._teamID          = apns._teamID;
        outConfig._topic           = apns._topic;
        outConfig._sendBaseURL     = apns._sendBaseURL;
        outConfig._tokenRefreshMin = apns._tokenRefreshMinSeconds;
        return {};
    }

    expected<unique_ptr<IPushNotificationProvider>> PushProviderConfig::createProvider( const PushProviderConfig& config, string_view trustFile, OnlineProviderClients& clients )
    {
        using Internal = PushProviderConfigInternal;
        if ( config._kind == Internal::kKindFCM )
            return Internal::createFCM( config, trustFile, clients );
        // APNs 는 HTTP/2 만 받는다(HTTP/1.1 끝점이 없다). 협상이 `h2` 로 끝나지 않으면 보내지 않게 클라이언트와 요청(`APNSPushProvider::send`)에 같은 값을 적는다.
        return clients.startHTTPClient( HTTPProtocolMode::RequireHTTP2 ).and_then( [&]( OwnedHTTPClient* pClient )
        { return Internal::createAPNS( config, trustFile, *pClient ); } );
    }
} // namespace sw

#include "PushProviderConfig.cpp.gen.inl"
