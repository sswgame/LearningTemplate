#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/LoopbackPkceLoginClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"

namespace sw
{
    namespace
    {
        struct LoopbackPkceLoginClientInternal
        {
            static constexpr int32 kVerifierBytes  = 32; ///< base64url 로 43자이다. RFC 7636 의 43~128자 범위 안이다
            static constexpr int32 kStateBytes     = 16;
            static constexpr utf8  kCallbackPath[] = "/callback";
            static constexpr utf8  kDonePage[]     = "<html><body>Sign-in finished. You can close this window and return to the game.</body></html>";

            static void setPage( HTTPServerResponse& outResponse, int32 statusCode )
            {
                outResponse._statusCode = statusCode;
                outResponse._listHeader.push_back( HTTPHeader{ "Content-Type", "text/html; charset=utf-8" } );
                outResponse._listHeader.push_back( HTTPHeader{ "Cache-Control", "no-store" } );
                const string_view page{ kDonePage };
                outResponse._bodyBytes.assign( reinterpret_cast<const uint8*>( page.data() ), reinterpret_cast<const uint8*>( page.data() ) + page.size() );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    LoopbackPkceLoginClient::LoopbackPkceLoginClient( const IClock& clock )
        : _redirectServer{ clock }
        , _httpClient{ clock }
        , _listProviderSettings{}
        , _listPending{}
        , _exchangeTable{}
        , _resultBuffer{}
        , _pProvider{ nullptr }
        , _pBrowser{ nullptr }
        , _now{ 0 }
        , _requestIDAllocator{}
    {
    }

    LoopbackPkceLoginClient::~LoopbackPkceLoginClient()
    {
        shutdown();
    }

    bool LoopbackPkceLoginClient::initialize( unique_ptr<IStreamTransport> serverTransport, unique_ptr<IStreamTransport> clientTransport,
                                              const StreamTransportDesc& transportSettings, INetSecurityProvider* pProvider, IExternalBrowser* pBrowser,
                                              const vector<PkceLoginProviderDesc>& listProviderSettings, Duration redirectRequestTimeout )
    {
        if ( pProvider == nullptr || pBrowser == nullptr )
            return false;
        _pProvider            = pProvider;
        _pBrowser             = pBrowser;
        _listProviderSettings = listProviderSettings;
        HTTPServerDesc serverSettings; // 127.0.0.1:0 으로 연다. 다른 기계에서 닿지 않고 포트는 OS 가 고른다
        serverSettings._requestTimeoutMs = redirectRequestTimeout;
        if ( _redirectServer.initialize( std::move( serverTransport ), transportSettings, serverSettings, SW_DELEGATE_METHOD( HTTPRequestFunction, &LoopbackPkceLoginClient::onHTTPRequest, this ) ) == false )
            return false;
        // 토큰 주소가 `h2` 를 고를 때의 상한은 게임 클라이언트 값이다(이 프로세스에는 온라인 서버 설정이 없다).
        return _httpClient.initialize( std::move( clientTransport ), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() );
    }

    void LoopbackPkceLoginClient::shutdown()
    {
        for ( PendingLogin& pending : _listPending )
        {
            finish( pending, false, true, "client shut down", SecretBuffer{} );
        }
        _listPending.clear();
        _exchangeTable.cancelAll();
        _redirectServer.shutdown();
        _httpClient.shutdown();
    }

    uint64 LoopbackPkceLoginClient::beginLogin( string_view provider, const LoginNonce& serverNonce, MonotonicMilliseconds now )
    {
        using Internal         = LoopbackPkceLoginClientInternal;
        const uint64 requestID = _requestIDAllocator.allocate();
        PendingLogin pending;
        pending._requestID                     = requestID;
        pending._provider                      = string( provider );
        pending._nonce                         = serverNonce.getText(); // 서버가 낸 nonce — 서버가 한 번만 받는다(재사용한 ID 토큰을 막는다)
        const PkceLoginProviderDesc* pSettings = findSettings( provider );
        const bool                   bSecrets  = pSettings != nullptr && makeRandomText( Internal::kVerifierBytes, pending._codeVerifier ) &&
                              makeRandomText( Internal::kStateBytes, pending._state );
        uint8      arrChallenge[NetSecurityConstant::kSHA256Size];
        const bool bChallenge = bSecrets && _pProvider->computeSHA256( reinterpret_cast<const uint8*>( pending._codeVerifier.reveal().data() ),
                                                                       static_cast<int32>( pending._codeVerifier.size() ), arrChallenge );
        if ( bChallenge == false )
        {
            finish( pending, false, false, pSettings == nullptr ? "unknown provider" : "could not make PKCE secrets", SecretBuffer{} );
            return requestID;
        }
        vector<HTTPHeader> listQuery;
        listQuery.push_back( HTTPHeader{ "response_type", "code" } );
        listQuery.push_back( HTTPHeader{ "client_id", pSettings->_clientID } );
        listQuery.push_back( HTTPHeader{ "redirect_uri", makeRedirectURI() } );
        listQuery.push_back( HTTPHeader{ "scope", pSettings->_scope } );
        listQuery.push_back( HTTPHeader{ "state", string( pending._state.reveal() ) } );
        listQuery.push_back( HTTPHeader{ "nonce", string( pending._nonce.reveal() ) } );
        listQuery.push_back( HTTPHeader{ "code_challenge", Base64Util::encode( arrChallenge, sizeof( arrChallenge ), Base64Alphabet::URLSafe ) } );
        listQuery.push_back( HTTPHeader{ "code_challenge_method", "S256" } );
        const bool   bHasQuery = pSettings->_authorizationURL.find( '?' ) != string::npos;
        SecretBuffer query;
        HTTPHeader::encodeForm( listQuery, query );
        StringBuilder<constant::buffer::kMax2048> url; // 브라우저에 넘기는 주소다 — 값(state · nonce · 챌린지)은 이미 주소창에 보인다
        url.appendFormat( "%#%#%#", pSettings->_authorizationURL, bHasQuery ? "&" : "?", query.view() );
        if ( _pBrowser->openURL( url.view() ) == false )
        {
            finish( pending, false, false, "could not open the system browser", SecretBuffer{} );
            return requestID;
        }
        pending._deadline = now + pSettings->_timeout;
        _listPending.push_back( pending );
        return requestID;
    }

    void LoopbackPkceLoginClient::update( MonotonicMilliseconds now )
    {
        _now = now;
        _redirectServer.update();
        _httpClient.update();
        vector<HTTPClientResponse> listResponse;
        (void)_httpClient.pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            (void)_exchangeTable.answer( response._requestID, response );
        }
        for ( size_t pendingIndex = 0; pendingIndex < _listPending.size(); )
        {
            PendingLogin& pending = _listPending[pendingIndex];
            if ( now < pending._deadline )
            {
                ++pendingIndex;
                continue;
            }
            finish( pending, false, true, "sign-in timed out", SecretBuffer{} );
            _listPending.erase( _listPending.begin() + static_cast<ptrdiff_t>( pendingIndex ) );
        }
    }

