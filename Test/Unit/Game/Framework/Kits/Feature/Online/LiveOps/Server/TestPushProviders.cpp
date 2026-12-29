// FCMPushProviderTest · APNSPushProviderTest · PushProviderSetTest: 실제 푸시 제공자의 요청 모양과 응답 대응, 설정 읽기. FCM 은 실제 HTTP 클라이언트가 루프백 망의 가짜 서버와 말한다 — 바깥 서비스는 없다.
// APNs 는 HTTP/2 전용이라 가짜 서버가 없어 요청 만들기와 응답 분류를 정적 함수로 본다. 결과에 따른 재시도 · 기기 지우기는 PushDispatcherTest 가 본다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Network/HTTP/HTTPServer.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/APNSPushProvider.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/FCMPushProvider.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushPayloadUtil.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderFile.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/HTTP/HTTPServerRequestTestAccess.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPushProviders )

using namespace sw;

namespace
{
    /** @struct FCMPushProviderTestAccess @brief `FCMPushProvider` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FCMPushProviderTestAccess
    {
        static constexpr const utf8* kIsValidTopic = "isValidTopic";
        static constexpr const utf8* kMapStatus = "mapStatus";
        static constexpr const utf8* kComputeRetryAfter = "computeRetryAfter";

        static bool               isValidTopic( string_view topic ) { return test::ReflectedMethod<bool( string_view )>::callStatic<FCMPushProvider>( kIsValidTopic, topic ); }
        static PushDeliveryStatus mapStatus( const HTTPClientResponse& response ) { return test::ReflectedMethod<PushDeliveryStatus( const HTTPClientResponse& )>::callStatic<FCMPushProvider>( kMapStatus, response ); }
        static Duration           computeRetryAfter( const HTTPClientResponse& response, UnixMilliseconds now ) { return test::ReflectedMethod<Duration( const HTTPClientResponse&, UnixMilliseconds )>::callStatic<FCMPushProvider>( kComputeRetryAfter, response, now ); }
    };

    /** @struct APNSPushProviderTestAccess @brief `APNSPushProvider` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct APNSPushProviderTestAccess
    {
        static constexpr const utf8* kMakePayloadJSON = "makePayloadJSON";
        static constexpr const utf8* kIsValidDeviceToken = "isValidDeviceToken";
        static constexpr const utf8* kMapStatus = "mapStatus";
        static constexpr const utf8* kComputeRetryAfter = "computeRetryAfter";

        static string             makePayloadJSON( const PushNotificationMessage& message ) { return test::ReflectedMethod<string( const PushNotificationMessage& )>::callStatic<APNSPushProvider>( kMakePayloadJSON, message ); }
        static bool               isValidDeviceToken( string_view token ) { return test::ReflectedMethod<bool( string_view )>::callStatic<APNSPushProvider>( kIsValidDeviceToken, token ); }
        static PushDeliveryStatus mapStatus( const HTTPClientResponse& response ) { return test::ReflectedMethod<PushDeliveryStatus( const HTTPClientResponse& )>::callStatic<APNSPushProvider>( kMapStatus, response ); }
        static Duration           computeRetryAfter( const HTTPClientResponse& response, UnixMilliseconds now ) { return test::ReflectedMethod<Duration( const HTTPClientResponse&, UnixMilliseconds )>::callStatic<APNSPushProvider>( kComputeRetryAfter, response, now ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr uint64           kDeliveryID = 77;

    struct PushTestUtil
    {
        static PushNotificationMessage makeAlert()
        {
            PushNotificationMessage message;
            message._titleKey       = "title.key";
            message._bodyKey        = "body.key";
            message._deepLink       = "mailbox";
            message._arrArgument[0] = "first";
            message._badgeCount     = 3;
            return message;
        }

        /** @brief 제공자가 받은 응답입니다. @p statusCode 가 0 이면 전송 실패다. */
        static HTTPClientResponse makeResponse( int32 statusCode, string_view retryAfter = {}, string_view body = {} )
        {
            HTTPClientResponse response;
            if ( statusCode == 0 )
                response.setTransportFailed( "down" );
            else
                response.setStatusCode( statusCode );
            if ( retryAfter.empty() == false )
                response._listHeader.push_back( HTTPHeader{ "retry-after", string( retryAfter ) } );
            response._bodyBytes.assign( body.data(), body.size() );
            return response;
        }

