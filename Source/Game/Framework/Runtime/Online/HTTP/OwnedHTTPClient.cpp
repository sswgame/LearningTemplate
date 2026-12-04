#include "pch.h"

#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    HTTPClientTLSSet::HTTPClientTLSSet()
        : _listTLSContext{}
        , _listHost{}
    {
    }

    HTTPClientTLSSet::~HTTPClientTLSSet() = default;

    expected<ITLSContext*> HTTPClientTLSSet::add( const SecureURL& url, string_view trustFile, string_view trustOption, string_view alpnProtocol )
    {
        if ( url.empty() )
            return nullptr;
        const HTTPAddress& address = url.getAddress();
        if ( address._bSecure == SW_FALSE )
        {
            if ( alpnProtocol.empty() )
                return nullptr; // 평문은 개발 빌드의 루프백 주소뿐이다(`SecureURL::parseDevelopmentLoopback`)
            Error error{ ErrorKind::InvalidArgument, "the protocol negotiates ALPN and needs an https URL", url.str() };
            error.appendDetail( " - ALPN " ).appendDetail( alpnProtocol );
            return unexpected( error );
        }
        if ( VectorUtil::contains( _listHost, address._host ) )
            return nullptr;
        if ( trustFile.empty() )
        {
            Error error{ ErrorKind::InvalidArgument, "an https URL needs a CA bundle PEM that verifies the provider", trustOption };
            error.appendDetail( " for " ).appendDetail( url.str() );
            return unexpected( error );
        }
        expected<unique_ptr<ITLSContext>> context = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), trustFile, address._host, alpnProtocol );
        if ( context.has_value() == false )
            return unexpected( context.error() );
        ITLSContext* const pContext = context->get();
        _listTLSContext.push_back( std::move( *context ) );
        _listHost.push_back( address._host );
        return pContext;
    }

    void HTTPClientTLSSet::clear()
    {
        _listTLSContext.clear();
        _listHost.clear();
    }
} // namespace sw
