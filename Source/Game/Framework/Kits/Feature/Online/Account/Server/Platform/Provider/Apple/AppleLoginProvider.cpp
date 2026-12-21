#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/Provider/Apple/AppleLoginProvider.h"

#include "Core/Base/ReadResult.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/JWTUnverified.h"
#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

namespace sw
{
    namespace
    {
        struct AppleLoginProviderInternal
        {
            static constexpr Duration kSecretLifetime      = Duration::fromHours( 24 );
            static constexpr Duration kSecretRefreshMargin = Duration::fromHours( 1 );
        };
    } // namespace
} // namespace sw

namespace sw
{
    unique_ptr<IPlatformLoginProvider> AppleLoginProvider::create( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pSecurity, HTTPClient* pOidcHTTPClient,
                                                                   HTTPClient* pAppleHTTPClient )
    {
        SecretText signingKeyPem;
        if ( ServerSecret::read( settings._keySecretEnvironment, Requirement::Required, signingKeyPem ) == false )
        {
            SW_LOG_ERROR_ID( "AppleLoginProvider.LoginProviderSigningKey", "Login provider '%#': the signing key environment variable '%#' is not set", settings._name, settings._keySecretEnvironment );
            return nullptr;
        }
        return make_unique<AppleLoginProvider>( settings, signingKeyPem, pSecurity, pOidcHTTPClient, pAppleHTTPClient );
    }

    AppleLoginProvider::AppleLoginProvider( const PlatformLoginProviderConfig& settings, const SecretText& signingKeyPem, INetSecurityProvider* pSecurity,
                                            HTTPClient* pOidcHTTPClient, HTTPClient* pAppleHTTPClient )
        : _settings{ settings }
        , _oidc{ settings, pSecurity, pOidcHTTPClient }
        , _signingKeyPem{ signingKeyPem }
        , _clientSecret{}
        , _tokenURL{ resolveTokenURL( settings ) }
        , _revokeURL{ resolveRevokeURL( settings ) }
        , _innerVerifications{}
        , _verificationBuffer{}
        , _revocationBuffer{}
        , _listInnerScratch{}
        , _exchangeTable{}
        , _pSecurity{ pSecurity }
        , _pAppleHTTPClient{ pAppleHTTPClient }
        , _secretExpires{ 0 }
        , _now{ 0 }
        , _verificationIDAllocator{}
        , _revocationIDAllocator{}
    {
    }

    AppleLoginProvider::~AppleLoginProvider() = default;

    SecureURL AppleLoginProvider::resolveTokenURL( const PlatformLoginProviderConfig& settings )
    {
        return settings._tokenURL.empty() ? SecureURL::parse( kDefaultTokenURL ).value() : settings._tokenURL;
    }

    SecureURL AppleLoginProvider::resolveRevokeURL( const PlatformLoginProviderConfig& settings )
    {
        return settings._revokeURL.empty() ? SecureURL::parse( kDefaultRevokeURL ).value() : settings._revokeURL;
    }

    const string& AppleLoginProvider::getClientID() const
    {
        SW_ASSERT( _settings._listClientID.empty() == false && "the apple provider settings need a client id (PlatformLoginProviderConfig::isValidSettings)" );
        return _settings._listClientID.front();
    }