        static string readText( JSONDocument& document, const utf8* pPath )
        {
            string text;
            (void)document.getRoot().tryGetPathText( pPath, text );
            return text;
        }
    };

    /** @brief 가짜 FCM(토큰 주소와 보내기 주소)과 제공자의 묶음입니다. 선언 순서가 수명이다 — 망이 전송들보다 오래 산다. */
    struct FCMFixture
    {
        LoopbackStreamNetwork       _network{ 7u };
        ManualClock                 _clock{ MonotonicMilliseconds{ 0 } };
        HTTPServer                  _server{ _clock };
        HTTPClient                  _client{ _clock };
        INetSecurityProvider&       _security{ GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() };
        unique_ptr<FCMPushProvider> _pProvider{};
        vector<string>              _listSendPath{};
        vector<string>              _listAuthorization{};
        vector<string>              _listSendBody{};
        string                      _sendBody{};
        string                      _retryAfter{};
        int32                       _sendStatus{ HTTPConstant::kStatusOk };
        int32                       _tokenStatus{ HTTPConstant::kStatusOk };
        int32                       _tokenRequestCount{ 0 };

        /** @param bReadableKey false 면 서비스 계정 키가 PEM 이 아니어서 토큰 요청의 JWT 를 서명하지 못한다. */
        explicit FCMFixture( bool bReadableKey = true )
        {
            string       serviceAccountKey = "not a PEM key";
            NetPublicKey publicKey;
            if ( bReadableKey )
                SW_EXPECT_TRUE( _security.tryMakeSigningKeyPair( NetSignatureAlgorithm::RsaPkcs1SHA256, serviceAccountKey, publicKey ) );
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            HTTPServer::Desc serverSettings;
            serverSettings._requestTimeout = Duration::fromMilliseconds( 60000 );
            SW_EXPECT_TRUE( _server.initialize( _network.createTransport(), transportSettings, serverSettings, SW_DELEGATE_METHOD( HTTPRequestFunction, &FCMFixture::onRequest, this ) ) );
            SW_EXPECT_TRUE( _client.initialize( _network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );
            StringBuilder<constant::buffer::kMax64> baseURLBuilder;
            baseURLBuilder.appendFormat( "http://127.0.0.1:%#", static_cast<int32>( _server.getListenPort() ) );
            const string    baseURL( baseURLBuilder.view() );
            FCMPushProvider::Settings settings;
            settings._credentials._projectID     = "proj";
            settings._credentials._clientEmail   = "a@b";
            settings._credentials._privateKeyPEM = serviceAccountKey;
            StringBuilder<constant::buffer::kMax64> tokenURL;
            tokenURL.appendFormat( "%#/token", baseURL );
            settings._credentials._tokenURL = SecureURL::parseFromConfig( tokenURL.view() ).value(); // 평문 루프백은 개발 빌드만 받는다
            settings._sendURL               = FCMPushProvider::makeSendURL( SecureURL::parseFromConfig( baseURL ).value(), settings._credentials._projectID ).value();
            _pProvider                      = make_unique<FCMPushProvider>( std::move( settings ), &_security, &_client );
        }

        void onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
        {
            string body;
            if ( request._path == "/token" )
            {
                ++_tokenRequestCount;
                body                    = R"({"access_token":"T","expires_in":3600})";
                outResponse._statusCode = _tokenStatus;
            }
            else
            {
                _listSendPath.push_back( request._path );
                const HTTPHeader* pAuthorization = request.findHeader( "Authorization" );
                _listAuthorization.push_back( pAuthorization != nullptr ? pAuthorization->_value : string() );
                _listSendBody.emplace_back( HTTPServerRequestTestAccess::getBodyText( request ) );
                body                    = _sendBody;
                outResponse._statusCode = _sendStatus;
                if ( _retryAfter.empty() == false )
                    outResponse._listHeader.push_back( HTTPHeader{ "Retry-After", _retryAfter } );
            }
            outResponse._bodyBytes.assign( body.begin(), body.end() );
        }

        void poll()
        {
            for ( int32 round = 0; round < 40; ++round )
            {
                _pProvider->update( kNow );
                _server.update();
            }
        }

        /** @brief 기기 하나에 보내고 왕복을 돌린 뒤 결과 하나를 받습니다. */
        PushDeliveryResult send()
        {
            _pProvider->send( kDeliveryID, "device-token", "ko-KR", PushTestUtil::makeAlert(), kNow );
            return take();
        }

        PushDeliveryResult take()
        {
            poll();
            vector<PushDeliveryResult> listResult;
            (void)_pProvider->pollResults( listResult );
            SW_EXPECT_EQUAL( size_t( 1 ), listResult.size() );
            if ( listResult.empty() )
                return PushDeliveryResult{};
            SW_EXPECT_EQUAL( kDeliveryID, listResult[0]._deliveryID );
            return listResult[0];
        }
    };
} // namespace

