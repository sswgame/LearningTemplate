#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/OidcLoginProvider.h"

#include "Core/String/StringUtil.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 제공자와 상관없이 이름이 같은 ID 토큰 클레임(OpenID Connect Core 1.0 2절)입니다. 주체 · 표시 이름은 제공자마다 설정한 경로로 읽는다. */
    REFLECT()
    struct OidcNonceClaim
    {
        REFLECT_BODY();
        PROPERTY( Name = "nonce" )
        string _nonce{};
    };
} // namespace sw

namespace sw
{
    OidcLoginProvider::OidcLoginProvider( const PlatformLoginProviderConfig& settings, INetSecurityProvider* pProvider, HTTPClient* pHTTPClient )
        : _settings{ settings }
        , _keyCache{}
        , _listPending{}
        , _verificationBuffer{}
        , _pProvider{ pProvider }
        , _pHTTPClient{ pHTTPClient }
        , _verificationIDAllocator{}
        , _jwksRequestID{ 0 }
        , _lastFetchStart{ 0 }
        , _fetchGeneration{ 0 }
        , _jwksFetchCount{ 0 }
        , _bLastFetchFailed{ SW_FALSE }
    {
    }

    OidcLoginProvider::TicketParts OidcLoginProvider::splitTicket( string_view ticket )
    {
        TicketParts parts{ ticket, string_view{}, string_view{} };
        string_view rest;
        if ( StringUtil::trySplitOnce( ticket, '|', parts._idToken, rest ) == false )
            return parts;
        if ( StringUtil::trySplitOnce( rest, '|', parts._nonce, parts._code ) == false )
            parts._nonce = rest;
        return parts;
    }

    bool OidcLoginProvider::findServerNonce( const SecretBytes& ticketBytes, string& outNonce ) const
    {
        if ( _settings._bRequireNonce == SW_FALSE )
            return false;
        outNonce = string( splitTicket( ticketBytes.revealText() )._nonce ); // 없으면 빈 글 — 로그인 서비스가 거절한다
        return true;
    }

    uint64 OidcLoginProvider::submitVerification( const SecretBytes& ticketBytes, UnixMilliseconds now )
    {
        (void)now;
        const TicketParts parts = splitTicket( ticketBytes.revealText() );
        return submitVerificationByParts( parts._idToken, parts._nonce );
    }

    uint64 OidcLoginProvider::submitVerificationByParts( string_view idToken, string_view nonce )
    {
        PendingTicket& pending  = _listPending.emplace_back();
        pending._token          = SecretText( idToken );
        pending._nonce          = SecretText( nonce );
        pending._verificationID = _verificationIDAllocator.allocate();
        return pending._verificationID;
    }

    int32 OidcLoginProvider::pollVerifications( vector<PlatformLoginVerification>& outListVerification )
    {
        return static_cast<int32>( _verificationBuffer.moveAllTo( outListVerification ) );
    }

    void OidcLoginProvider::update( UnixMilliseconds now )
    {
        _pHTTPClient->update();
        vector<HTTPClientResponse> listResponse;
        (void)_pHTTPClient->pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            if ( response._requestID != _jwksRequestID )
                continue;
            const bool bReplaced = response.isSuccess() && _keyCache.replaceFromJWKS( response.getBodyText(), now );
            if ( bReplaced == false )
                SW_LOG_WARNING_ID( "OidcLoginProvider.JWKSFetchFailed", "JWKS fetch for '%#' failed: %#", _settings._name.c_str(), response.getKind() == HTTPResponseKind::TransportFailed ? response.getFailureText().c_str() : "bad response" );
            _bLastFetchFailed = bReplaced ? SW_FALSE : SW_TRUE;
            _jwksRequestID    = 0;
            ++_fetchGeneration;
        }

        const bool bStale     = _keyCache.hasKeys() && now - _keyCache.getFetchedAt() >= _settings._jwksRefreshInterval;
        const bool bMayFetch  = _jwksFetchCount == 0 || now - _lastFetchStart >= _settings._minRefetchInterval;
        const bool bWantFirst = _keyCache.hasKeys() == false && _listPending.empty() == false;
        const bool bFetchKeys = _jwksRequestID == 0 && ( bStale || bWantFirst ) && bMayFetch;
        if ( bFetchKeys )
            startJWKSFetch( now );

