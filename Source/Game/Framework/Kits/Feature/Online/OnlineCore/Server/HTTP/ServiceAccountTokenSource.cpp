#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/ServiceAccountTokenSource.h"

#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/JWTUnverified.h"
#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Reflection/ReflectionMacros.h"

// 구글이 내려 주는 문서(서비스 계정 키 파일 · 토큰 응답)는 바깥 문서라 `JSONFields::readExternal` 로 읽는다. 쓰지 않는 키(`type` · `auth_uri` · `token_type`)는 넘긴다.
namespace sw
{
    /** @brief 서비스 계정 키 파일에서 쓰는 칸입니다. */
    REFLECT()
    struct ServiceAccountKeyFile
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "project_id" )
        string _projectID{};
        PROPERTY( Required, Name = "client_email" )
        string _clientEmail{};
        PROPERTY( Required, Name = "private_key" )
        SecretText _privateKeyPem{};
        PROPERTY( Name = "private_key_id" )
        string _keyID{}; ///< 없어도 서명은 된다
        PROPERTY( Name = "token_uri" )
        string _tokenURL{}; ///< 없으면 구글의 기본 주소다
    };

    /** @brief 토큰 주소의 성공 응답입니다. 수명이 없거나 0 이하인 토큰은 받지 않는다. */
    REFLECT()
    struct ServiceAccountTokenResponse
    {
        REFLECT_BODY();
        PROPERTY( Required, Name = "access_token" )
        SecretText _accessToken{};
        PROPERTY( Required, Min = 1, Name = "expires_in" )
        int64 _expiresInSeconds{ 0 };
    };

    expected<void> ServiceAccountCredentials::read( string_view json, ServiceAccountCredentials& outCredentials )
    {
        JSONDocument                              document{ TextCase::Exact };
        const bool                                bParsed = document.tryParse( json ) && document.getRoot().isObject();
        vector<string>                            listIgnoredKey;
        PropertyReadResult<ServiceAccountKeyFile> keyFile{};
        if ( bParsed )
            keyFile = JSONFields::readExternal<ServiceAccountKeyFile>( document.getRoot(), "service account", listIgnoredKey );
        document.secureZero(); // DOM 에 남은 키 글을 지운다(성공 · 실패 모두)
        if ( bParsed == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the service account is not a JSON object" } );
        // `Required` 글 칸은 빈 글을 받으므로 이름 칸의 빈 글은 여기서 거절한다
        const bool bNamesGiven = keyFile._value._projectID.empty() == false && keyFile._value._clientEmail.empty() == false;
        if ( keyFile._bValid == false || bNamesGiven == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the service account needs project_id, client_email and private_key, and its other fields must be text" } );
        outCredentials._projectID     = keyFile._value._projectID;
        outCredentials._clientEmail   = keyFile._value._clientEmail;
        outCredentials._keyID         = keyFile._value._keyID;
        outCredentials._privateKeyPem = keyFile._value._privateKeyPem;
        return outCredentials._tokenURL.overrideFromConfig( keyFile._value._tokenURL );
    }

    void ServiceAccountCredentials::secureZero()
    {
        _privateKeyPem.secureZero();
    }

    ServiceAccountCredentials::~ServiceAccountCredentials()
    {
        secureZero();
    }

    ServiceAccountTokenSource::ServiceAccountTokenSource( ServiceAccountCredentials credentials, string scope, INetSecurityProvider* pSecurity, HTTPClient* pHTTPClient,
                                                          Duration requestTimeout )
        : _credentials{ std::move( credentials ) }
        , _scope{ std::move( scope ) }
        , _accessToken{}
        , _pSecurity{ pSecurity }
        , _pHTTPClient{ pHTTPClient }
        , _requestTimeout{ requestTimeout }
        , _expires{ 0 }
        , _requestID{ 0 }
    {
    }

    ServiceAccountTokenSource::~ServiceAccountTokenSource()
    {
        _credentials.secureZero(); // 서명 키를 메모리에 남기지 않는다(액세스 토큰은 `SecretText` 가 지운다)
    }

    bool ServiceAccountTokenSource::request( UnixMilliseconds now )
    {
        if ( _requestID != 0 )
            return true;
        const int64 issuedAtSec = now.toSeconds();
        const int64 expiresSec  = ( now + kJWTLifetime ).toSeconds();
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
        httpRequest._method  = HTTPMethod::Post;
        httpRequest._url     = _credentials._tokenURL;
        httpRequest._timeout = _requestTimeout;
        HTTPHeader::encodeForm( listForm, httpRequest._bodyBytes );
        httpRequest._listHeader.push_back( HTTPHeader{ "Content-Type", "application/x-www-form-urlencoded" } );
        _requestID = _pHTTPClient->submitRequest( httpRequest );
        // 한 시간 유효한 서명 어서션의 사본을 지운다. 폼 · 요청은 사라질 때 형식이 지운다
        StringUtil::wipeSecret( assertion );
        return true;
    }

    ServiceAccountTokenSource::ResponseResult ServiceAccountTokenSource::handleResponse( const HTTPClientResponse& response, UnixMilliseconds now )
    {
        if ( _requestID == 0 || response._requestID != _requestID )
            return ResponseResult::None;
        _requestID = 0;
        JSONDocument                                    document{ TextCase::Exact };
        vector<string>                                  listIgnoredKey;
        PropertyReadResult<ServiceAccountTokenResponse> granted{};
        if ( response.isSuccess() && document.tryParse( response.getBodyText() ) )
            granted = JSONFields::readExternal<ServiceAccountTokenResponse>( document.getRoot(), "service account token response", listIgnoredKey );
        document.secureZero(); // 응답 DOM 의 액세스 토큰 사본을 지운다
        if ( granted._bValid )
        {
            _accessToken = granted._value._accessToken; // 덮을 때 앞 토큰을 지운다
            _expires     = now + Duration::fromSeconds( granted._value._expiresInSeconds );
            return ResponseResult::Granted;
        }
        SW_LOG_WARNING_ID( "ServiceAccountTokenSource.AccessTokenRequestService", "The access token request of service account '%#' failed (status %#)", _credentials._clientEmail.c_str(), response.getStatusCode() );
        // 서버 오류 · 한도 · 전송 실패(그리고 읽을 수 없는 성공 응답)는 곧 나아질 수 있고, 그 밖의 4xx 는 키나 범위가 틀린 것이라 다시 해도 같다.
        const bool bRetryable = response.isSuccess() || response.isTransientFailure();
        return bRetryable ? ResponseResult::Retryable : ResponseResult::Rejected;
    }

    void ServiceAccountTokenSource::invalidate()
    {
        _accessToken.secureZero();
        _expires = UnixMilliseconds{};
    }
} // namespace sw

#include "ServiceAccountTokenSource.cpp.gen.inl"
