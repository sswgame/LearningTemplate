#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/Platform/ProfileAPILoginProvider.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/Server/ServerSecret.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/URLTextUtil.h"
#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

namespace sw
{
    unique_ptr<IPlatformLoginProvider> ProfileAPILoginProvider::create( const PlatformLoginProviderConfig& settings, HTTPClient* pHTTPClient )
    {
        if ( settings._kind != PlatformLoginProviderKind::TicketQuery )
            return sw::make_unique<ProfileAPILoginProvider>( settings, pHTTPClient );
        SecretText key;
        if ( ServerSecret::read( settings._keySecretEnvironment, Requirement::Required, key ) == false )
        {
            SW_LOG_ERROR_ID( "ProfileAPILoginProvider.LoginProviderKeyEnvironment", "Login provider '%#': the key environment variable '%#' is not set", settings._name, settings._keySecretEnvironment );
            return nullptr;
        }
        if ( isQuerySafe( key.reveal() ) == false )
        {
            SW_LOG_ERROR_ID( "ProfileAPILoginProvider.LoginProviderKeyCharacters", "Login provider '%#': the key has characters that cannot go into a query", settings._name );
            return nullptr;
        }
        return sw::make_unique<ProfileAPILoginProvider>( settings, pHTTPClient, key );
    }

    ProfileAPILoginProvider::ProfileAPILoginProvider( const PlatformLoginProviderConfig& settings, HTTPClient* pHTTPClient, const SecretText& key )
        : _settings{ settings }
        , _key{ key }
        , _mapRequestToVerification{}
        , _verificationBuffer{}
        , _pHTTPClient{ pHTTPClient }
        , _verificationIDAllocator{}
    {
    }

    ProfileAPILoginProvider::~ProfileAPILoginProvider() = default;

    bool ProfileAPILoginProvider::isQuerySafe( string_view text )
    {
        return URLTextUtil::isSafeText( text, "-_." );
    }

    string ProfileAPILoginProvider::makeRequestURL( string_view ticket ) const
    {
        StringBuilder<constant::buffer::kMax2048> url;
        const string&                             profileURL = _settings._profileURL.str();
        url.appendFormat( "%#%#%#=%#&%#=%#&%#=%#", profileURL, profileURL.find( '?' ) == string::npos ? "?" : "&", _settings._keyParam, _key.reveal(),
                          _settings._ticketParam, ticket, _settings._identityParam, _settings._identity );
<<<<<<< HEAD
        return url.toString();
=======
        string result = url.toString();
        url.secureZero(); // 서버 비밀 키와 티켓이 스택 버퍼에 남지 않게 한다
        return result;
>>>>>>> w-qu
    }

    uint64 ProfileAPILoginProvider::submitVerification( const SecretBytes& ticketBytes, UnixMilliseconds /*now*/ )
    {
        const uint64      verificationID = _verificationIDAllocator.allocate();
        const string_view ticket         = ticketBytes.revealText();
        HTTPClientRequest request;
        request._timeout = _settings._requestTimeout;
        if ( _settings._kind == PlatformLoginProviderKind::TicketQuery )
        {
            if ( isQuerySafe( ticket ) == false )
            {
                // 쿼리에 실을 수 없는 티켓은 제공자에 묻지 않고 거절한다(다른 인자를 끼워 넣는 길을 막는다).
                _verificationBuffer.push( PlatformLoginVerification{} );
                PlatformLoginVerification& verification = _verificationBuffer.getLast();
                verification._verificationID            = verificationID;
                verification._bRejected                 = SW_TRUE;
                return verificationID;
            }
            string              requestURL = makeRequestURL( ticket );
            expected<SecureURL> sameOrigin = _settings._profileURL.parseSameOrigin( requestURL );
            StringUtil::wipeSecret( requestURL ); // 서버 비밀 키가 든 사본이다
            if ( sameOrigin.has_value() == false )
            {
                // 설정한 인자 이름 · 값이 주소의 출처를 바꾼다. 비밀 키를 다른 출처로 보내지 않고, 티켓 탓이 아니므로 닿지 못함으로 끝낸다.
                SW_LOG_ERROR_ID( "ProfileAPILoginProvider.RequestLeavesProfileURL", "The ticket query was not sent: %#", sameOrigin.error() );
                _verificationBuffer.push( PlatformLoginVerification{} );
                PlatformLoginVerification& verification = _verificationBuffer.getLast();
                verification._verificationID            = verificationID;
                verification._bUnavailable              = SW_TRUE;
                return verificationID;
            }
            request._url = std::move( *sameOrigin );
        }
        else
        {
            request._url = _settings._profileURL;
            request._listHeader.push_back( HTTPHeader::makeBearerAuthorization( ticket ) );
        }
        request._listHeader.push_back( HTTPHeader{ "Accept", "application/json" } );
        _mapRequestToVerification[_pHTTPClient->submitRequest( request )] = verificationID;
        return verificationID;
    }

    int32 ProfileAPILoginProvider::pollVerifications( vector<PlatformLoginVerification>& outListVerification )
    {
        return static_cast<int32>( _verificationBuffer.moveAllTo( outListVerification ) );
    }

    void ProfileAPILoginProvider::update( UnixMilliseconds /*now*/ )
    {
        _pHTTPClient->update();
        vector<HTTPClientResponse> listResponse;
        (void)_pHTTPClient->pollResponses( listResponse );
        for ( const HTTPClientResponse& response : listResponse )
        {
            const auto requestIt = _mapRequestToVerification.find( response._requestID );
            if ( requestIt == _mapRequestToVerification.end() )
                continue;
            _verificationBuffer.push( PlatformLoginVerification{} );
            PlatformLoginVerification& verification = _verificationBuffer.getLast();
            verification._verificationID            = requestIt->second;
            _mapRequestToVerification.erase( requestIt );
            readVerification( response, verification );
        }
    }

    void ProfileAPILoginProvider::readVerification( const HTTPClientResponse& response, PlatformLoginVerification& outVerification ) const
    {
        if ( response.getKind() == HTTPResponseKind::Denied )
        {
            outVerification._bRejected = SW_TRUE;
            return;
        }
        JSONDocument document{ TextCase::Exact };
        if ( response.isSuccess() == false || document.tryParse( response.getBodyText() ) == false )
        {
            outVerification._bUnavailable = SW_TRUE;
            return;
        }
        bool bResultOk = true;
        if ( _settings._kind == PlatformLoginProviderKind::TicketQuery )
        {
            string result;
            bResultOk = document.getRoot().findPathText( _settings._resultPath, result ) && result == _settings._resultValue;
        }
        else
        {
            // 액세스 토큰은 그 토큰을 받은 앱이 우리 앱일 때만 받는다 — 다른 앱이 받은 토큰으로 로그인하는 치환을 막는다.
            string audience;
            bResultOk = document.getRoot().findPathText( _settings._audiencePath, audience ) && VectorUtil::contains( _settings._listClientID, audience );
        }
        const bool bSubject = bResultOk && document.getRoot().findPathText( _settings._subjectPath, outVerification._subject );
        if ( bSubject == false || outVerification._subject.empty() )
        {
            outVerification._subject.clear();
            outVerification._bRejected = SW_TRUE;
            return;
        }
        if ( _settings._displayNamePath.empty() == false )
            (void)document.getRoot().findPathText( _settings._displayNamePath, outVerification._displayName ); // 선택 값이다 — 없으면 비워 둔다
    }
} // namespace sw