/** @brief [FCMPushProviderTest] 토큰을 받아 HTTP v1 주소로 Bearer 와 함께 보내고 토큰은 다시 받지 않는다. 몸에 기기 토큰 · 현지화 키 · 앱이 열 화면이 실린다 */
SW_TEST_CASE( FCMPushProviderTest, SendsTheV1RequestWithAnAccessToken )
{
    FCMFixture fixture;
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::Delivered );
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::Delivered );
    SW_EXPECT_EQUAL( 1, fixture._tokenRequestCount );
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._listSendPath.size() );
    SW_EXPECT_EQUAL( string( "/v1/projects/proj/messages:send" ), fixture._listSendPath[0] );
    SW_EXPECT_EQUAL( string( "Bearer T" ), fixture._listAuthorization[0] );

    JSONDocument document;
    SW_REQUIRE_TRUE( document.tryParse( fixture._listSendBody[0] ) );
    SW_EXPECT_EQUAL( string( "device-token" ), PushTestUtil::readText( document, "message.token" ) );
    SW_EXPECT_EQUAL( string( "title.key" ), PushTestUtil::readText( document, "message.android.notification.title_loc_key" ) );
    SW_EXPECT_EQUAL( string( "body.key" ), PushTestUtil::readText( document, "message.apns.payload.aps.alert.loc-key" ) );
    SW_EXPECT_EQUAL( string( "mailbox" ), PushTestUtil::readText( document, "message.data.deep_link" ) );
    SW_EXPECT_EQUAL( string( "first" ), PushTestUtil::readText( document, "message.data.arg0" ) );
}

/** @brief [FCMPushProviderTest] 응답 표(FCM 오류 코드 문서): `errorCode` UNREGISTERED 만 기기를 지우고(404 만으로는 아니다), 429 · 5xx · 전송 실패는 다시 보내며, 그 밖의 4xx 는 다시 보내지 않는다 */
SW_TEST_CASE( FCMPushProviderTest, StatusTable )
{
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 200 ) ) == PushDeliveryStatus::Delivered );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 404 ) ) == PushDeliveryStatus::Rejected ); // 404 만으로는 지우지 않는다(끝점 · 프로젝트 설정 오류일 수 있다)
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 404, "", R"({"error":{"status":"NOT_FOUND","details":[{"errorCode":"UNREGISTERED"}]}})" ) ) == PushDeliveryStatus::InvalidToken );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 400, "", R"({"error":{"message":"token UNREGISTERED?","status":"INVALID_ARGUMENT"}})" ) ) == PushDeliveryStatus::Rejected ); // 글 속 낱말이 아니라 오류 코드를 본다
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 400, "", R"({"error":{"details":[{"errorCode":"UNREGISTERED"}]}})" ) ) == PushDeliveryStatus::InvalidToken );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 400, "", R"({"error":{"status":"INVALID_ARGUMENT"}})" ) ) == PushDeliveryStatus::Rejected );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 429 ) ) == PushDeliveryStatus::RateLimited );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 500 ) ) == PushDeliveryStatus::Transient );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 503 ) ) == PushDeliveryStatus::Transient );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 0 ) ) == PushDeliveryStatus::Transient );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 401 ) ) == PushDeliveryStatus::Rejected );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 403 ) ) == PushDeliveryStatus::Rejected );
}

/** @brief [FCMPushProviderTest] 기다릴 시간: `Retry-After` 를 따르고, 없는 429 는 문서의 최소 1 분이며, 5xx 는 발송기의 백오프에 맡긴다 */
SW_TEST_CASE( FCMPushProviderTest, RetryAfter )
{
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 503, "7" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 7000 ) );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 429, "7" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 7000 ) );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 429, "" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 60000 ) );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 429, "not a number" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 60000 ) );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 503, "" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 0 ) );

    FCMFixture fixture;
    fixture._sendStatus                 = 429;
    fixture._retryAfter                 = "9";
    const PushDeliveryResult result = fixture.send();
    SW_EXPECT_TRUE( result._status == PushDeliveryStatus::RateLimited );
    SW_EXPECT_TRUE( result._retryAfter == sw::Duration::fromSeconds( 9 ) );
}

