#include "pch.h"

#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"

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
        return _client.initialize( StreamTransportFactory::createPlatformTransport(), StreamTransportDesc{}, HTTPClientDesc{} );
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
} // namespace sw
