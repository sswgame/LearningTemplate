#include "pch.h"

#include "Engine/Diagnostics/Telemetry/ICrashReportUploader.h"

#include "Core/File/FileUtil.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"
#include "Engine/Network/HTTP/IHTTPClient.h"

namespace sw
{
    template class IUploader<CrashReportPayload>;

    namespace
    {
        struct ICrashReportUploaderInternal
        {

            static void appendPartHeader( SecretBuffer& inoutBody, string_view fieldName, string_view fileName, string_view contentType )
            {
                inoutBody.append( "--" );
                inoutBody.append( HTTPCrashReportUploader::kBoundary );
                inoutBody.append( "\r\nContent-Disposition: form-data; name=\"" );
                inoutBody.append( fieldName );
                inoutBody.append( "\"" );
                if ( fileName.empty() == false )
                {
                    inoutBody.append( "; filename=\"" );
                    inoutBody.append( fileName );
                    inoutBody.append( "\"" );
                }
                inoutBody.append( "\r\nContent-Type: " );
                inoutBody.append( contentType );
                inoutBody.append( "\r\n\r\n" );
            }

            /** @brief 파일의 multipart 필드 이름 — 덤프는 미니덤프 엔드포인트들이 받는 이름이다. */
            static string makeFieldName( string_view fileName )
            {
                if ( PathUtil::hasExtension( fileName, ".dmp" ) )
                    return "upload_file_minidump";
                string field( "attachment_" );
                field += fileName;
                return field;
            }
        };
    } // namespace

    HTTPCrashReportUploader::HTTPCrashReportUploader( IHTTPClient& client, SecureURL endpoint )
        : _endpoint{ std::move( endpoint ) }
        , _pClient{ &client }
    {
    }

    TelemetryUploadResult HTTPCrashReportUploader::upload( const CrashReportPayload& payload )
    {
        using Internal = ICrashReportUploaderInternal;
        HTTPClientRequest request;
        request._method  = HTTPMethod::Post;
        request._url     = _endpoint;
        request._timeout = kUploadTimeout;
        StringBuilder<constant::buffer::kMax128> contentType;
        contentType.appendFormat( "multipart/form-data; boundary=%#", kBoundary );
        request._listHeader.push_back( HTTPHeader{ "Content-Type", contentType.toString() } );
        request._listHeader.push_back( HTTPHeader{ "X-Crash-Session", payload._sessionID } );
        Internal::appendPartHeader( request._bodyBytes, "manifest", "", "application/json" );
        request._bodyBytes.append( payload._manifest );
        request._bodyBytes.append( "\r\n" );
        for ( const AbsolutePath& path : payload._listFilePath )
        {
            // 못 읽은 파일을 빼고 보내면 받는 쪽이 받아도 그 파일(덤프일 수 있다)은 가지 않았는데 묶음이 Sent 가 되어 덤프가 지워진다. 실패로 두고 다음에 다시 보낸다.
            vector<uint8> bytes;
            if ( FileUtil::readFile( path, bytes, ByteRange::whole(), kMaxFileBytes ).has_value() == false )
            {
                SW_LOG_WARNING_ID( "CrashReportUploader.FileUnreadable", "Crash report '%#': '%#' could not be read - not sent", payload._sessionID.c_str(), path.str() );
                return TelemetryUploadResult::Failed;
            }
            const string fileName{ PathUtil::getFileNamePart( path.str() ) };
            Internal::appendPartHeader( request._bodyBytes, Internal::makeFieldName( fileName ), fileName, "application/octet-stream" );
            request._bodyBytes.append( bytes.data(), bytes.size() );
            request._bodyBytes.append( "\r\n" );
        }
        request._bodyBytes.append( "--" );
        request._bodyBytes.append( kBoundary );
        request._bodyBytes.append( "--\r\n" );
        const HTTPClientResponse response = _pClient->send( request );
        if ( response.isSuccess() )
            return TelemetryUploadResult::Sent;
        SW_LOG_INFO_ID( "CrashReportUploader.CrashReportNotAccepted", "Crash report '%#' was not accepted (status %#, %#)", payload._sessionID.c_str(), response.getStatusCode(), response.getFailureText() );
        return TelemetryUploadResult::Failed;
    }
} // namespace sw
