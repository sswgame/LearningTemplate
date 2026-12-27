#include "pch.h"

#include "Engine/Network/HTTP/IHTTPClient.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"

namespace sw
{
    HTTPClientResponse NullHTTPClient::send( const HTTPClientRequest& /*request*/ )
    {
        HTTPClientResponse response;
        response.setTransportFailed( "network disabled" );
        return response;
    }
} // namespace sw
