#include "pch.h"

#include "Engine/Diagnostics/Telemetry/ITelemetryUploader.h"

#include "Core/String/StringUtil.h"

#include "Engine/Net/Network/HTTPMessageParser.h"
#include "Engine/Net/Network/IHTTPClient.h"

namespace sw
{
    template class IUploader<TelemetryUploadBatch>;

    HTTPTelemetryUploader::HTTPTelemetryUploader( IHTTPClient& client, const SecureURL& endpoint, const SecretText& apiKey )
        : _endpoint{ endpoint }
        , _apiKey{ apiKey }
        , _pClient{ &client }
    {
    }

    TelemetryUploadResult HTTPTelemetryUploader::upload( const TelemetryUploadBatch& batch )
    {
        HTTPClientRequest request;
        request._method = HTTPMethod::Post;
        request._url    = _endpoint;
        request._bodyBytes.append( batch._content );
        request._listHeader.push_back( HTTPHeader{ "Content-Type", "application/x-ndjson" } );
        request._listHeader.push_back( HTTPHeader{ "X-Telemetry-Session", batch._sessionID } );
        string eventCount;
        StringUtil::appendNumber( eventCount, batch._eventCount );
        request._listHeader.push_back( HTTPHeader{ "X-Telemetry-Events", std::move( eventCount ) } );
        if ( _apiKey.empty() == false )
            request._listHeader.push_back( HTTPHeader{ "X-Api-Key", string( _apiKey.reveal() ) } ); // 머리는 사라질 때 값을 지운다
        const HTTPClientResponse response = _pClient->send( request );
        if ( response.isSuccess() )
            return TelemetryUploadResult::Sent;
        SW_LOG_INFO_ID( "TelemetryUploader.TelemetryUploadNotAccepted", "Telemetry upload of '%#' was not accepted (status %#, %#)", batch._filePath.c_str(), response.getStatusCode(), response.getFailureText() );
        return TelemetryUploadResult::Failed;
    }
} // namespace sw
