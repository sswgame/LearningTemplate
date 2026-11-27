#include "pch.h"

#include "GameFramework/Runtime/Online/HTTP/OwnedHTTPClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Network/Security/INetSecurityProvider.h"
#include "Core/Network/Transport/IStreamTransport.h"

#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Online/HTTP/HTTPTypes.h"
#include "GameFramework/Runtime/Online/Security/NetSecurity.h"

namespace sw
{
    OwnedHTTPClient::OwnedHTTPClient( const IClock& clock )
        : _listTLSContext{}
        , _listHost{}
        , _client{ clock }
    {
    }

    OwnedHTTPClient::~OwnedHTTPClient()
    {
        shutdown();
    }

    bool OwnedHTTPClient::initialize()
    {
        return _client.initialize( StreamTransportFactory::createPlatformTransport(), StreamTransportConfig{}, HTTPClientConfig{} );
    }

    void OwnedHTTPClient::shutdown()
    {
        _client.shutdown(); // 날아가던 요청을 끝내고 TLS 컨텍스트 빌림을 놓는다
        _listTLSContext.clear();
        _listHost.clear();
    }

    expected<void> OwnedHTTPClient::registerHostTLS( const SecureURL& url, string_view trustFile, string_view trustOption )
    {
        const HTTPAddress& address = url.getAddress();
        if ( address._bSecure == SW_FALSE || VectorUtil::contains( _listHost, address._host ) )
            return {}; // 평문은 개발 빌드의 루프백 주소뿐이다(`SecureURL::parseDevelopmentLoopback`)
        if ( trustFile.empty() )
        {
            Error error{ ErrorKind::InvalidArgument, "an https URL needs a CA bundle PEM that verifies the provider", trustOption };
            error.appendDetail( " for " ).appendDetail( url.str() );
            return unexpected( error );
        }
        expected<unique_ptr<ITLSContext>> context = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), trustFile, address._host );
        if ( context.has_value() == false )
            return unexpected( context.error() );
        _client.registerTLSContext( address._host, context->get() );
        _listTLSContext.push_back( std::move( *context ) );
        _listHost.push_back( address._host );
        return {};
    }

    expected<void> OwnedHTTPClient::registerConfiguredHost( string_view url, string_view trustFile, string_view trustOption )
    {
        if ( url.empty() )
            return {};
        const expected<SecureURL> secureURL = SecureURL::parseFromConfig( url );
        if ( secureURL.has_value() == false )
            return unexpected( secureURL.error() );
        return registerHostTLS( *secureURL, trustFile, trustOption );
    }
} // namespace sw