    SecretText AppleLoginProvider::makeClientSecret( UnixMilliseconds now )
    {
        using Internal = AppleLoginProviderInternal;
        if ( _clientSecret.empty() == false && now + Internal::kSecretRefreshMargin < _secretExpires )
            return _clientSecret;
        const int64            issuedAtSec = now.toSeconds();
        const UnixMilliseconds expiresAt   = now + Internal::kSecretLifetime;
        JSONWriter             writer;
        writer.beginObject();
        writer.key( "iss" );
        writer.valueString( _settings._teamID );
        writer.key( "iat" );
        writer.valueInt( issuedAtSec );
        writer.key( "exp" );
        writer.valueInt( expiresAt.toSeconds() );
        writer.key( "aud" );
        writer.valueString( kAudience );
        writer.key( "sub" );
        writer.valueString( getClientID() );
        writer.endObject();
        const auto payload = writer.finish();
        string     secret;
        const bool bSigned =
            payload.has_value() && JWTUtil::makeSigned( *_pSecurity, NetSignatureAlgorithm::EcdsaP256Sha256, _settings._signingKeyID, *payload, _signingKeyPem.reveal(), secret );
        if ( bSigned == false )
        {
            SW_LOG_ERROR_ID( "AppleLoginProvider.CouldNotSignClient", "Could not sign the client secret of login provider '%#' with its key", _settings._name.c_str() );
            return {};
        }
        _clientSecret  = SecretText( secret );
        _secretExpires = expiresAt;
        StringUtil::wipeSecret( secret ); // 서명기가 쓴 그릇이다. 내보내는 사본은 지우는 그릇이다
        return _clientSecret;
    }

    uint64 AppleLoginProvider::submitForm( const SecureURL& url, const vector<HTTPHeader>& listForm )
    {
        HTTPClientRequest request;
        request._method  = HTTPMethod::Post;
        request._url     = url;
        request._timeout = _settings._requestTimeout;
        HTTPHeader::encodeForm( listForm, request._bodyBytes );
        request._listHeader.push_back( HTTPHeader{ "Content-Type", "application/x-www-form-urlencoded" } );
        request._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
        return _pAppleHTTPClient->submitRequest( request );
    }

    bool AppleLoginProvider::findServerNonce( const SecretBytes& ticketBytes, string& outNonce ) const
    {
        return _oidc.findServerNonce( ticketBytes, outNonce );
    }

    uint64 AppleLoginProvider::submitVerification( const SecretBytes& ticketBytes, UnixMilliseconds now )
    {
        (void)now;
        const OidcLoginProvider::TicketParts parts   = OidcLoginProvider::splitTicket( ticketBytes.revealText() );
        const uint64                         outerID = _verificationIDAllocator.allocate();
        const uint64                         innerID = _oidc.submitVerificationByParts( parts._idToken, parts._nonce ); // 인가 코드는 이 제공자가 든다
        (void)_innerVerifications.track( innerID, 0, [this, outerID, code = SecretText( parts._code )]( const PlatformLoginVerification& inner )
        {
            PlatformLoginVerification verified = inner;
            verified._verificationID           = outerID;
            onVerified( std::move( verified ), code );
        } ); // 안쪽 번호는 겹치지 않는다
        return outerID;
    }

    void AppleLoginProvider::onVerified( PlatformLoginVerification verified, const SecretText& code )
    {
        if ( verified.isVerified() && code.empty() == false )
            submitExchange( std::move( verified ), code );
        else
            _verificationBuffer.push( std::move( verified ) );
    }

    void AppleLoginProvider::submitExchange( PlatformLoginVerification verified, const SecretText& code )
    {
        const SecretText clientSecret = makeClientSecret( _now );
        if ( clientSecret.empty() )
        {
            _verificationBuffer.push( std::move( verified ) ); // 연동 비밀 없이 끝낸다 — 로그인은 성공이다
            return;
        }
        vector<HTTPHeader> listForm;
        listForm.push_back( HTTPHeader{ "client_id", getClientID() } );
        listForm.push_back( HTTPHeader{ "client_secret", string( clientSecret.reveal() ) } ); // 폼 칸은 사라질 때 지운다(`HTTPHeader`)
        listForm.push_back( HTTPHeader{ "code", string( code.reveal() ) } );
        listForm.push_back( HTTPHeader{ "grant_type", "authorization_code" } );
        (void)_exchangeTable.track( submitForm( _tokenURL, listForm ), 0, [this, verified = std::move( verified )]( const HTTPClientResponse& response )
        { finishExchange( verified, response ); } ); // 요청 번호는 겹치지 않는다
    }