/** @brief [FCMPushProviderTest] 왕복의 답이 결과가 된다: 몸의 UNREGISTERED 는 InvalidToken, 401 은 Rejected 이고 토큰을 버려 다음 배달이 새로 받는다 */
SW_TEST_CASE( FCMPushProviderTest, ResponsesBecomeResults )
{
    SW_EXPECT_LOG( "FcmPushProvider.FCMRejectedAccessToken" );
    FCMFixture fixture;
    fixture._sendStatus = 400;
    fixture._sendBody   = R"({"error":{"details":[{"errorCode":"UNREGISTERED"}]}})";
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::InvalidToken );
    fixture._sendBody.clear();
    fixture._sendStatus = 503;
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::Transient );

    fixture._sendStatus = HTTPConstant::kStatusUnauthorized;
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::Rejected );
    SW_EXPECT_EQUAL( 1, fixture._tokenRequestCount );
    fixture._sendStatus = HTTPConstant::kStatusOk;
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::Delivered );
    SW_EXPECT_EQUAL( 2, fixture._tokenRequestCount );
}

/** @brief [FCMPushProviderTest] 자격: 토큰 주소의 5xx 는 기다리던 배달이 Transient, 4xx 는 Rejected 이고 서명 실패도 Rejected 다. 토큰이 없으면 보내지 않는다 */
SW_TEST_CASE( FCMPushProviderTest, TokenFailuresEndTheWaitingDeliveries )
{
    SW_EXPECT_LOG( "ServiceAccountTokenSource.AccessTokenRequestService" );
    SW_EXPECT_LOG( "ServiceAccountTokenSource.CouldNotSignToken" );
    SW_EXPECT_LOG( "OpenSSLNetSecurity.CouldNotSign" );
    FCMFixture fixture;
    fixture._tokenStatus = 500;
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::Transient );
    fixture._tokenStatus = 400;
    SW_EXPECT_TRUE( fixture.send()._status == PushDeliveryStatus::Rejected );
    SW_EXPECT_TRUE( fixture._listSendPath.empty() );

    FCMFixture unreadableKey( false );
    SW_EXPECT_TRUE( unreadableKey.send()._status == PushDeliveryStatus::Rejected );
    SW_EXPECT_EQUAL( 0, unreadableKey._tokenRequestCount );
    SW_EXPECT_TRUE( unreadableKey._listSendPath.empty() );
}

/** @brief [FCMPushProviderTest] 토픽: 규칙에 맞는 이름만 `message.topic` 으로 보내고 틀린 이름은 Rejected 다 */
SW_TEST_CASE( FCMPushProviderTest, Topics )
{
    SW_EXPECT_LOG( "FcmPushProvider.FCMTopicNotValid" );
    SW_EXPECT_TRUE( FCMPushProviderTestAccess::isValidTopic( "news-KR_1.~%" ) );
    SW_EXPECT_FALSE( FCMPushProviderTestAccess::isValidTopic( "" ) );
    SW_EXPECT_FALSE( FCMPushProviderTestAccess::isValidTopic( "a b" ) );

    FCMFixture fixture;
    SW_EXPECT_TRUE( fixture._pProvider->supportsTopics() );
    fixture._pProvider->sendToTopic( kDeliveryID, "news", PushTestUtil::makeAlert(), kNow );
    SW_EXPECT_TRUE( fixture.take()._status == PushDeliveryStatus::Delivered );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listSendBody.size() );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.tryParse( fixture._listSendBody[0] ) );
    SW_EXPECT_EQUAL( string( "news" ), PushTestUtil::readText( document, "message.topic" ) );
    SW_EXPECT_TRUE( PushTestUtil::readText( document, "message.token" ).empty() );

    fixture._pProvider->sendToTopic( kDeliveryID, "bad topic", PushTestUtil::makeAlert(), kNow );
    SW_EXPECT_TRUE( fixture.take()._status == PushDeliveryStatus::Rejected );
}

