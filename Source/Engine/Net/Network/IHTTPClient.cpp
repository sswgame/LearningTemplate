#include "pch.h"

#include "Engine/Net/Network/IHTTPClient.h"

#include "Engine/Net/Network/HTTPMessageParser.h"

namespace sw
{
    HTTPClientResponse NullHTTPClient::send( const HTTPClientRequest& /*request*/ )
    {
        HTTPClientResponse response;
        response.setTransportFailed( "network disabled" );
        return response;
    }
} // namespace sw
