#include "pch.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/HTTP/ServiceAccountTokenSource.h"

#include "Core/Network/Security/INetSecurityProvider.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/JSON/JSONDocument.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/JWTUnverified.h"
#include "GameFramework/Runtime/Online/HTTP/HTTPClient.h"

namespace sw
{
    namespace
    {
        struct ServiceAccountTokenSourceInternal
        {

            /** @brief 글 칸을 읽습니다. 빈 글은 없는 것과 같아서 `Optional` 이면 @p outText 를 그대로 두고 `Required` 면 실패합니다. 타입이 다르면 둘 다 실패합니다. */
            [[nodiscard]] static bool readText( const JSONValue& object, const utf8* pKey, Requirement requirement, string& outText )
            {
                string value;
                if ( object.readMember( pKey, requirement, value ) == false )
                    return false;
                if ( value.empty() )
                    return requirement == Requirement::Optional;
                outText = value;
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> ServiceAccountCredentials::read( string_view json, ServiceAccountCredentials& outCredentials )
    {
        using Internal = ServiceAccountTokenSourceInternal;
        JSONDocument    document{ TextCase::Exact }; // 구글이 내려 주는 서비스 계정 키 파일이다
        const bool      bParsed = document.tryParse( json ) && document.getRoot().isObject();
        const JSONValue root    = document.getRoot();
        string          tokenURL;
        const bool      bComplete = bParsed && Internal::readText( root, "project_id", Requirement::Required, outCredentials._projectID ) &&
                               Internal::readText( root, "client_email", Requirement::Required, outCredentials._clientEmail ) && root.readSecret( "private_key", outCredentials._privateKeyPem ) &&
                               Internal::readText( root, "private_key_id", Requirement::Optional, outCredentials._keyID ) && // 없어도 서명은 된다
                               Internal::readText( root, "token_uri", Requirement::Optional, tokenURL );                     // 없으면 구글의 기본 주소를 쓴다
        document.wipe();                                                                                                     // DOM 에 남은 키 글을 지운다(성공 · 실패 모두)
        if ( bParsed == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the service account is not a JSON object" } );
        if ( bComplete == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the service account needs project_id, client_email and private_key, and its other fields must be text" } );
        return outCredentials._tokenURL.overrideFromConfig( tokenURL );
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
        , _expires{ 0 }
        , _requestID{ 0 }
    {
    }

    ServiceAccountTokenSource::~ServiceAccountTokenSource()
    {
        _credentials.wipe(); // 서명 키를 메모리에 남기지 않는다(액세스 토큰은 `SecretText` 가 지운다)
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
        writer.valueString( _credentials._tokenURL.str() );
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
        HTTPClientRequest httpRequest;
        httpRequest._method    = HTTPMethod::Post;
        httpRequest._url       = _credentials._tokenURL;
        httpRequest._timeoutMs = _requestTimeoutMs;
        HTTPHeader::encodeForm( listForm, httpRequest._bodyBytes );
        httpRequest._listHeader.push_back( HTTPHeader{ "Content-Type", "application/x-www-form-urlencoded" } );
        _requestID = _pHTTPClient->submitRequest( httpRequest );
        // 한 시간 유효한 서명 어서션의 사본을 지운다. 폼 · 요청은 사라질 때 형식이 지운다
        StringUtil::wipeSecret( assertion );
        return true;
    }

    ServiceAccountTokenSource::ResponseResult ServiceAccountTokenSource::handleResponse( const HTTPClientResponse& response, UnixMilliseconds now )
    {
        using Internal = ServiceAccountTokenSourceInternal;
        if ( _requestID == 0 || response._requestID != _requestID )
            return ResponseResult::None;
        _requestID = 0;
        JSONDocument document{ TextCase::Exact };
        string       token;
        int64        expiresInSec = 0;
        const bool   bGranted     = response.isSuccess() && document.tryParse( response.getBodyText() ) && Internal::readText( document.getRoot(), "access_token", Requirement::Required, token ) &&
                              document.getRoot().readMember( "expires_in", Requirement::Optional, expiresInSec ) && expiresInSec > 0;
        document.wipe(); // 응답 DOM 의 액세스 토큰 사본을 지운다
        if ( bGranted )
        {
            _accessToken = SecretText( token ); // 덮을 때 앞 토큰을 지운다
            StringUtil::wipeSecret( token );
            _expires = now + expiresInSec * constant::time::kMillisecondsPerSecond;
            return ResponseResult::Granted;
        }
        SW_LOG_WARNING_ID( "ServiceAccountTokenSource.AccessTokenRequestService", "The access token request of service account '%#' failed (status %#)", _credentials._clientEmail.c_str(), response.getStatusCode() );
        // 서버 오류 · 한도 · 전송 실패(그리고 읽을 수 없는 성공 응답)는 곧 나아질 수 있고, 그 밖의 4xx 는 키나 범위가 틀린 것이라 다시 해도 같다.
        const bool bRetryable = response.isSuccess() || response.isTransientFailure();
        return bRetryable ? ResponseResult::Retryable : ResponseResult::Rejected;
    }

    void ServiceAccountTokenSource::invalidate()
    {
        _accessToken.wipe();
        _expires = UnixMilliseconds{};
    }
} // namespace sw
