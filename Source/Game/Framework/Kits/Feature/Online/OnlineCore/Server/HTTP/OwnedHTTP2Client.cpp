#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/OwnedHTTP2Client.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"

namespace sw
{
    OwnedHTTP2Client::OwnedHTTP2Client( const IClock& clock )
        : _listTLSContext{}
        , _uniqueSetHost{}
        , _client{ clock }
    {
    }

    OwnedHTTP2Client::~OwnedHTTP2Client()
    {
        shutdown();
    }

    bool OwnedHTTP2Client::initialize( const HTTP2ConnectionDesc& connectionSettings )
    {
        HTTPClientDesc settings;
        settings._maxConcurrentRequests = HTTPConstant::kHTTP2MaxConcurrentRequests;
        return _client.initialize( StreamTransportFactory::createPlatformTransport(), StreamTransportDesc{}, settings, connectionSettings );
    }

    void OwnedHTTP2Client::shutdown()
    {
        _client.shutdown(); // 날아가던 요청을 끝내고 TLS 컨텍스트 빌림을 놓는다
        _listTLSContext.clear();
        _uniqueSetHost.clear();
    }

    expected<void> OwnedHTTP2Client::registerHostTLS( const SecureURL& url, string_view trustFile, string_view trustOption )
    {
        if ( url.empty() )
            return {};
        const HTTPAddress& address = url.getAddress();
        if ( address._bSecure == SW_FALSE )
            return unexpected( Error{ ErrorKind::InvalidArgument, "HTTP/2 needs an https URL", url.str() } );
        if ( _uniqueSetHost.find( address._host ) != _uniqueSetHost.end() )
            return {};
        if ( trustFile.empty() )
        {
            Error error{ ErrorKind::InvalidArgument, "an https URL needs a CA bundle PEM that verifies the provider", trustOption };
            error.appendDetail( " for " ).appendDetail( url.str() );
            return unexpected( error );
        }
        expected<unique_ptr<ITLSContext>> context =
            NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), trustFile, address._host, HTTP2Client::kALPNProtocol );
        if ( context.has_value() == false )
            return unexpected( context.error() );
        _client.registerTLSContext( address._host, context->get() );
        _listTLSContext.push_back( std::move( *context ) );
        _uniqueSetHost.insert( address._host );
        return {};
    }
} // namespace sw