    void AppleLoginProvider::finishExchange( PlatformLoginVerification verified, const HTTPClientResponse& response )
    {
        JSONDocument document{ TextCase::Exact };
        if ( response.isSuccess() && document.tryParse( response.getBodyText() ) )
        {
            const JSONValue refreshToken = document.getRoot().get( "refresh_token" );
            if ( refreshToken.isString() )
                verified._linkSecret = SecretText( refreshToken.asString() );
        }
        document.secureZero(); // 응답 DOM 의 토큰(액세스 · 갱신 · id) 사본을 지운다
        if ( verified._linkSecret.empty() )
        {
            SW_LOG_WARNING_ID( "AppleLoginProvider.LoginProviderCouldNot", "Login provider '%#' could not exchange the authorization code (status %#) - the account has no token to revoke later", _settings._name.c_str(),
                               response.getStatusCode() );
        }
        _verificationBuffer.push( std::move( verified ) );
    }

    int32 AppleLoginProvider::pollVerifications( vector<PlatformLoginVerification>& outListVerification )
    {
        return static_cast<int32>( _verificationBuffer.moveAllTo( outListVerification ) );
    }

    void AppleLoginProvider::update( UnixMilliseconds now )
    {
        _now = now;
        _oidc.update( now );
        _listInnerScratch.clear();
        (void)_oidc.pollVerifications( _listInnerScratch );
        for ( const PlatformLoginVerification& inner : _listInnerScratch )
        {
            (void)_innerVerifications.answer( inner._verificationID, inner );
        }
        _pAppleHTTPClient->update();
        vector<HTTPClientResponse> listResponse;
        (void)_pAppleHTTPClient->pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            (void)_exchangeTable.answer( response._requestID, response );
        }
    }

    uint64 AppleLoginProvider::submitRevocation( string_view linkSecret, UnixMilliseconds now )
    {
        const uint64     revocationID = _revocationIDAllocator.allocate();
        const SecretText clientSecret = makeClientSecret( now );
        if ( clientSecret.empty() )
        {
            _revocationBuffer.push( PlatformLoginRevocation{} );
            PlatformLoginRevocation& done = _revocationBuffer.getLast();
            done._revocationID            = revocationID;
            done._bUnavailable            = SW_TRUE;
            return revocationID;
        }
        vector<HTTPHeader> listForm;
        listForm.push_back( HTTPHeader{ "client_id", getClientID() } );
        listForm.push_back( HTTPHeader{ "client_secret", string( clientSecret.reveal() ) } );
        listForm.push_back( HTTPHeader{ "token", string( linkSecret ) } );
        listForm.push_back( HTTPHeader{ "token_type_hint", "refresh_token" } );
        (void)_exchangeTable.track( submitForm( _revokeURL, listForm ), 0, [this, revocationID]( const HTTPClientResponse& response )
        { finishRevocation( revocationID, response ); } ); // 요청 번호는 겹치지 않는다
        return revocationID;
    }

    void AppleLoginProvider::finishRevocation( uint64 revocationID, const HTTPClientResponse& response )
    {
        _revocationBuffer.push( PlatformLoginRevocation{} );
        PlatformLoginRevocation& done = _revocationBuffer.getLast();
        done._revocationID            = revocationID;
        if ( response.isSuccess() )
            return; // 철회했다
        const HTTPResponseKind kind = response.getKind();
        if ( kind == HTTPResponseKind::Refused && response.getBodyText().find( "invalid_grant" ) != string_view::npos )
            return; // 이미 무효인 토큰이다 — 더 철회할 것이 없다
        if ( response.isTransientFailure() == false )
            SW_LOG_ERROR_ID( "AppleLoginProvider.LoginProviderRejectedRevocation", "Login provider '%#' rejected the revocation (status %#) - check teamId, signingKeyId and the signing key", _settings._name.c_str(), response.getStatusCode() );
        done._bUnavailable = SW_TRUE;
    }

    int32 AppleLoginProvider::pollRevocations( vector<PlatformLoginRevocation>& outListRevocation )
    {
        return static_cast<int32>( _revocationBuffer.moveAllTo( outListRevocation ) );
    }
} // namespace sw
