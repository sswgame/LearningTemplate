#include "pch.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/HTTP/ServiceAccountTokenSource.h"

#include "Core/Network/Security/INetSecurityProvider.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONWriter.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/JSONWebToken.h"
#include "GameFramework/Runtime/Online/HTTP/HTTPClient.h"

namespace sw
{
    namespace
    {
        struct ServiceAccountTokenSourceInternal
        {

            [[nodiscard]] static bool readText( const JSONValue& object, const utf8* pKey, string& outText )
            {
                const JSONValue value = object.get( pKey );
                if ( value.isString() == false || value.asString().empty() )
                    return false;
                outText = value.asString();
                return true;
            }

            /** @brief 없어도 되는 글 칸을 읽습니다. 없으면 @p outText 를 그대로 둡니다. */
            static void readOptionalText( const JSONValue& object, const utf8* pKey, string& outText )
            {
                const JSONValue value = object.get( pKey );
                if ( value.isString() && value.asString().empty() == false )
                    outText = value.asString();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> ServiceAccountCredentials::read( string_view json, ServiceAccountCredentials& outCredentials )
    {
        using Internal = ServiceAccountTokenSourceInternal;
        JSONDocument    document;
        const bool      bParsed   = document.tryParse( json ) && document.getRoot().isObject();
        const JSONValue root      = document.getRoot();
        const bool      bComplete = bParsed && Internal::readText( root, "project_id", outCredentials._projectID ) && Internal::readText( root, "client_email", outCredentials._clientEmail ) &&
                               root.readSecret( "private_key", outCredentials._privateKeyPem );
        if ( bComplete )
        {
            Internal::readOptionalText( root, "private_key_id", outCredentials._keyID ); // 없어도 서명은 된다
            Internal::readOptionalText( root, "token_uri", outCredentials._tokenURL );   // 없으면 구글의 기본 주소를 쓴다
        }
        document.wipe(); // DOM 에 남은 키 글을 지운다(성공 · 실패 모두)
        if ( bParsed == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the service account is not a JSON object" } );
        if ( bComplete == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the service account needs project_id, client_email and private_key" } );
        return {};
    }

    void ServiceAccountCredentials::wipe()
    {
        _privateKeyPem.wipe();
    }

    ServiceAccountCredentials::~ServiceAccountCredentials()
    {
        wipe();
    }

    ServiceAccountTokenSource::ServiceAccountTokenSource( ServiceAccountCredentials credentials, string scope, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient,
                                                          int64 requestTimeoutMs )
        : _credentials{ std::move( credentials ) }
        , _scope{ std::move( scope ) }
        , _accessToken{}
        , _pSecurity{ pSecurity }
        , _pHTTPClient{ pHTTPClient }
        , _requestTimeoutMs{ requestTimeoutMs }
        , _expiresMs{ 0 }
        , _requestID{ 0 }
    {
    }

    ServiceAccountTokenSource::~ServiceAccountTokenSource()
    {
        _credentials.wipe(); // 서명 키와 토큰을 메모리에 남기지 않는다
        Memory::wipe( _accessToken.data(), _accessToken.size() );
    }

    bool ServiceAccountTokenSource::request( UnixMilliseconds now )
    {
        if ( _requestID != 0 )
            return true;
        const int64 issuedAtSec = now.toSeconds();
        const int64 expiresSec  = issuedAtSec + kJWTLifetimeMs / constant::time::kMillisecondsPerSecond;
        JSONWriter  writer;
        writer.beginObject();
        writer.key( "iss" );
        writer.valueString( _credentials._clientEmail );
        writer.key( "scope" );
        writer.valueString( _scope );
        writer.key( "aud" );
        writer.valueString( _credentials._tokenURL );
        writer.key( "iat" );
        writer.valueInt( issuedAtSec );
        writer.key( "exp" );
        writer.valueInt( expiresSec );
        writer.endObject();
        const auto payload = writer.finish();
        string     assertion;
        const bool bSigned = payload.has_value() &&
                             JWTUtil::makeSigned( *_pSecurity, NetSignatureAlgorithm::RsaPkcs1SHA256, _credentials._keyID, *payload, _credentials._privateKeyPem.reveal(), assertion );
        if ( bSigned == false )
        {
            SW_LOG_ERROR_ID( "ServiceAccountTokenSource.CouldNotSignToken", "Could not sign the token request of service account '%#' with its key", _credentials._clientEmail.c_str() );
            return false;
        }
        vector<HTTPHeader> listForm;
        listForm.push_back( HTTPHeader{ "grant_type", "urn:ietf:params:oauth:grant-type:jwt-bearer" } );
        listForm.push_back( HTTPHeader{ "assertion", assertion } );
        string            body = HTTPUtil::encodeForm( listForm );
        HTTPClientRequest httpRequest;
        httpRequest._method    = HTTPMethod::Post;
        httpRequest._url       = SecureURL::parseFromConfig( _credentials._tokenURL ).value_or( SecureURL{} ); // 규칙 밖 주소는 비워 두어 클라이언트가 보내지 않는다
        httpRequest._timeoutMs = _requestTimeoutMs;
        httpRequest._bodyBytes.assign( reinterpret_cast<const uint8*>( body.data() ), reinterpret_cast<const uint8*>( body.data() ) + body.size() );
        httpRequest._listHeader.push_back( HTTPHeader{ "Content-Type", "application/x-www-form-urlencoded" } );
        _requestID = _pHTTPClient->submitRequest( httpRequest );
        // 한 시간 유효한 서명 어서션의 사본을 지운다(클라이언트가 보낼 바이트는 따로 가진다)
        Memory::wipe( assertion.data(), assertion.size() );
        Memory::wipe( listForm.back()._value.data(), listForm.back()._value.size() );
        Memory::wipe( body.data(), body.size() );
        Memory::wipe( httpRequest._bodyBytes.data(), httpRequest._bodyBytes.size() );
        return true;
    }

    ServiceAccountTokenSource::ResponseResult ServiceAccountTokenSource::handleResponse( const HTTPClientResponse& response, UnixMilliseconds now )
    {
        using Internal = ServiceAccountTokenSourceInternal;
        if ( _requestID == 0 || response._requestID != _requestID )
            return ResponseResult::None;
        _requestID = 0;
        JSONDocument document;
        string       token;
        int64        expiresInSec = 0;
        const bool   bGranted     = response.isSuccess() && document.tryParse( response.getBodyText() ) && Internal::readText( document.getRoot(), "access_token", token ) &&
                              document.getRoot().readOptionalInto( "expires_in", expiresInSec ) && expiresInSec > 0;
        document.wipe(); // 응답 DOM 의 액세스 토큰 사본을 지운다
        if ( bGranted )
        {
            Memory::wipe( _accessToken.data(), _accessToken.size() );
            _accessToken = std::move( token );
            _expiresMs   = now.count() + expiresInSec * constant::time::kMillisecondsPerSecond;
            return ResponseResult::Granted;
        }
        SW_LOG_WARNING_ID( "ServiceAccountTokenSource.AccessTokenRequestService", "The access token request of service account '%#' failed (status %#)", _credentials._clientEmail.c_str(), response.getStatusCode() );
        // 서버 오류 · 한도 · 전송 실패(그리고 읽을 수 없는 성공 응답)는 곧 나아질 수 있고, 그 밖의 4xx 는 키나 범위가 틀린 것이라 다시 해도 같다.
        const bool bRetryable = response.isSuccess() || response.isTransientFailure();
        return bRetryable ? ResponseResult::Retryable : ResponseResult::Rejected;
    }

    void ServiceAccountTokenSource::invalidate()
    {
        Memory::wipe( _accessToken.data(), _accessToken.size() );
        _accessToken.clear();
        _expiresMs = 0;
    }
} // namespace sw
