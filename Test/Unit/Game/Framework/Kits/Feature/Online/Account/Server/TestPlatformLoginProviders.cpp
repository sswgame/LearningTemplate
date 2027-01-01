// OIDCLoginProviderTest · ProfileAPILoginProviderTest · AppleLoginProviderTest — 외부 로그인 제공자 본체의 요청 모양과 응답 대응.
// 실제 HTTP 클라이언트가 루프백 망의 가짜 제공자 서버와 말한다 — 바깥 서비스는 없다. 서명은 실제 OpenSSL 제공자가 픽스처마다 만든 키로 하고, JWKS 는 그 공개 키를 싣는다.
// 애플 주소 · 폼 이름은 애플 문서(Sign in with Apple REST API — Generate and validate tokens, Revoke tokens, 2026-11-07 대조)와 같게 비교한다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Encoding/Base64Util.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Clock.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Network/HTTP/HTTPServer.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/OIDCLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/ProfileAPILoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/AppleLoginProvider.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/UnverifiedJWT.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/HTTP/HTTPServerRequestTestAccess.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPlatformLoginProviders )

using namespace sw;

namespace
{
    /** @struct ProfileAPILoginProviderTestAccess @brief `ProfileAPILoginProvider` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProfileAPILoginProviderTestAccess
    {
        static constexpr const utf8* kMakeRequestURL = "makeRequestURL";

        static string makeRequestURL( const ProfileAPILoginProvider& self, string_view ticket ) { return test::ReflectedMethod<string( string_view )>::call( self, kMakeRequestURL, ticket ); }
    };

    /** @struct AppleLoginProviderTestAccess @brief `AppleLoginProvider` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AppleLoginProviderTestAccess
    {
        static constexpr const utf8* kMakeClientSecret = "makeClientSecret";

        static SecretText makeClientSecret( AppleLoginProvider& self, UnixMilliseconds now ) { return test::ReflectedMethod<SecretText( UnixMilliseconds )>::call( self, kMakeClientSecret, now ); }
    };

    /** @struct JWKSKeyCacheTestAccess @brief `JWKSKeyCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct JWKSKeyCacheTestAccess
    {
        static string writeJWK( const NetPublicKey& publicKey, string_view keyID )
        {
            string     jwk;
            JSONWriter writer{ jwk };
            writer.beginObject();
            writer.key( "kid" );
            writer.valueString( keyID );
            writer.key( "use" );
            writer.valueString( "sig" );
            if ( publicKey._algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256 )
            {
                writer.key( "kty" );
                writer.valueString( "RSA" );
                writer.key( "alg" );
                writer.valueString( "RS256" );
                writer.key( "n" );
                writer.valueString( Base64Util::encode( publicKey._modulus.data(), publicKey._modulus.size(), Base64Util::Alphabet::URLSafe ) );
                writer.key( "e" );
                writer.valueString( Base64Util::encode( publicKey._exponent.data(), publicKey._exponent.size(), Base64Util::Alphabet::URLSafe ) );
            }
            else
            {
                writer.key( "kty" );
                writer.valueString( "EC" );
                writer.key( "alg" );
                writer.valueString( "ES256" );
                writer.key( "crv" );
                writer.valueString( "P-256" );
                writer.key( "x" );
                writer.valueString( Base64Util::encode( publicKey._x.data(), publicKey._x.size(), Base64Util::Alphabet::URLSafe ) );
                writer.key( "y" );
                writer.valueString( Base64Util::encode( publicKey._y.data(), publicKey._y.size(), Base64Util::Alphabet::URLSafe ) );
            }
            writer.endObject();
            return jwk;
        }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr const utf8*      kIssuer   = "https://issuer.test";
    constexpr const utf8*      kClientID = "game-client";

    constexpr const utf8* kKeyCacheField      = "_keyCache";      ///< `OIDCLoginProvider` 의 `PROPERTY( NoSave )` 칸
    constexpr const utf8* kJWKSFetchCountField = "_jwksFetchCount"; ///< 같은 형식의 `PROPERTY( NoSave )` 칸

    /** @brief 가짜 제공자 서버 하나(경로마다 상태 · 몸)와 HTTP 클라이언트 둘(JWKS 용, 애플 교환 · 철회 용)입니다. 선언 순서가 수명이다 — 망이 전송들보다 오래 산다. */
    struct ProviderHTTPFixture
    {
        LoopbackStreamNetwork     _network{ 11u };
        ManualClock               _clock{ MonotonicMilliseconds{ 0 } };
        HTTPServer                _server{ _clock };
        HTTPClient                _client{ _clock };
        HTTPClient                _appleClient{ _clock };
        INetSecurityProvider&     _security{ GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() };
        string                    _issuerKeyPEM{}; ///< 가짜 발급자의 RS256 비밀 키. 공개 키는 JWKS 의 `kid-1` 이다
        NetPublicKey              _issuerKey{};
        vector<HTTPServerRequest> _listRequest{};
        string                    _baseURL{};
        string                    _jwksBody{};
        string                    _profileBody{};
        string                    _tokenBody{};
        string                    _revokeBody{};
        int32                     _jwksStatus{ HTTPConstant::kStatusOk };
        int32                     _profileStatus{ HTTPConstant::kStatusOk };
        int32                     _tokenStatus{ HTTPConstant::kStatusOk };
        int32                     _revokeStatus{ HTTPConstant::kStatusOk };

