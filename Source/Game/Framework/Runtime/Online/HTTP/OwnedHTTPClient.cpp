#include "pch.h"

#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    OwnedHTTPClient::OwnedHTTPClient( const IClock& clock, HTTPProtocolMode protocolMode )
        : _listTLSContext{}
        , _listHost{}
        , _client{ clock }
        , _protocolMode{ protocolMode }
    {
    }

    OwnedHTTPClient::~OwnedHTTPClient()
    {
        shutdown();
    }

    bool OwnedHTTPClient::initialize( const HTTPClientDesc& settings, const HTTP2ConnectionDesc& http2Settings )
    {
        return _client.initialize( StreamTransportFactory::createPlatformTransport(), StreamTransportDesc{}, settings, http2Settings );
    }

    void OwnedHTTPClient::shutdown()
    {
        _client.shutdown(); // 클라이언트가 컨텍스트 빌림을 먼저 놓아야 지울 수 있다
        _listTLSContext.clear();
        _listHost.clear();
    }

    expected<void> OwnedHTTPClient::registerHostTLS( const SecureURL& url, string_view trustFile, string_view trustOption )
    {
        if ( url.empty() )
            return {};
        const HTTPAddress& address       = url.getAddress();
        const bool         bRequireHTTP2 = _protocolMode == HTTPProtocolMode::RequireHTTP2;
        if ( address._bSecure == SW_FALSE )
        {
            if ( bRequireHTTP2 == false )
                return {}; // 평문은 개발 빌드의 루프백 주소뿐이다(`SecureURL::parseDevelopmentLoopback`). ALPN 이 없어 HTTP/1.1 로 간다
            Error error{ ErrorKind::InvalidArgument, "the protocol negotiates ALPN and needs an https URL", url.str() };
            error.appendDetail( " - ALPN " ).appendDetail( HTTPClient::kHTTP2ProtocolID );
            return unexpected( error );
        }
        if ( VectorUtil::contains( _listHost, address._host ) )
            return {};
        if ( trustFile.empty() )
        {
            Error error{ ErrorKind::InvalidArgument, "an https URL needs a CA bundle PEM that verifies the provider", trustOption };
            error.appendDetail( " for " ).appendDetail( url.str() );
            return unexpected( error );
        }
        // 적은 순서가 좋아하는 순서다(RFC 7301 3.1). HTTP/2 만 받는 묶음은 `h2` 만 제시해, ALPN 을 아는 서버가 `h2` 를 받지 않으면 핸드셰이크에서 끝난다(RFC 7301 3.2).
        vector<string> listALPNProtocol;
        listALPNProtocol.push_back( HTTPClient::kHTTP2ProtocolID );
        if ( bRequireHTTP2 == false )
            listALPNProtocol.push_back( HTTPClient::kHTTP1ProtocolID );
        expected<unique_ptr<ITLSContext>> context = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), trustFile, address._host, listALPNProtocol );
        if ( context.has_value() == false )
            return unexpected( context.error() );
        _client.registerTLSContext( address._host, context->get() );
        _listTLSContext.push_back( std::move( *context ) );
        _listHost.push_back( address._host );
        return {};
    }
} // namespace sw
