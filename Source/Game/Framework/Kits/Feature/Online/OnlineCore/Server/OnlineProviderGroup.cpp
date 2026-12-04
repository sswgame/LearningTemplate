#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"

#include "Engine/Config/Server/ServerSecret.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/OwnedHTTP2Client.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/ServiceAccountTokenSource.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

namespace sw
{
    OnlineProviderClients::OnlineProviderClients( const IClock& clock, const HTTP2ConnectionDesc& http2Settings )
        : _pClock{ &clock }
        , _http2Settings{ http2Settings }
        , _listHTTPClient{}
        , _listHTTP2Client{}
    {
    }

    OnlineProviderClients::~OnlineProviderClients()
    {
        shutdown();
    }

    OnlineProviderClients::OnlineProviderClients( OnlineProviderClients&& other ) noexcept
        : _pClock{ other._pClock }
        , _http2Settings{ other._http2Settings }
        , _listHTTPClient{ std::move( other._listHTTPClient ) }
        , _listHTTP2Client{ std::move( other._listHTTP2Client ) }
    {
    }

    expected<OwnedHTTPClient*> OnlineProviderClients::startHTTPClient()
    {
        unique_ptr<OwnedHTTPClient>& client = _listHTTPClient.emplace_back( make_unique<OwnedHTTPClient>( *_pClock ) );
        if ( client->initialize( HTTPClientDesc{} ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "cannot start the HTTP client of the online provider" } );
        return client.get();
    }

    expected<OwnedHTTP2Client*> OnlineProviderClients::startHTTP2Client()
    {
        unique_ptr<OwnedHTTP2Client>& client = _listHTTP2Client.emplace_back( make_unique<OwnedHTTP2Client>( *_pClock ) );
        HTTPClientDesc                settings; // 시한 · 응답 본문 상한은 HTTP/1.1 과 같은 기본값이다. 한 연결에 다중화하므로 동시 요청만 넓힌다
        settings._maxConcurrentRequests = HTTPConstant::kHTTP2MaxConcurrentRequests;
        if ( client->initialize( settings, _http2Settings ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "cannot start the HTTP/2 client of the online provider" } );
        return client.get();
    }

    expected<OwnedHTTPClient*> OnlineProviderClients::startServiceAccountClient( const ServiceAccountClientDesc& desc, ServiceAccountCredentials& outCredentials, SecureURL& inoutBaseURL )
    {
        SecretText serviceAccountJSON; // 키가 든 글이라 사라질 때 지워진다
        const bool bSecretRead = desc._environment.empty() == false && ServerSecret::read( desc._environment, serviceAccountJSON ) && serviceAccountJSON.empty() == false;
        if ( bSecretRead == false )
            return unexpected( Error{ ErrorKind::NotFound, "the service account environment variable is not set", desc._environment } );
        const expected<void> read = ServiceAccountCredentials::read( serviceAccountJSON.reveal(), outCredentials ).and_then( [&]
        { return outCredentials._tokenURL.overrideFromConfig( desc._tokenURL ); } )
                                        .and_then( [&]
        { return inoutBaseURL.overrideFromConfig( desc._baseURL ); } );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        return startHTTPClient().and_then( [&]( OwnedHTTPClient* pClient ) -> expected<OwnedHTTPClient*>
        {
            const expected<void> tls = pClient->registerHostTLS( outCredentials._tokenURL, desc._trustFile, desc._pTrustOption ).and_then( [&]
            { return pClient->registerHostTLS( inoutBaseURL, desc._trustFile, desc._pTrustOption ); } );
            if ( tls.has_value() == false )
                return unexpected( tls.error() );
            return pClient;
        } );
    }

    void OnlineProviderClients::shutdown()
    {
        for ( const unique_ptr<OwnedHTTPClient>& client : _listHTTPClient )
        {
            client->shutdown();
        }
        for ( const unique_ptr<OwnedHTTP2Client>& client : _listHTTP2Client )
        {
            client->shutdown();
        }
    }
} // namespace sw