        for ( size_t pendingIndex = 0; pendingIndex < _listPending.size(); )
        {
            PendingTicket& pending  = _listPending[pendingIndex];
            const bool     bWaiting = pending._waitedFetchGeneration > _fetchGeneration;
            if ( bWaiting )
            {
                ++pendingIndex;
                continue;
            }
            PlatformLoginVerification verification;
            verification._verificationID = pending._verificationID;
            if ( evaluate( pending, now, verification ) == Decision::NeedKey )
            {
                const bool bAlreadyWaited = pending._waitedFetchGeneration != 0;
                const bool bCanRefetch    = _jwksRequestID != 0 || _jwksFetchCount == 0 || now - _lastFetchStart >= _settings._minRefetchInterval;
                if ( bAlreadyWaited == false && bCanRefetch )
                {
                    if ( _jwksRequestID == 0 )
                        startJWKSFetch( now );
                    pending._waitedFetchGeneration = _fetchGeneration + 1;
                    ++pendingIndex;
                    continue;
                }
                // 받아 봤는데도 키가 없다. 받기가 실패했으면 제공자 문제이고, 받았다면 티켓이 틀린 것이다(모르는 kid).
                if ( _bLastFetchFailed == SW_TRUE )
                    verification._bUnavailable = SW_TRUE;
                else
                    verification._bRejected = SW_TRUE;
            }
            _verificationBuffer.push( std::move( verification ) );
            _listPending.erase( _listPending.begin() + static_cast<ptrdiff_t>( pendingIndex ) );
        }
    }

    void OidcLoginProvider::startJWKSFetch( UnixMilliseconds now )
    {
        HTTPClientRequest request;
        request._url     = _settings._jwksURL;
        request._timeout = _settings._requestTimeout;
        request._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
        _jwksRequestID  = _pHTTPClient->submitRequest( request );
        _lastFetchStart = now;
        ++_jwksFetchCount;
    }

    OidcLoginProvider::Decision OidcLoginProvider::evaluate( const PendingTicket& pending, UnixMilliseconds now, PlatformLoginVerification& outVerification )
    {
        JWTUnverified unverified;
        if ( unverified.parse( pending._token.reveal() ) == false )
        {
            outVerification._bRejected = SW_TRUE;
            return Decision::Done;
        }
        const NetPublicKey* pKey = _keyCache.findKey( unverified.getKeyID() );
        if ( pKey == nullptr )
            return Decision::NeedKey;
        // 서명과 iss · aud · exp · iat 는 `verify` 가 한 번에 본다. 여기서는 제공자마다 다른 nonce · subject 만 본다.
        const optional<JWTVerified> token =
            std::move( unverified ).verify( *_pProvider, *pKey, JWTClaimRule::makeIDToken( _settings._issuer, _settings._listClientID, now, _settings._clockSkew ) );
        if ( token.has_value() == false )
        {
            outVerification._bRejected = SW_TRUE;
            return Decision::Done;
        }
        const JSONValue claims   = token->getClaims();
        bool            bNonceOk = _settings._bRequireNonce == SW_FALSE;
        if ( bNonceOk == false && pending._nonce.empty() == false )
        {
            vector<string>                           listIgnoredKey;
            const PropertyReadResult<OidcNonceClaim> nonce = JSONFields::readExternal<OidcNonceClaim>( claims, "oidc id token", listIgnoredKey );
            bNonceOk                                       = nonce._bValid && pending._nonce.isEqual( nonce._value._nonce );
        }
        // 주체 경로는 프로필 제공자와 같은 점 경로 규칙이다(`PlatformLoginProviderConfig::_subjectPath`).
        string     subject;
        const bool bSubjectOk     = claims.findPathText( _settings._subjectPath, subject ) && subject.empty() == false;
        const bool bTokenRejected = bNonceOk == false || bSubjectOk == false;
        if ( bTokenRejected )
        {
            outVerification._bRejected = SW_TRUE;
            return Decision::Done;
        }
        outVerification._subject = subject;
        if ( _settings._displayNamePath.empty() == false )
            (void)claims.findPathText( _settings._displayNamePath, outVerification._displayName ); // 선택 값이다. 없으면 비워 둔다
        return Decision::Done;
    }
} // namespace sw

#include "OidcLoginProvider.cpp.gen.inl"
