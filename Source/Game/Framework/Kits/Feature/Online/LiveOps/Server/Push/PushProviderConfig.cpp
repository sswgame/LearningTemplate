#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushProviderConfig.h"

#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsDevExtension.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/Provider/APNS/APNSPushProvider.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/Provider/FCM/FCMPushProvider.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/DevOnlineExtension.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    SW_DEFINE_DEV_ONLINE_EXTENSION( LiveOpsDevExtension, "the development push provider kind (DevFeature_Server_LiveOps)" )
} // namespace sw

namespace sw
{
    namespace
    {
        struct PushProviderConfigInternal
        {
            /** @brief @p kind 가 개발 기능 DLL 이 올린 가짜 종류이면 그 확장점이고, 아니면 nullptr 입니다. 배포는 DLL 이 없어 늘 nullptr 이라 그 종류는 "모르는 종류" 오류가 된다. */
            [[nodiscard]] static const LiveOpsDevExtension* findDevKind( string_view kind )
            {
                const LiveOpsDevExtension* const pDevExtension = DevOnlineExtension<LiveOpsDevExtension>::find();
                const bool                       bDevKind      = pDevExtension != nullptr && pDevExtension->_pKind != nullptr && kind == pDevExtension->_pKind;
                return bDevKind ? pDevExtension : nullptr;
            }

            /** @brief `APNSPushEntry::_tokenRefreshMin` 의 `Max` 입니다. PROPERTY 인자는 글자 그대로라 정기 재서명 간격과 같은지 여기서 묶는다. */
            static constexpr int64 kTokenRefreshMaxSeconds = 2400;
            static_assert( APNSPushProvider::kTokenRefresh.toNanoseconds() / constant::time::kNanosecondsPerSecond == kTokenRefreshMaxSeconds,
                           "APNSPushEntry::_tokenRefreshMin Max follows APNSPushProvider::kTokenRefresh" );

            /** @brief 환경 변수의 서비스 계정으로 FCM 제공자를 만들고 HTTP 클라이언트의 TLS 를 준비합니다. 보낼 주소는 여기서 한 번 검사해 설정으로 넘긴다. */
            [[nodiscard]] static expected<unique_ptr<IPushNotificationProvider>> createFCM( const FCMPushEntry& entry, string_view trustFile, OnlineProviderClients& clients )
            {
                FCMPushSettings                  settings;
                SecureURL                        sendBaseURL = SecureURL::parse( FCMPushSettings::kDefaultSendBaseURL ).value();
                const ServiceAccountClientDesc   desc{ entry._serviceAccountEnvironment, entry._tokenURL, entry._sendBaseURL, trustFile, PushProviderConfig::kTrustOption };
                const expected<OwnedHTTPClient*> started = clients.startServiceAccountClient( desc, settings._credentials, sendBaseURL );
                if ( started.has_value() == false )
                    return unexpected( started.error() );
                expected<SecureURL> sendURL = FCMPushProvider::makeSendURL( sendBaseURL, settings._credentials._projectID );
                if ( sendURL.has_value() == false )
                    return unexpected( sendURL.error() ); // 서비스 계정의 프로젝트 id 가 보낼 주소의 출처를 바꾼다
                settings._sendURL = std::move( *sendURL );
                return unique_ptr<IPushNotificationProvider>( make_unique<FCMPushProvider>( std::move( settings ), &game::getSubsystem<INetSecurityProvider>(), &( *started )->get() ) );
            }