/** @brief [APNSPushProviderTest] 응답 표(애플 문서): 410 만 기기를 지우고, 429 · 5xx · 전송 실패는 다시 보내며, 403 · 400 은 다시 보내지 않는다(`BadDeviceToken` 은 환경이 어긋난 토큰일 수 있어 지우지 않는다) */
SW_TEST_CASE( APNSPushProviderTest, StatusTable )
{
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 200 ) ) == PushDeliveryStatus::Delivered );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 410 ) ) == PushDeliveryStatus::InvalidToken );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 429 ) ) == PushDeliveryStatus::RateLimited );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 500 ) ) == PushDeliveryStatus::Transient );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 503 ) ) == PushDeliveryStatus::Transient );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 0 ) ) == PushDeliveryStatus::Transient );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 400 ) ) == PushDeliveryStatus::Rejected );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 403 ) ) == PushDeliveryStatus::Rejected );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::mapStatus( PushTestUtil::makeResponse( 413 ) ) == PushDeliveryStatus::Rejected );
}

/** @brief [APNSPushProviderTest] 기다릴 시간: `retry-after` 를 따르고, 없는 5xx 는 애플 문서의 15 분이며, 429 는 발송기의 백오프에 맡긴다 */
SW_TEST_CASE( APNSPushProviderTest, RetryAfter )
{
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 429, "5" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 5000 ) );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 503, "" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 900000 ) );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::computeRetryAfter( PushTestUtil::makeResponse( 429, "" ), UnixMilliseconds{ 0 } ) == sw::Duration::fromMilliseconds( 0 ) );
}

/** @brief [APNSPushProviderTest] 본문: 문구가 있으면 현지화 키와 배지를, 없으면 조용한 알림(`content-available`)을 싣는다. 인자와 화면은 사용자 키다 */
SW_TEST_CASE( APNSPushProviderTest, Payload )
{
    const PushNotificationMessage alert = PushTestUtil::makeAlert();
    SW_EXPECT_TRUE( alert.hasAlert() );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.tryParse( APNSPushProviderTestAccess::makePayloadJSON( alert ) ) );
    SW_EXPECT_EQUAL( string( "title.key" ), PushTestUtil::readText( document, "aps.alert.title-loc-key" ) );
    SW_EXPECT_EQUAL( string( "body.key" ), PushTestUtil::readText( document, "aps.alert.loc-key" ) );
    SW_EXPECT_EQUAL( string( "mailbox" ), PushTestUtil::readText( document, "deep_link" ) );
    SW_EXPECT_EQUAL( string( "first" ), PushTestUtil::readText( document, "arg0" ) );

    PushNotificationMessage silent;
    silent._deepLink = "event/x";
    SW_EXPECT_FALSE( silent.hasAlert() );
    JSONDocument silentDocument;
    SW_REQUIRE_TRUE( silentDocument.tryParse( APNSPushProviderTestAccess::makePayloadJSON( silent ) ) );
    SW_EXPECT_TRUE( PushTestUtil::readText( silentDocument, "aps.alert.loc-key" ).empty() );
    int32 contentAvailable = 0;
    SW_EXPECT_TRUE( silentDocument.getRoot().get( "aps" ).readMember( "content-available", Requirement::Optional, contentAvailable ) );
    SW_EXPECT_EQUAL( 1, contentAvailable );
}

