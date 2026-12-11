#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/Provider/Apple/AppleLoginProvider.h"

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
            static constexpr Duration kSecretLifetime      = Duration::fromSeconds( 24 * constant::time::kSecondsPerHour );
            static constexpr Duration kSecretRefreshMargin = Duration::fromSeconds( constant::time::kSecondsPerHour );
        };
    } // namespace
} // namespace sw

namespace sw
{
    unique_ptr<IPlatformLoginProvider> AppleLoginProvider::create( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pSecurity, HTTPClient* pOidcHTTPClient,
                                                                   HTTPClient* pAppleHTTPClient )
    {
        SecretText signingKeyPem;
        if ( ServerSecret::read( settings._keySecretEnvironment, signingKeyPem ) == false || signingKeyPem.empty() )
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

    void AppleLoginProvider::splitTicket( string_view ticket, string& outIDToken, string& outNonce, string& outCode )
    {
        outIDToken.clear();
        outNonce.clear();
        outCode.clear();
        const size_t firstBar = ticket.find( '|' );
        outIDToken            = string( ticket.substr( 0, firstBar ) );
        if ( firstBar == string_view::npos )
            return;
        const string_view rest      = ticket.substr( firstBar + 1 );
        const size_t      secondBar = rest.find( '|' );
        outNonce                    = string( rest.substr( 0, secondBar ) );
        if ( secondBar != string_view::npos )
            outCode = string( rest.substr( secondBar + 1 ) );
    }

    SecretText AppleLoginProvider::makeClientSecret( UnixMilliseconds now )
    {
        using Internal = AppleLoginProviderInternal;
        if ( _clientSecret.empty() == false && now + Internal::kSecretRefreshMargin < _secretExpires )
            return _clientSecret;
        const int64            issuedAtSec = now.toSeconds();
        const UnixMilliseconds expiresAt   = now + Internal::kSecretLifetime;
        const string           clientID    = _settings._listClientID.empty() ? string() : _settings._listClientID.front();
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
        writer.valueString( clientID );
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

    uint64 AppleLoginProvider::submitForm( const SecureURL& url, const vector<HTTPHeader>& listForm, UnixMilliseconds /*now*/ )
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
        if ( _settings._bRequireNonce == SW_FALSE )
            return false;
        const string_view text     = ticketBytes.revealText();
        const size_t      firstBar = text.find( '|' );
        const string_view rest     = firstBar == string_view::npos ? string_view{} : text.substr( firstBar + 1 );
        outNonce                   = string( rest.substr( 0, rest.find( '|' ) ) ); // 없으면 빈 글이고 로그인 서비스가 거절한다
        return true;
    }

    uint64 AppleLoginProvider::submitVerification( const SecretBytes& ticketBytes, UnixMilliseconds now )
    {
        string idToken;
        string nonce;
        string code;
        splitTicket( ticketBytes.revealText(), idToken, nonce, code );
        // 안쪽 OIDC 구현은 `ID 토큰|nonce` 를 읽는다. 인가 코드는 이 제공자가 들고 있다.
        StringBuilder<constant::buffer::kMax2048> innerTicket;
        innerTicket.appendFormat( "%#", idToken );
        if ( nonce.empty() == false )
            innerTicket.appendFormat( "|%#", nonce );
        const uint64 outerID = _verificationIDAllocator.allocate();
        const uint64 innerID = _oidc.submitVerification( SecretBytes( innerTicket.view().data(), innerTicket.view().size() ), now );
        (void)_innerVerifications.track( innerID, 0, [this, outerID, code = std::move( code )]( const PlatformLoginVerification& inner )
        {
            PlatformLoginVerification verified = inner;
            verified._verificationID           = outerID;
            onVerified( std::move( verified ), code );
        } ); // 안쪽 번호는 겹치지 않는다
        return outerID;
    }

    void AppleLoginProvider::onVerified( PlatformLoginVerification verified, const string& code )
    {
        if ( verified.isVerified() && code.empty() == false )
            submitExchange( std::move( verified ), code );
        else
            _verificationBuffer.push( std::move( verified ) );
    }

    void AppleLoginProvider::submitExchange( PlatformLoginVerification verified, const string& code )
    {
        const SecretText clientSecret = makeClientSecret( _now );
        if ( clientSecret.empty() )
        {
            _verificationBuffer.push( std::move( verified ) ); // 연동 비밀 없이 끝낸다 — 로그인은 성공이다
            return;
        }
        vector<HTTPHeader> listForm;
        listForm.push_back( HTTPHeader{ "client_id", _settings._listClientID.front() } );
        listForm.push_back( HTTPHeader{ "client_secret", string( clientSecret.reveal() ) } ); // 폼 칸은 사라질 때 지운다(`HTTPHeader`)
        listForm.push_back( HTTPHeader{ "code", code } );
        listForm.push_back( HTTPHeader{ "grant_type", "authorization_code" } );
        (void)_exchangeTable.track( submitForm( _tokenURL, listForm, _now ), 0, [this, verified = std::move( verified )]( const HTTPClientResponse& response )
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
        const int32 count = static_cast<int32>( _verificationBuffer.getCount() );
        _verificationBuffer.moveAllTo( outListVerification );
        return count;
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
        listForm.push_back( HTTPHeader{ "client_id", _settings._listClientID.front() } );
        listForm.push_back( HTTPHeader{ "client_secret", string( clientSecret.reveal() ) } );
        listForm.push_back( HTTPHeader{ "token", string( linkSecret ) } );
        listForm.push_back( HTTPHeader{ "token_type_hint", "refresh_token" } );
        (void)_exchangeTable.track( submitForm( _revokeURL, listForm, now ), 0, [this, revocationID]( const HTTPClientResponse& response )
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
        const int32 count = static_cast<int32>( _revocationBuffer.getCount() );
        _revocationBuffer.moveAllTo( outListRevocation );
        return count;
    }
} // namespace sw