            /** @brief 환경 변수의 인증 키로 APNs 제공자를 만들고 HTTP/2 만 받는 클라이언트의 TLS(ALPN h2)를 준비합니다. 키가 ES256 서명에 못 쓰이면 기동을 멈춘다. */
            [[nodiscard]] static expected<unique_ptr<IPushNotificationProvider>> createAPNS( const APNSPushEntry& entry, string_view trustFile, OwnedHTTPClient& httpClient )
            {
                SecretText privateKeyPem;
                if ( ServerSecret::read( entry._keyEnvironment, Requirement::Required, privateKeyPem ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the APNs authentication key environment variable is not set", entry._keyEnvironment } );
                APNSPushSettings settings;
                settings._privateKeyPem   = privateKeyPem;
                settings._keyID           = entry._keyID;
                settings._teamID          = entry._teamID;
                settings._topic           = entry._topic;
                settings._tokenRefreshMin = entry._tokenRefreshMin;
                if ( entry._sendBaseURL.empty() == false )
                {
                    expected<SecureURL> baseURL = SecureURL::parse( entry._sendBaseURL ); // HTTP/2 라 개발 빌드의 평문 루프백도 받지 않는다
                    if ( baseURL.has_value() == false )
                        return unexpected( baseURL.error() );
                    settings._baseURL = std::move( *baseURL );
                }
                vector<uint8>        probeSignature;
                const uint8          probe      = 0;
                const bool           bKeyUsable = game::getSubsystem<INetSecurityProvider>().signData( NetSignatureAlgorithm::EcdsaP256Sha256, settings._privateKeyPem.reveal(), &probe, 1, probeSignature );
                const expected<void> ready      = bKeyUsable ? httpClient.registerHostTLS( settings._baseURL, trustFile, PushProviderConfig::kTrustOption ) // 실패 이유는 등록이 채운다
                                                             : expected<void>{ unexpected( Error{ ErrorKind::InvalidArgument, "the APNs authentication key is not a usable ES256 private key (.p8 PEM)",
                                                                                             entry._keyEnvironment } ) };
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
        outConfig._kind = OnlineProviderFile::readText( entry, "kind" ); // 어느 구조체로 읽을지 정하는 키라 먼저 손으로 읽는다
        if ( PushProviderConfigInternal::findDevKind( outConfig._kind ) != nullptr )
            return OnlineProviderFile::validateKindOnly( entry, outConfig._kind ); // 가짜 제공자는 키가 없다
        // 키 이름 · 오류 칸은 JSONFields 가 로그로 남긴다. 글 칸의 `Required` 는 빈 글도 받으므로 비었는지는 여기서 본다.
        if ( outConfig._kind == FCMPushProvider::kProviderID )
        {
            auto [fcm, bRead] = JSONFields::readProperties<FCMPushEntry>( entry, "push provider fcm" );
            if ( bRead == false || fcm._serviceAccountEnvironment.empty() )
                return unexpected( Error{ ErrorKind::InvalidArgument, "push provider 'fcm' has an unknown, missing or invalid setting (the log names the key)" } );
            outConfig._entry = std::move( fcm );
            return {};
        }
        if ( outConfig._kind != APNSPushProvider::kProviderID )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the push provider kind is unknown (fcm, apns)", outConfig._kind } );
        auto [apns, bRead] = JSONFields::readProperties<APNSPushEntry>( entry, "push provider apns" );
        const bool bEmpty  = apns._keyEnvironment.empty() || apns._keyID.empty() || apns._teamID.empty() || apns._topic.empty();
        if ( bRead == false || bEmpty )
            return unexpected( Error{ ErrorKind::InvalidArgument, "push provider 'apns' has an unknown, missing or invalid setting (the log names the key)" } );
        outConfig._entry = std::move( apns );
        return {};
    }

    expected<unique_ptr<IPushNotificationProvider>> PushProviderConfig::createProvider( const PushProviderConfig& config, string_view trustFile, OnlineProviderClients& clients )
    {
        using Internal                            = PushProviderConfigInternal;
        const LiveOpsDevExtension* const pDevKind = Internal::findDevKind( config._kind ); // 먼저 본다: 가짜 종류의 항목은 기본 항목(FCM)을 든다
        if ( pDevKind != nullptr )
            return expected<unique_ptr<IPushNotificationProvider>>( pDevKind->_pCreateFakePushProvider() );
        const FCMPushEntry* const pFCM = std::get_if<FCMPushEntry>( &config._entry );
        if ( pFCM != nullptr )
            return Internal::createFCM( *pFCM, trustFile, clients );
        // APNs 는 HTTP/2 만 받는다(HTTP/1.1 끝점이 없다). 협상이 `h2` 로 끝나지 않으면 보내지 않게 클라이언트와 요청(`APNSPushProvider::send`)에 같은 값을 적는다.
        return clients.startHTTPClient( HTTPProtocolMode::RequireHTTP2 ).and_then( [&]( OwnedHTTPClient* pClient )
        { return Internal::createAPNS( std::get<APNSPushEntry>( config._entry ), trustFile, *pClient ); } );
    }
} // namespace sw