        ProviderHTTPFixture()
        {
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            HTTPServer::Desc serverSettings;
            serverSettings._requestTimeout = Duration::fromMilliseconds( 60000 );
            SW_EXPECT_TRUE( _server.initialize( _network.createTransport(), transportSettings, serverSettings, SW_DELEGATE_METHOD( HTTPRequestFunction, &ProviderHTTPFixture::onRequest, this ) ) );
            SW_EXPECT_TRUE( _client.initialize( _network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );
            SW_EXPECT_TRUE( _appleClient.initialize( _network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );
            StringBuilder<constant::buffer::kMax64> baseURL;
            baseURL.appendFormat( "http://127.0.0.1:%#", static_cast<int32>( _server.getListenPort() ) );
            _baseURL = baseURL.toString();
            SW_EXPECT_TRUE( _security.tryMakeSigningKeyPair( NetSignatureAlgorithm::RsaPkcs1SHA256, _issuerKeyPEM, _issuerKey ) );
            StringBuilder<constant::buffer::kMax2048> jwks;
            jwks.appendFormat( "{\"keys\":[%#]}", JWKSKeyCacheTestAccess::writeJWK( _issuerKey, "kid-1" ) );
            _jwksBody = jwks.toString();
        }

        void onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
        {
            HTTPServerRequest& record = _listRequest.emplace_back(); // 몸은 복사되지 않는 형식이라 칸마다 옮겨 적는다
            record._listHeader        = request._listHeader;
            record._listQuery         = request._listQuery;
            record._bodyBytes.assign( request._bodyBytes.data(), request._bodyBytes.size() );
            record._path   = request._path;
            record._method = request._method;
            string body;
            if ( request._path == "/jwks" )
            {
                body                    = _jwksBody;
                outResponse._statusCode = _jwksStatus;
            }
            else if ( request._path == "/auth/token" )
            {
                body                    = _tokenBody;
                outResponse._statusCode = _tokenStatus;
            }
            else if ( request._path == "/auth/revoke" )
            {
                body                    = _revokeBody;
                outResponse._statusCode = _revokeStatus;
            }
            else
            {
                body                    = _profileBody;
                outResponse._statusCode = _profileStatus;
            }
            outResponse._bodyBytes.assign( body.begin(), body.end() );
        }

        /** @brief 제공자와 서버를 번갈아 돌려 왕복을 끝냅니다. */
        void poll( IPlatformLoginProvider& provider, UnixMilliseconds now = kNow )
        {
            for ( int32 round = 0; round < 40; ++round )
            {
                provider.update( now );
                _server.update();
            }
        }

        /** @brief 티켓 하나를 확인하고 결과 하나를 받습니다. */
        PlatformLoginVerification verify( IPlatformLoginProvider& provider, string_view ticket, UnixMilliseconds now = kNow )
        {
            const uint64 verificationID = provider.submitVerification( SecretBytes( ticket.data(), ticket.size() ), now );
            poll( provider, now );
            vector<PlatformLoginVerification> listVerification;
            (void)provider.pollVerifications( listVerification );
            SW_EXPECT_EQUAL( size_t( 1 ), listVerification.size() );
            if ( listVerification.empty() )
                return PlatformLoginVerification{};
            SW_EXPECT_EQUAL( verificationID, listVerification[0]._verificationID );
            return listVerification[0];
        }

        int32 countRequests( string_view path ) const
        {
            int32 count = 0;
            for ( const HTTPServerRequest& request : _listRequest )
            {
                count += request._path == path ? 1 : 0;
            }
            return count;
        }

        const HTTPServerRequest* findLastRequest( string_view path ) const
        {
            for ( size_t index = _listRequest.size(); index > 0; --index )
            {
                if ( _listRequest[index - 1]._path == path )
                    return &_listRequest[index - 1];
            }
            return nullptr;
        }
    };

    /** @brief 토큰 본문의 클레임입니다. 빈 글은 싣지 않습니다. */
    struct TokenClaims
    {
        string _issuer{ kIssuer };
        string _audience{ kClientID };
        string _subject{ "player-7" };
        string _nonce{};
        string _name{};
        int64  _expiresAtSec{ kNow.toSeconds() + 3600 };
    };

    struct PlatformLoginProviderTestUtil
    {
        /** @brief 픽스처의 발급자 키(RS256)로 서명한 ID 토큰입니다. */
        static string makeIDToken( const ProviderHTTPFixture& fixture, const TokenClaims& claims, string_view keyID = "kid-1" )
        {
            return makeIDTokenSignedBy( fixture._security, fixture._issuerKeyPEM, claims, keyID );
        }

        /** @brief @p privateKeyPEM 으로 서명한 ID 토큰입니다. JWKS 에 없는 키로 서명하면 서명이 틀린 토큰이 된다. */
        static string makeIDTokenSignedBy( INetSecurityProvider& security, string_view privateKeyPEM, const TokenClaims& claims, string_view keyID = "kid-1" )
        {
            JSONWriter writer;
            writer.beginObject();
            writer.key( "iss" );
            writer.valueString( claims._issuer );
            writer.key( "aud" );
            writer.valueString( claims._audience );
            writer.key( "sub" );
            writer.valueString( claims._subject );
            writer.key( "exp" );
            writer.valueInt( claims._expiresAtSec );
            if ( claims._nonce.empty() == false )
            {
                writer.key( "nonce" );
                writer.valueString( claims._nonce );
            }
            if ( claims._name.empty() == false )
            {
                writer.key( "name" );
                writer.valueString( claims._name );
            }
            writer.endObject();
            const optional<JSONText> payload = writer.finish();
            SW_EXPECT_TRUE( payload.has_value() );
            string compact;
            if ( payload.has_value() )
                SW_EXPECT_TRUE( JWTUtil::tryMakeSigned( security, NetSignatureAlgorithm::RsaPkcs1SHA256, keyID, *payload, privateKeyPEM, compact ) );
            return compact;
        }

        static PlatformLoginProviderConfig makeOIDCSettings( const ProviderHTTPFixture& fixture )
        {
            PlatformLoginProviderConfig settings;
            settings._name   = "oidc_test";
            settings._type   = PlatformLoginProviderType::OIDC;
            settings._issuer = kIssuer;
            StringBuilder<constant::buffer::kMax128> jwksURL;
            jwksURL.appendFormat( "%#/jwks", fixture._baseURL );
            settings._jwksURL         = SecureURL::parseFromConfig( jwksURL.view() ).value(); // 평문 루프백은 개발 빌드만 받는다
            settings._listClientID    = { kClientID };
            settings._displayNamePath = "name";
            return settings;
        }

        /** @brief 폼 몸(`이름=값&…`)에서 값 하나를 찾습니다. 없으면 빈 글입니다. */
        static string findForm( const HTTPServerRequest& request, string_view name )
        {
            vector<HTTPHeader> listPair;
            if ( HTTPHeader::decodeForm( HTTPServerRequestTestAccess::getBodyText( request ), listPair ) == false )
                return {};
            for ( const HTTPHeader& pair : listPair )
            {
                if ( pair._name == name )
                    return pair._value;
            }
            return {};
        }

        static string findHeader( const HTTPServerRequest& request, string_view name )
        {
            const HTTPHeader* pHeader = request.findHeader( name );
            return pHeader != nullptr ? pHeader->_value : string();
        }
    };

    using TestUtil = PlatformLoginProviderTestUtil;

    /** @brief 애플 제공자(교환 · 철회 주소는 가짜 서버)와 그 서버입니다. */
    struct AppleFixture
    {
        ProviderHTTPFixture            _http{};
        PlatformLoginProviderConfig    _settings{};
        string                         _clientKeyPEM{}; ///< client secret 을 서명하는 .p8 자리의 ES256 키
        NetPublicKey                   _clientKey{};
        unique_ptr<AppleLoginProvider> _pProvider{};

        AppleFixture()
        {
            SW_EXPECT_TRUE( _http._security.tryMakeSigningKeyPair( NetSignatureAlgorithm::EcdsaP256Sha256, _clientKeyPEM, _clientKey ) );
            PlatformLoginProviderConfig& settings = _settings;
            settings                              = TestUtil::makeOIDCSettings( _http );
            settings._name                        = "apple";
            settings._type                        = PlatformLoginProviderType::AppleSignIn;
            settings._listClientID                = { "com.example.game", "com.example.web" };
            settings._teamID                      = "TEAM123";
            settings._signingKeyID                = "KEY456";
            StringBuilder<constant::buffer::kMax128> tokenURL;
            tokenURL.appendFormat( "%#/auth/token", _http._baseURL );
            StringBuilder<constant::buffer::kMax128> revokeURL;
            revokeURL.appendFormat( "%#/auth/revoke", _http._baseURL );
            settings._tokenURL  = SecureURL::parseFromConfig( tokenURL.view() ).value();
            settings._revokeURL = SecureURL::parseFromConfig( revokeURL.view() ).value();
            _pProvider          = make_unique<AppleLoginProvider>( settings, SecretText( _clientKeyPEM ), &_http._security, &_http._client, &_http._appleClient );
        }

        string makeIDToken( string_view nonce = {} )
        {
            TokenClaims claims;
            claims._audience = "com.example.game";
            claims._nonce    = string( nonce );
            return TestUtil::makeIDToken( _http, claims );
        }

        PlatformLoginRevocation revoke( string_view linkSecret )
        {
            const uint64 revocationID = _pProvider->submitRevocation( linkSecret, kNow );
            _http.poll( *_pProvider );
            vector<PlatformLoginRevocation> listRevocation;
            (void)_pProvider->pollRevocations( listRevocation );
            SW_EXPECT_EQUAL( size_t( 1 ), listRevocation.size() );
            if ( listRevocation.empty() )
                return PlatformLoginRevocation{};
            SW_EXPECT_EQUAL( revocationID, listRevocation[0]._revocationID );
            return listRevocation[0];
        }
    };
} // namespace

/** @brief [OIDCLoginProviderTest] 처음 확인에서 JWKS 를 한 번 받아 서명 키를 찾고, 주체 · 표시 이름을 돌려준다. 다음 토큰은 캐시로 확인한다 */
SW_TEST_CASE( OIDCLoginProviderTest, VerifiesWithFetchedKeysAndCachesThem )
{
    ProviderHTTPFixture fixture;
    OIDCLoginProvider   provider( TestUtil::makeOIDCSettings( fixture ), &fixture._security, &fixture._client );

    TokenClaims claims;
    claims._name                                 = "Kim";
    const PlatformLoginVerification verification = fixture.verify( provider, TestUtil::makeIDToken( fixture, claims ) );
    SW_EXPECT_TRUE( verification.isVerified() );
    SW_EXPECT_EQUAL( string( "player-7" ), verification._subject );
    SW_EXPECT_EQUAL( string( "Kim" ), verification._displayName );
    SW_EXPECT_TRUE( verification._linkSecret.empty() );
    SW_EXPECT_TRUE( fixture.verify( provider, TestUtil::makeIDToken( fixture, TokenClaims{} ) ).isVerified() );

    SW_EXPECT_EQUAL( 1, fixture.countRequests( "/jwks" ) );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( provider, kJWKSFetchCountField ) );
    const HTTPServerRequest* pFetch = fixture.findLastRequest( "/jwks" );
    SW_REQUIRE_TRUE( pFetch != nullptr );
    SW_EXPECT_TRUE( pFetch->_method == HTTPMethod::Get );
    SW_EXPECT_EQUAL( string( "application/json" ), TestUtil::findHeader( *pFetch, "Accept" ) );
}

/** @brief [OIDCLoginProviderTest] 다른 발급자 · 다른 대상 · 지난 토큰 · 깨진 토큰은 거절이고, nonce 를 요구하면 티켓의 nonce 와 토큰의 nonce 가 같아야 한다 */
SW_TEST_CASE( OIDCLoginProviderTest, RejectsClaimsThatDoNotMatch )
{
    ProviderHTTPFixture         fixture;
    PlatformLoginProviderConfig settings = TestUtil::makeOIDCSettings( fixture );
    settings._bRequireNonce              = SW_TRUE;
    OIDCLoginProvider provider( settings, &fixture._security, &fixture._client );

    TokenClaims withNonce;
    withNonce._nonce                                = "n-1";
    const string                              token = TestUtil::makeIDToken( fixture, withNonce );
    StringBuilder<constant::buffer::kMax2048> ticket1;
    ticket1.appendFormat( "%#|n-1", token );
    SW_EXPECT_TRUE( fixture.verify( provider, ticket1.view() ).isVerified() );
    StringBuilder<constant::buffer::kMax2048> ticket2;
    ticket2.appendFormat( "%#|n-2", token );
    SW_EXPECT_TRUE( fixture.verify( provider, ticket2.view() )._bRejected == SW_TRUE );
    SW_EXPECT_TRUE( fixture.verify( provider, token )._bRejected == SW_TRUE ); // 티켓에 nonce 가 없다

    TokenClaims otherIssuer = withNonce;
    otherIssuer._issuer     = "https://evil.test";
    StringBuilder<constant::buffer::kMax2048> otherIssuerTicket;
    otherIssuerTicket.appendFormat( "%#|n-1", TestUtil::makeIDToken( fixture, otherIssuer ) );
    SW_EXPECT_TRUE( fixture.verify( provider, otherIssuerTicket.view() )._bRejected == SW_TRUE );
    TokenClaims otherAudience = withNonce;
    otherAudience._audience   = "other-client";
    StringBuilder<constant::buffer::kMax2048> otherAudienceTicket;
    otherAudienceTicket.appendFormat( "%#|n-1", TestUtil::makeIDToken( fixture, otherAudience ) );
    SW_EXPECT_TRUE( fixture.verify( provider, otherAudienceTicket.view() )._bRejected == SW_TRUE );
    TokenClaims expired   = withNonce;
    expired._expiresAtSec = kNow.toSeconds() - 3600;
    StringBuilder<constant::buffer::kMax2048> expiredTicket;
    expiredTicket.appendFormat( "%#|n-1", TestUtil::makeIDToken( fixture, expired ) );
    SW_EXPECT_TRUE( fixture.verify( provider, expiredTicket.view() )._bRejected == SW_TRUE );
    string       otherKeyPEM; // 같은 kid 를 달았지만 JWKS 의 키가 아닌 키로 서명한 토큰이다
    NetPublicKey otherKey;
    SW_REQUIRE_TRUE( fixture._security.tryMakeSigningKeyPair( NetSignatureAlgorithm::RsaPkcs1SHA256, otherKeyPEM, otherKey ) );
    StringBuilder<constant::buffer::kMax2048> otherKeyTicket;
    otherKeyTicket.appendFormat( "%#|n-1", TestUtil::makeIDTokenSignedBy( fixture._security, otherKeyPEM, withNonce ) );
    SW_EXPECT_TRUE( fixture.verify( provider, otherKeyTicket.view() )._bRejected == SW_TRUE );
    const PlatformLoginVerification malformed = fixture.verify( provider, "not-a-token|n-1" );
    SW_EXPECT_TRUE( malformed._bRejected == SW_TRUE );
    SW_EXPECT_TRUE( malformed._subject.empty() );
}

/** @brief [OIDCLoginProviderTest] 받은 JWKS 에도 없는 kid 는 거절이고, JWKS 를 받지 못했으면 쓸 수 없음(다시 시도)이다 */
SW_TEST_CASE( OIDCLoginProviderTest, UnknownKeyIsRejectedAndUnreachableJWKSIsUnavailable )
{
    {
        ProviderHTTPFixture             fixture;
        OIDCLoginProvider               provider( TestUtil::makeOIDCSettings( fixture ), &fixture._security, &fixture._client );
        const PlatformLoginVerification unknownKey = fixture.verify( provider, TestUtil::makeIDToken( fixture, TokenClaims{}, "kid-rotated" ) );
        SW_EXPECT_TRUE( unknownKey._bRejected == SW_TRUE );
        SW_EXPECT_TRUE( unknownKey._bUnavailable == SW_FALSE );
        SW_EXPECT_EQUAL( 1, fixture.countRequests( "/jwks" ) ); // 받는 중에 온 모르는 kid 는 그 받기를 기다린다 — 따로 받지 않는다
    }
    {
        ProviderHTTPFixture fixture;
        fixture._jwksStatus = HTTPConstant::kStatusServerError;
        OIDCLoginProvider provider( TestUtil::makeOIDCSettings( fixture ), &fixture._security, &fixture._client );
        SW_EXPECT_LOG( "OIDCLoginProvider.JWKSFetchFailed" );
        const PlatformLoginVerification unreachable = fixture.verify( provider, TestUtil::makeIDToken( fixture, TokenClaims{} ) );
        SW_EXPECT_TRUE( unreachable._bUnavailable == SW_TRUE );
        SW_EXPECT_TRUE( unreachable._bRejected == SW_FALSE );
        SW_EXPECT_FALSE( test::ReflectedFieldRead::readReference<JWKSKeyCache>( provider, kKeyCacheField ).hasKeys() );
    }
}

/** @brief [OIDCLoginProviderTest] 벽시계가 되돌아가도 JWKS 를 다시 받는다 — 서면 되돌린 시간만큼 새 키로 서명한 로그인이 거절된다 */
SW_TEST_CASE( OIDCLoginProviderTest, ClockSteppingBackStillRefetchesKeys )
{
    ProviderHTTPFixture fixture;
    OIDCLoginProvider   provider( TestUtil::makeOIDCSettings( fixture ), &fixture._security, &fixture._client );
    SW_EXPECT_TRUE( fixture.verify( provider, TestUtil::makeIDToken( fixture, TokenClaims{} ) ).isVerified() );
    SW_EXPECT_EQUAL( 1, fixture.countRequests( "/jwks" ) );
    const UnixMilliseconds stepped = kNow - Duration::fromSeconds( 60 );
    SW_EXPECT_TRUE( fixture.verify( provider, TestUtil::makeIDToken( fixture, TokenClaims{}, "kid-rotated" ), stepped )._bRejected == SW_TRUE );
    SW_EXPECT_EQUAL( 2, fixture.countRequests( "/jwks" ) );
}

/** @brief [ProfileAPILoginProviderTest] 액세스 토큰을 Bearer 로 토큰 정보 주소에 보내고, 받은 앱 id 를 확인한 뒤 점 경로의 주체 · 표시 이름을 읽는다 */
SW_TEST_CASE( ProfileAPILoginProviderTest, ReadsSubjectFromTheProfile )
{
    ProviderHTTPFixture         fixture;
    PlatformLoginProviderConfig settings;
    settings._name = "profile_test";
    settings._type = PlatformLoginProviderType::AccessTokenProfile;
    StringBuilder<constant::buffer::kMax128> profileURL;
    profileURL.appendFormat( "%#/v1/nid/me", fixture._baseURL );
    settings._profileURL      = SecureURL::parseFromConfig( profileURL.view() ).value();
    settings._subjectPath     = "response.id";
    settings._displayNamePath = "response.nickname";
    settings._audiencePath    = "app_id";
    settings._listClientID    = { "1234" };
    ProfileAPILoginProvider provider( settings, &fixture._client );
    fixture._profileBody = R"({"app_id":1234,"response":{"id":"naver-9","nickname":"Lee"}})";

    const PlatformLoginVerification verification = fixture.verify( provider, "access-token-1" );
    SW_EXPECT_TRUE( verification.isVerified() );
    SW_EXPECT_EQUAL( string( "naver-9" ), verification._subject );
    SW_EXPECT_EQUAL( string( "Lee" ), verification._displayName );
    const HTTPServerRequest* pRequest = fixture.findLastRequest( "/v1/nid/me" );
    SW_REQUIRE_TRUE( pRequest != nullptr );
    SW_EXPECT_TRUE( pRequest->_method == HTTPMethod::Get );
    SW_EXPECT_EQUAL( string( "Bearer access-token-1" ), TestUtil::findHeader( *pRequest, "Authorization" ) );
    SW_EXPECT_EQUAL( string( "application/json" ), TestUtil::findHeader( *pRequest, "Accept" ) );
}

/** @brief [ProfileAPILoginProviderTest] 다른 앱이 받은 토큰 · 앱 id 없는 응답 · 401 · 403 · 주체 없는 200 은 거절이고, 5xx · 깨진 JSON 은 쓸 수 없음이다 */
SW_TEST_CASE( ProfileAPILoginProviderTest, MapsStatusAndBodyToRejectedOrUnavailable )
{
    ProviderHTTPFixture         fixture;
    PlatformLoginProviderConfig settings;
    settings._name = "profile_test";
    settings._type = PlatformLoginProviderType::AccessTokenProfile;
    StringBuilder<constant::buffer::kMax128> profileURL;
    profileURL.appendFormat( "%#/me", fixture._baseURL );
    settings._profileURL   = SecureURL::parseFromConfig( profileURL.view() ).value();
    settings._subjectPath  = "response.id";
    settings._audiencePath = "app_id";
    settings._listClientID = { "1234" };
    ProfileAPILoginProvider provider( settings, &fixture._client );

    fixture._profileStatus = HTTPConstant::kStatusOk;
    fixture._profileBody   = R"({"app_id":9999,"response":{"id":"victim"}})"; // 다른 앱이 받은 토큰(치환)
    SW_EXPECT_TRUE( fixture.verify( provider, "t" )._bRejected == SW_TRUE );
    fixture._profileBody = R"({"response":{"id":"victim"}})"; // 앱 id 가 없다
    SW_EXPECT_TRUE( fixture.verify( provider, "t" )._bRejected == SW_TRUE );

    fixture._profileStatus = HTTPConstant::kStatusUnauthorized;
    SW_EXPECT_TRUE( fixture.verify( provider, "t" )._bRejected == SW_TRUE );
    fixture._profileStatus = HTTPConstant::kStatusForbidden;
    SW_EXPECT_TRUE( fixture.verify( provider, "t" )._bRejected == SW_TRUE );
    fixture._profileStatus = HTTPConstant::kStatusOk;
    fixture._profileBody   = R"({"response":{}})";
    SW_EXPECT_TRUE( fixture.verify( provider, "t" )._bRejected == SW_TRUE );
    fixture._profileBody = "not json";
    SW_EXPECT_TRUE( fixture.verify( provider, "t" )._bUnavailable == SW_TRUE );
    fixture._profileStatus                     = HTTPConstant::kStatusServerError;
    fixture._profileBody                       = R"({"app_id":1234,"response":{"id":"x"}})";
    const PlatformLoginVerification failed = fixture.verify( provider, "t" );
    SW_EXPECT_TRUE( failed._bUnavailable == SW_TRUE );
    SW_EXPECT_TRUE( failed._subject.empty() );
}

/** @brief [ProfileAPILoginProviderTest] 키 · 티켓 · 받을 서비스 이름(identity)을 쿼리 인자로 덧붙여(주소에 `?` 가 있으면 `&`) 보내고, 결과 글이 성공 값이면 주체를 읽는다 — 스팀 AuthenticateUserTicket 모양 */
SW_TEST_CASE( ProfileAPILoginProviderTest, TicketQuerySendsKeyAndTicketAndReadsTheResult )
{
    ProviderHTTPFixture         fixture;
    PlatformLoginProviderConfig settings;
    settings._name = "steam";
    settings._type = PlatformLoginProviderType::TicketQuery;
    StringBuilder<constant::buffer::kMax128> profileURL;
    profileURL.appendFormat( "%#/ISteamUserAuth/AuthenticateUserTicket/v1/?appid=480", fixture._baseURL );
    settings._profileURL    = SecureURL::parseFromConfig( profileURL.view() ).value();
    settings._ticketParam   = "ticket";
    settings._keyParam      = "key";
    settings._identityParam = "identity";
    settings._identity      = "swlogin";
    settings._resultPath    = "response.params.result";
    settings._resultValue   = "OK";
    settings._subjectPath   = "response.params.steamid";
    ProfileAPILoginProvider                  provider( settings, &fixture._client, "SECRETKEY" );
    StringBuilder<constant::buffer::kMax256> expectedURL;
    expectedURL.appendFormat( "%#/ISteamUserAuth/AuthenticateUserTicket/v1/?appid=480&key=SECRETKEY&ticket=AB12&identity=swlogin", fixture._baseURL );
    SW_EXPECT_EQUAL( expectedURL.toString(), ProfileAPILoginProviderTestAccess::makeRequestURL( provider, "AB12" ) );

    fixture._profileBody                             = R"({"response":{"params":{"result":"OK","steamid":"76561197960287930"}}})";
    const PlatformLoginVerification verification = fixture.verify( provider, "AB12" );
    SW_EXPECT_TRUE( verification.isVerified() );
    SW_EXPECT_EQUAL( string( "76561197960287930" ), verification._subject );
    const HTTPServerRequest* pRequest = fixture.findLastRequest( "/ISteamUserAuth/AuthenticateUserTicket/v1/" );
    SW_REQUIRE_TRUE( pRequest != nullptr );
    const HTTPHeader* pApp      = pRequest->findQuery( "appid" );
    const HTTPHeader* pKey      = pRequest->findQuery( "key" );
    const HTTPHeader* pTicket   = pRequest->findQuery( "ticket" );
    const HTTPHeader* pIdentity = pRequest->findQuery( "identity" );
    SW_REQUIRE_TRUE( pApp != nullptr && pKey != nullptr && pTicket != nullptr && pIdentity != nullptr );
    SW_EXPECT_EQUAL( string( "480" ), pApp->_value );
    SW_EXPECT_EQUAL( string( "SECRETKEY" ), pKey->_value );
    SW_EXPECT_EQUAL( string( "AB12" ), pTicket->_value );
    SW_EXPECT_EQUAL( string( "swlogin" ), pIdentity->_value ); // 클라이언트가 GetAuthTicketForWebApi 에 넘긴 이름과 같아야 스팀이 받는다

    fixture._profileBody = R"({"response":{"error":{"errorcode":101,"errordesc":"Invalid ticket"}}})";
    SW_EXPECT_TRUE( fixture.verify( provider, "AB12" )._bRejected == SW_TRUE );
    fixture._profileBody = R"({"response":{"params":{"result":"Denied","steamid":"7"}}})";
    SW_EXPECT_TRUE( fixture.verify( provider, "AB12" )._bRejected == SW_TRUE );
    fixture._profileStatus = HTTPConstant::kStatusForbidden;
    SW_EXPECT_TRUE( fixture.verify( provider, "AB12" )._bRejected == SW_TRUE );
    fixture._profileStatus = HTTPConstant::kStatusServerError;
    SW_EXPECT_TRUE( fixture.verify( provider, "AB12" )._bUnavailable == SW_TRUE );
}

/** @brief [ProfileAPILoginProviderTest] 쿼리에 실을 수 없는 티켓은 묻지 않고 거절하고(인자 끼워 넣기 차단), 키 환경 변수가 없으면 제공자를 만들지 않는다 */
SW_TEST_CASE( ProfileAPILoginProviderTest, TicketQueryUnsafeTicketAndMissingKeyAreRefused )
{
    SW_EXPECT_TRUE( ProfileAPILoginProvider::isQuerySafe( "aZ09-_." ) );
    SW_EXPECT_FALSE( ProfileAPILoginProvider::isQuerySafe( "" ) );
    SW_EXPECT_FALSE( ProfileAPILoginProvider::isQuerySafe( "a&key=x" ) );
    SW_EXPECT_FALSE( ProfileAPILoginProvider::isQuerySafe( "a b" ) );

    ProviderHTTPFixture         fixture;
    PlatformLoginProviderConfig settings;
    settings._name = "steam";
    settings._type = PlatformLoginProviderType::TicketQuery;
    StringBuilder<constant::buffer::kMax128> profileURL;
    profileURL.appendFormat( "%#/verify", fixture._baseURL );
    settings._profileURL    = SecureURL::parseFromConfig( profileURL.view() ).value();
    settings._ticketParam   = "ticket";
    settings._keyParam      = "key";
    settings._identityParam = "identity";
    settings._identity      = "swlogin";
    settings._resultPath    = "result";
    settings._resultValue   = "OK";
    ProfileAPILoginProvider provider( settings, &fixture._client, "K" );
    SW_EXPECT_TRUE( fixture.verify( provider, "AB&key=evil" )._bRejected == SW_TRUE );
    SW_EXPECT_TRUE( fixture._listRequest.empty() );

    settings._keySecretEnvironment = "SW_TEST_LOGIN_KEY_THAT_IS_NEVER_SET_3F7A";
    SW_EXPECT_LOG( "Server.SecretNotSet" );
    SW_EXPECT_LOG( "ProfileAPILoginProvider.LoginProviderKeyEnvironment" );
    SW_EXPECT_TRUE( ProfileAPILoginProvider::create( settings, &fixture._client ) == nullptr );
}

/**
 * @brief [ProfileAPILoginProviderTest] 설정 값이 요청 주소를 깨뜨리면(조각 `#`) 비밀 키를 싣고 보내지 않고, 오류 로그와 닿지 못함으로 끝낸다
 * @details 변이: 같은 출처 검사가 실패하면 빈 주소로 바꿔 전송 실패처럼 보이게 하던 결함이다. 원인이 로그에 남지 않았다.
 */
SW_TEST_CASE( ProfileAPILoginProviderTest, TicketQueryURLOutsideTheProfileURLIsNotSent )
{
    ProviderHTTPFixture         fixture;
    PlatformLoginProviderConfig settings;
    settings._name = "steam";
    settings._type = PlatformLoginProviderType::TicketQuery;
    StringBuilder<constant::buffer::kMax128> profileURL;
    profileURL.appendFormat( "%#/verify", fixture._baseURL );
    settings._profileURL    = SecureURL::parseFromConfig( profileURL.view() ).value();
    settings._ticketParam   = "ticket";
    settings._keyParam      = "key";
    settings._identityParam = "identity";
    settings._identity      = "sw#login";
    settings._resultPath    = "result";
    settings._resultValue   = "OK";
    ProfileAPILoginProvider provider( settings, &fixture._client, "K" );
    SW_EXPECT_LOG( "ProfileAPILoginProvider.RequestLeavesProfileURL" );
    const PlatformLoginVerification verification = fixture.verify( provider, "AB12" );
    SW_EXPECT_TRUE( verification._bUnavailable == SW_TRUE );
    SW_EXPECT_FALSE( verification.isVerified() );
    SW_EXPECT_TRUE( fixture._listRequest.empty() );
}

/** @brief [AppleLoginProviderTest] 공식 주소와 audience 가 애플 문서의 글과 같다(경로 한 글자도 틀리면 운영에서만 실패한다) */
SW_TEST_CASE( AppleLoginProviderTest, OfficialEndpointsMatchTheDocumentation )
{
    SW_EXPECT_EQUAL( string( "https://appleid.apple.com" ), string( AppleLoginProvider::kAudience ) );
    SW_EXPECT_EQUAL( string( "https://appleid.apple.com/auth/token" ), string( AppleLoginProvider::kDefaultTokenURL ) );
    SW_EXPECT_EQUAL( string( "https://appleid.apple.com/auth/revoke" ), string( AppleLoginProvider::kDefaultRevokeURL ) );
}

/** @brief [AppleLoginProviderTest] 티켓 `ID 토큰|nonce|인가 코드` 를 나눈다 — nonce 없이 `||`, 인가 코드 없이 `|nonce`, 구분자 없이 토큰만 */
SW_TEST_CASE( AppleLoginProviderTest, SplitsTheTicket )
{
    OIDCLoginProvider::TicketParts parts = OIDCLoginProvider::splitTicket( "T|N|C" );
    SW_EXPECT_EQUAL( string( "T" ), string( parts._idToken ) );
    SW_EXPECT_EQUAL( string( "N" ), string( parts._nonce ) );
    SW_EXPECT_EQUAL( string( "C" ), string( parts._code ) );
    parts = OIDCLoginProvider::splitTicket( "T||C" );
    SW_EXPECT_TRUE( parts._nonce.empty() );
    SW_EXPECT_EQUAL( string( "C" ), string( parts._code ) );
    parts = OIDCLoginProvider::splitTicket( "T|N" );
    SW_EXPECT_EQUAL( string( "N" ), string( parts._nonce ) );
    SW_EXPECT_TRUE( parts._code.empty() );
    parts = OIDCLoginProvider::splitTicket( "T" );
    SW_EXPECT_EQUAL( string( "T" ), string( parts._idToken ) );
    SW_EXPECT_TRUE( parts._nonce.empty() && parts._code.empty() );
}

/** @brief [AppleLoginProviderTest] nonce 를 요구하면 가운데 칸만 서버 nonce 로 내놓는다. 로그인 서비스가 그 nonce 를 한 번 지워야 훔친 토큰 + nonce 재사용을 거절한다 */
SW_TEST_CASE( AppleLoginProviderTest, ReportsTheServerNonceForOneTimeUse )
{
    AppleFixture      fixture;
    const SecretBytes fullTicket( "T|N|C", 5 );
    string            nonce;
    SW_EXPECT_FALSE( fixture._pProvider->tryGetServerNonce( fullTicket, nonce ) ); // 설정이 nonce 를 요구하지 않는다
    fixture._settings._bRequireNonce = SW_TRUE;
    const AppleLoginProvider withNonce( fixture._settings, SecretText( fixture._clientKeyPEM ), &fixture._http._security, &fixture._http._client, &fixture._http._appleClient );
    SW_EXPECT_TRUE( withNonce.tryGetServerNonce( fullTicket, nonce ) );
    SW_EXPECT_EQUAL( string( "N" ), nonce ); // `N|C` 면 서버 nonce 와 맞지 않아 지울 키가 틀린다
    SW_EXPECT_TRUE( withNonce.tryGetServerNonce( SecretBytes( "T||C", 4 ), nonce ) );
    SW_EXPECT_TRUE( nonce.empty() );
}

/** @brief [AppleLoginProviderTest] client secret 은 ES256 JWT(kid = 서명 키 id, iss = 팀 id, sub = 첫 client id, aud = appleid, 수명 24 시간)이고 만료 1 시간 전까지 다시 쓴다 */
SW_TEST_CASE( AppleLoginProviderTest, ClientSecretCarriesTheDocumentedClaims )
{
    AppleFixture     fixture;
    const SecretText secret = AppleLoginProviderTestAccess::makeClientSecret( *fixture._pProvider, kNow );
    SW_REQUIRE_FALSE( secret.empty() );
    UnverifiedJWT token;
    SW_REQUIRE_TRUE( token.parse( secret.reveal() ) );
    SW_EXPECT_TRUE( token.getAlgorithm() == NetSignatureAlgorithm::EcdsaP256Sha256 );
    SW_EXPECT_EQUAL( string( "KEY456" ), token.getKeyID() );
    const sw::optional<JWTVerified> claims = std::move( token ).verify( fixture._http._security, fixture._clientKey, UnverifiedJWT::ClaimRule::makeSignatureOnly() );
    SW_REQUIRE_TRUE( claims.has_value() );
    string       otherKeyPEM;
    NetPublicKey otherKey;
    SW_REQUIRE_TRUE( fixture._http._security.tryMakeSigningKeyPair( NetSignatureAlgorithm::EcdsaP256Sha256, otherKeyPEM, otherKey ) );
    UnverifiedJWT sameToken;
    SW_REQUIRE_TRUE( sameToken.parse( secret.reveal() ) );
    SW_EXPECT_FALSE( std::move( sameToken ).verify( fixture._http._security, otherKey, UnverifiedJWT::ClaimRule::makeSignatureOnly() ).has_value() ); // 서명은 설정한 키의 것이다
    const JSONValue root = claims->getClaims();
    string          issuer;
    string          subject;
    SW_EXPECT_TRUE( root.tryGetPathText( "iss", issuer ) && issuer == "TEAM123" );
    SW_EXPECT_TRUE( root.tryGetPathText( "sub", subject ) && subject == "com.example.game" );
    SW_EXPECT_TRUE( claims->hasOnlyAudiencesIn( { "https://appleid.apple.com" } ) );
    SW_EXPECT_TRUE( root.get( "iat" ).read<int64>() == kNow.toSeconds() ); // 정수 초다(애플 문서)
    SW_EXPECT_TRUE( root.get( "exp" ).read<int64>() == kNow.toSeconds() + constant::time::kSecondsPerDay );

    constexpr Duration kHour = Duration::fromSeconds( constant::time::kSecondsPerHour );
    SW_EXPECT_TRUE( secret.isEqual( AppleLoginProviderTestAccess::makeClientSecret( *fixture._pProvider, kNow + 22 * kHour ).reveal() ) ); // 아직 23 시간 전이다
    SW_EXPECT_FALSE( secret.isEqual( AppleLoginProviderTestAccess::makeClientSecret( *fixture._pProvider, kNow + 23 * kHour ).reveal() ) );

    SW_EXPECT_LOG( "OpenSSLNetSecurity.CouldNotSign" );
    SW_EXPECT_LOG( "AppleLoginProvider.CouldNotSignClient" );
    AppleLoginProvider unreadableKey( fixture._settings, SecretText( "not a PEM key" ), &fixture._http._security, &fixture._http._client, &fixture._http._appleClient );
    SW_EXPECT_TRUE( AppleLoginProviderTestAccess::makeClientSecret( unreadableKey, kNow ).empty() );
}

/** @brief [AppleLoginProviderTest] ID 토큰을 확인한 뒤 인가 코드를 `POST /auth/token`(grant_type=authorization_code)으로 바꿔 refresh token 을 연동 비밀로 싣는다 */
SW_TEST_CASE( AppleLoginProviderTest, ExchangesTheCodeForALinkSecret )
{
    AppleFixture fixture;
    fixture._http._tokenBody = R"({"access_token":"A","token_type":"Bearer","expires_in":3600,"refresh_token":"R-1","id_token":"I"})";
    StringBuilder<constant::buffer::kMax2048> ticket;
    ticket.appendFormat( "%#||code-9", fixture.makeIDToken() );
    const PlatformLoginVerification verification = fixture._http.verify( *fixture._pProvider, ticket.view() );
    SW_EXPECT_TRUE( verification.isVerified() );
    SW_EXPECT_EQUAL( string( "player-7" ), verification._subject );
    SW_EXPECT_TRUE( verification._linkSecret.reveal() == "R-1" );

    const HTTPServerRequest* pExchange = fixture._http.findLastRequest( "/auth/token" );
    SW_REQUIRE_TRUE( pExchange != nullptr );
    SW_EXPECT_TRUE( pExchange->_method == HTTPMethod::Post );
    SW_EXPECT_EQUAL( string( "application/x-www-form-urlencoded" ), TestUtil::findHeader( *pExchange, "Content-Type" ) );
    SW_EXPECT_EQUAL( string( "com.example.game" ), TestUtil::findForm( *pExchange, "client_id" ) );
    SW_EXPECT_EQUAL( string( "code-9" ), TestUtil::findForm( *pExchange, "code" ) );
    SW_EXPECT_EQUAL( string( "authorization_code" ), TestUtil::findForm( *pExchange, "grant_type" ) );
    SW_EXPECT_TRUE( AppleLoginProviderTestAccess::makeClientSecret( *fixture._pProvider, kNow ).isEqual( TestUtil::findForm( *pExchange, "client_secret" ) ) );
}

/** @brief [AppleLoginProviderTest] 교환이 실패해도 로그인은 성공이고 연동 비밀만 없다. 인가 코드가 없으면 교환하지 않고, ID 토큰이 틀리면 교환하지 않고 거절이다 */
SW_TEST_CASE( AppleLoginProviderTest, ExchangeFailureStillLogsIn )
{
    AppleFixture fixture;
    fixture._http._tokenStatus = 400;
    fixture._http._tokenBody   = R"({"error":"invalid_grant"})";
    SW_EXPECT_LOG( "AppleLoginProvider.LoginProviderCouldNot" );
    StringBuilder<constant::buffer::kMax2048> failedTicket;
    failedTicket.appendFormat( "%#|n|code-1", fixture.makeIDToken( "n" ) );
    const PlatformLoginVerification failedExchange = fixture._http.verify( *fixture._pProvider, failedTicket.view() );
    SW_EXPECT_TRUE( failedExchange.isVerified() );
    SW_EXPECT_TRUE( failedExchange._linkSecret.empty() );

    const int32 exchangeCount = fixture._http.countRequests( "/auth/token" );
    SW_EXPECT_TRUE( fixture._http.verify( *fixture._pProvider, fixture.makeIDToken() ).isVerified() );
    SW_EXPECT_EQUAL( exchangeCount, fixture._http.countRequests( "/auth/token" ) );
    SW_EXPECT_TRUE( fixture._http.verify( *fixture._pProvider, "broken||code-2" )._bRejected == SW_TRUE );
    SW_EXPECT_EQUAL( exchangeCount, fixture._http.countRequests( "/auth/token" ) );
}

/** @brief [AppleLoginProviderTest] 철회는 `POST /auth/revoke`(token · token_type_hint=refresh_token)이고, 200 과 400 invalid_grant 는 끝, 400 invalid_client · 5xx 는 다시 시도다 */
SW_TEST_CASE( AppleLoginProviderTest, RevokesTheRefreshToken )
{
    AppleFixture fixture;
    SW_EXPECT_TRUE( fixture._pProvider->supportsRevocation() );
    SW_EXPECT_TRUE( fixture.revoke( "R-1" )._bUnavailable == SW_FALSE );
    const HTTPServerRequest* pRevoke = fixture._http.findLastRequest( "/auth/revoke" );
    SW_REQUIRE_TRUE( pRevoke != nullptr );
    SW_EXPECT_TRUE( pRevoke->_method == HTTPMethod::Post );
    SW_EXPECT_EQUAL( string( "application/x-www-form-urlencoded" ), TestUtil::findHeader( *pRevoke, "Content-Type" ) );
    SW_EXPECT_EQUAL( string( "com.example.game" ), TestUtil::findForm( *pRevoke, "client_id" ) );
    SW_EXPECT_EQUAL( string( "R-1" ), TestUtil::findForm( *pRevoke, "token" ) );
    SW_EXPECT_EQUAL( string( "refresh_token" ), TestUtil::findForm( *pRevoke, "token_type_hint" ) );
    SW_EXPECT_FALSE( TestUtil::findForm( *pRevoke, "client_secret" ).empty() );

    fixture._http._revokeStatus = 400;
    fixture._http._revokeBody   = R"({"error":"invalid_grant"})";
    SW_EXPECT_TRUE( fixture.revoke( "R-2" )._bUnavailable == SW_FALSE );
    fixture._http._revokeBody = R"({"error":"invalid_client"})";
    SW_EXPECT_LOG( "AppleLoginProvider.LoginProviderRejectedRevocation" );
    SW_EXPECT_TRUE( fixture.revoke( "R-3" )._bUnavailable == SW_TRUE );
    fixture._http._revokeStatus = HTTPConstant::kStatusServerError;
    fixture._http._revokeBody.clear();
    SW_EXPECT_TRUE( fixture.revoke( "R-4" )._bUnavailable == SW_TRUE );
}

SW_TEST_FILE_END()