    int32 LoopbackPkceLoginClient::pollResults( vector<PlatformLoginClientResult>& outListResult )
    {
        const int32 count = static_cast<int32>( _resultBuffer.getCount() );
        _resultBuffer.moveAllTo( outListResult );
        return count;
    }

    void LoopbackPkceLoginClient::onHTTPRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
    {
        using Internal = LoopbackPkceLoginClientInternal;
        if ( request._method != HTTPMethod::Get || request._path != Internal::kCallbackPath )
        {
            outResponse._statusCode = HTTPConstant::kStatusNotFound;
            return;
        }
        const HTTPHeader* pState = request.findQuery( "state" );
        PendingLogin*     pFound = nullptr;
        for ( PendingLogin& pending : _listPending )
        {
            const bool bMatchingPending = pState != nullptr && pending._state.isEqual( pState->_value );
            if ( bMatchingPending )
                pFound = &pending;
        }
        if ( pFound == nullptr )
        {
            // 모르는 state 이다. 위조이거나 이미 끝난 로그인이므로 어떤 로그인도 바꾸지 않는다.
            outResponse._statusCode = 400;
            return;
        }
        PendingLogin login = *pFound; // 한 번 돌아온 로그인은 기다리지 않는다(같은 state 의 둘째 되돌아옴은 모르는 state 다)
        _listPending.erase( _listPending.begin() + ( pFound - _listPending.data() ) );
        Internal::setPage( outResponse, HTTPConstant::kStatusOk );
        const HTTPHeader*            pError       = request.findQuery( "error" );
        const HTTPHeader*            pCode        = request.findQuery( "code" );
        const PkceLoginProviderDesc* pSettings    = findSettings( login._provider );
        const bool                   bLoginDenied = pError != nullptr || pCode == nullptr || pCode->_value.empty() || pSettings == nullptr;
        if ( bLoginDenied )
        {
            const bool                               bDenied = pError != nullptr && pError->_value == "access_denied";
            StringBuilder<constant::buffer::kMax256> reason;
            if ( pError != nullptr )
                reason.appendFormat( "provider returned %#", pError->_value );
            else
                reason.append( "redirect carried no code" );
            finish( login, false, bDenied, reason.view(), SecretBuffer{} );
            return;
        }
        vector<HTTPHeader> listForm;
        listForm.push_back( HTTPHeader{ "grant_type", "authorization_code" } );
        listForm.push_back( HTTPHeader{ "code", pCode->_value } );
        listForm.push_back( HTTPHeader{ "redirect_uri", makeRedirectURI() } );
        listForm.push_back( HTTPHeader{ "client_id", pSettings->_clientID } );
        listForm.push_back( HTTPHeader{ "code_verifier", string( login._codeVerifier.reveal() ) } );
        HTTPClientRequest tokenRequest;
        tokenRequest._method = HTTPMethod::Post;
        tokenRequest._url    = pSettings->_tokenURL;
        HTTPHeader::encodeForm( listForm, tokenRequest._bodyBytes );
        for ( HTTPHeader& field : listForm )
        {
            StringUtil::wipeSecret( field._value ); // 인가 코드 · code_verifier 의 평문 사본이다
        }
        login._codeVerifier.secureZero(); // 완료 람다는 nonce 만 쓴다
        login._state.secureZero();
        tokenRequest._listHeader.push_back( HTTPHeader{ "Content-Type", "application/x-www-form-urlencoded" } );
        tokenRequest._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
        (void)_exchangeTable.track( _httpClient.submitRequest( tokenRequest ), 0, [this, login]( const HTTPClientResponse& response, PendingRequestEnd end )
        {
            if ( end == PendingRequestEnd::Answered )
                finishExchange( login, response );
            else
                finish( login, false, true, "client shut down", SecretBuffer{} );
        } ); // 요청 번호는 겹치지 않는다
    }