/** @brief [APNSPushProviderTest] 경로에 넣을 수 없는 기기 토큰은 보내지 않고 InvalidToken 이고, 서명하지 못하면 오류 로그와 Rejected 다. 둘 다 HTTP 클라이언트에 닿지 않는다 */
SW_TEST_CASE( APNSPushProviderTest, LocalFailuresNeverReachTheNetwork )
{
    SW_EXPECT_LOG( "ApnsPushProvider.CouldNotSignAPNs" );
    SW_EXPECT_LOG( "OpenSSLNetSecurity.CouldNotSign" );
    SW_EXPECT_TRUE( APNSPushProviderTestAccess::isValidDeviceToken( "00ffAA" ) );
    SW_EXPECT_FALSE( APNSPushProviderTestAccess::isValidDeviceToken( "" ) );
    SW_EXPECT_FALSE( APNSPushProviderTestAccess::isValidDeviceToken( "xyz" ) );
    SW_EXPECT_FALSE( APNSPushProviderTestAccess::isValidDeviceToken( "00/../ff" ) );
    SW_EXPECT_FALSE( APNSPushProviderTestAccess::isValidDeviceToken( string( 201, 'a' ) ) );

    APNSPushProvider::Settings settings;
    settings._privateKeyPEM   = "not a PEM key"; // 실제 제공자가 키를 읽지 못해 서명이 진다
    settings._keyID           = "key";
    settings._teamID          = "team";
    settings._topic           = "com.x.game";
    settings._tokenRefreshMin = sw::Duration::fromSeconds( 1200 );
    APNSPushProvider provider( std::move( settings ), &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>(), nullptr ); // 닿으면 null 역참조로 드러난다
    SW_EXPECT_FALSE( provider.supportsTopics() );

    vector<PushDeliveryResult> listResult;
    provider.send( 1, "not hex", "ko-KR", PushTestUtil::makeAlert(), kNow );
    provider.send( 2, "00ff", "ko-KR", PushTestUtil::makeAlert(), kNow );
    SW_EXPECT_EQUAL( 2, provider.pollResults( listResult ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listResult.size() );
    SW_EXPECT_TRUE( listResult[0]._status == PushDeliveryStatus::InvalidToken );
    SW_EXPECT_TRUE( listResult[1]._status == PushDeliveryStatus::Rejected );
}

/** @brief [PushProviderSetTest] 설정 읽기: 종류마다 필수 키가 있고, 모르는 종류 · 모르는 키 · 다른 종류의 키는 오류다. 자격은 환경 변수 이름만 받는다 */
SW_TEST_CASE( PushProviderSetTest, ReadEntry )
{
    const auto read = []( string_view text, PushProviderConfig& outConfig )
    {
        const auto [entry, bEntryRead] = JSONFields::readText<OnlineProviderEntry>( text, "entry" );
        SW_EXPECT_TRUE( bEntryRead );
        return PushProviderConfig::readEntry( entry, outConfig ).has_value();
    };
    {
        PushProviderConfig config;
        SW_EXPECT_TRUE( read( R"({"type":"fcm","serviceAccountEnvironment":"K","sendUrl":"http://x"})", config ) );
        const FCMPushEntry* const pFCM = std::get_if<FCMPushEntry>( &config._entry );
        SW_REQUIRE_TRUE( pFCM != nullptr );
        SW_EXPECT_EQUAL( string( "K" ), pFCM->_serviceAccountEnvironment );
        SW_EXPECT_EQUAL( string( "http://x" ), pFCM->_sendBaseURL );
    }
    {
        PushProviderConfig config;
        SW_EXPECT_TRUE( read( R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","topic":"b","tokenRefreshMin":1200})", config ) );
        const APNSPushEntry* const pAPNS = std::get_if<APNSPushEntry>( &config._entry );
        SW_REQUIRE_TRUE( pAPNS != nullptr );
        SW_EXPECT_EQUAL( string( "b" ), pAPNS->_topic );
        SW_EXPECT_TRUE( Duration::fromSeconds( 1200 ) == pAPNS->_tokenRefreshMin );
        SW_EXPECT_TRUE( read( R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","topic":"b","tokenRefreshMin":2400})", config ) ); // 정기 재서명 간격(40 분)까지
    }
    // 아래 줄들의 거절 로그(키 이름이 든 JSONFields 로그)가 이 구간이 보려는 동작이다.
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "JSONFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" ); // 문자열 "1200"
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    for ( const utf8* pText : {
              R"({"type":"fcm"})",
              R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","tokenRefreshMin":1200})",
              R"({"type":"apns","keyId":"i","teamId":"t","topic":"b","tokenRefreshMin":1200})",
              R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","topic":"b"})",
              R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","topic":"b","tokenRefreshMin":60})",
              R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","topic":"b","tokenRefreshMin":3600})", // 정기 재서명보다 길면 유효한 토큰이 있는데 배달이 멈춘다
              R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","topic":"b","tokenRefreshMin":"1200"})",
              R"({"type":"other"})",
              R"({"serviceAccountEnvironment":"K"})",
              R"({"type":"fcm","serviceAccountEnvironment":"K","typo":"x"})",
              R"({"type":"fcm","serviceAccountEnvironment":"K","topic":"b"})",
              R"({"type":"apns","keyEnvironment":"K","keyId":"i","teamId":"t","topic":"b","tokenRefreshMin":1200,"tokenUrl":"x"})",
          } )
    {
        PushProviderConfig config;
        SW_EXPECT_FALSE_MSG( read( pText, config ), pText );
    }
}

SW_TEST_FILE_END()
