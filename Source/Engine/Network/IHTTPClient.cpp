#include "pch.h"

#include "Engine/Network/IHTTPClient.h"

#include "Engine/Network/HTTPMessageParser.h"

namespace sw
{
    HTTPClientResponse NullHTTPClient::send( const HTTPClientRequest& request )
    {
        (void)request;
        HTTPClientResponse response;
        response.setTransportFailed( "network disabled" );
        return response;
    }
} // namespace sw