    void LoopbackPkceLoginClient::finishExchange( const PendingLogin& login, const HTTPClientResponse& response )
    {
        const PkceLoginProviderDesc* pSettings = findSettings( login._provider );
        JSONDocument                 document{ TextCase::Exact };
        const bool                   bParsed = response.isSuccess() && document.tryParse( response.getBodyText() ) && document.getRoot().isObject();
        const JSONValue              token   = bParsed ? document.getRoot().get( pSettings->_bUseIDToken == SW_TRUE ? "id_token" : "access_token" )
                                                       : JSONValue{};
        if ( token.isString() == false || token.asString().empty() )
        {
            document.secureZero(); // 응답 DOM 의 토큰(갱신 토큰 포함) 사본을 지운다
            finish( login, false, false, response.getKind() == HTTPResponseKind::TransportFailed ? response.getFailureText() : string( "token endpoint refused the code" ), SecretBuffer{} );
            return;
        }
        SecretBuffer ticket; // 토큰을 지우는 버퍼에 바로 쓴다(스택 글 사본을 두지 않는다)
        ticket.append( token.asString() );
        document.secureZero(); // 토큰을 옮긴 뒤 응답 DOM 의 사본을 지운다(`token` 은 여기까지만 쓴다)
        if ( pSettings->_bUseIDToken == SW_TRUE )
        {
            ticket.appendByte( '|' );
            ticket.append( login._nonce.reveal() );
        }
        finish( login, true, false, "", std::move( ticket ) );
    }

    const PkceLoginProviderDesc* LoopbackPkceLoginClient::findSettings( string_view provider ) const
    {
        return VectorUtil::findBy<&PkceLoginProviderDesc::_provider>( _listProviderSettings, provider );
    }

    bool LoopbackPkceLoginClient::makeRandomText( int32 byteCount, SecretText& outText )
    {
        vector<uint8> bytes( static_cast<size_t>( byteCount ), 0 );
        if ( _pProvider->fillRandomBytes( bytes.data(), byteCount ) == false )
            return false;
        string text = Base64Util::encode( bytes.data(), bytes.size(), Base64Alphabet::URLSafe );
        Memory::secureZero( bytes.data(), bytes.size() );
        outText = SecretText( text );
        StringUtil::wipeSecret( text );
        return true;
    }

    void LoopbackPkceLoginClient::finish( const PendingLogin& pending, bool bSucceeded, bool bCancelled, string_view failureText, SecretBuffer&& ticketBytes )
    {
        _resultBuffer.push( PlatformLoginClientResult{} );
        PlatformLoginClientResult& result = _resultBuffer.getLast();
        result._requestID                 = pending._requestID;
        result._provider                  = pending._provider;
        result._ticket                    = std::move( ticketBytes );
        result._failureText               = string( failureText );
        result._bSucceeded                = bSucceeded ? SW_TRUE : SW_FALSE;
        result._bCancelled                = bCancelled ? SW_TRUE : SW_FALSE;
        if ( bSucceeded == false )
            SW_LOG_WARNING_ID( "LoopbackPkceLoginClient.ExternalSignDidNot", "external sign-in with '%#' did not finish: %#", pending._provider.c_str(), result._failureText.c_str() );
    }

    string LoopbackPkceLoginClient::makeRedirectURI() const
    {
        StringBuilder<constant::buffer::kMax64> uri;
        uri.appendFormat( "http://127.0.0.1:%#%#", static_cast<int32>( _redirectServer.getListenPort() ), LoopbackPkceLoginClientInternal::kCallbackPath );
        return string( uri.view() );
    }
} // namespace sw
