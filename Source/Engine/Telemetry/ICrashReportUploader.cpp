#include "pch.h"

#include "Engine/Telemetry/ICrashReportUploader.h"

#include "Core/File/FileUtil.h"

#include "Engine/Network/IHTTPClient.h"

namespace sw
{
    template class IUploader<CrashReportPayload>;

    namespace
    {
        struct CrashReportUploaderInternal
        {

            static void appendPartHeader( string& inoutBody, string_view fieldName, string_view fileName, string_view contentType )
            {
                inoutBody += "--";
                inoutBody += HTTPCrashReportUploader::kBoundary;
                inoutBody += "\r\nContent-Disposition: form-data; name=\"";
                inoutBody += fieldName;
                inoutBody += "\"";
                if ( fileName.empty() == false )
                {
                    inoutBody += "; filename=\"";
                    inoutBody += fileName;
                    inoutBody += "\"";
                }
                inoutBody += "\r\nContent-Type: ";
                inoutBody += contentType;
                inoutBody += "\r\n\r\n";
            }

            /** @brief 파일의 multipart 필드 이름 — 덤프는 미니덤프 엔드포인트들이 받는 이름이다. */
            static string makeFieldName( string_view fileName )
            {
                if ( PathText::hasExtension( fileName, ".dmp" ) )
                    return "upload_file_minidump";
                string field( "attachment_" );
                field += fileName;
                return field;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    HTTPCrashReportUploader::HTTPCrashReportUploader( IHTTPClient& client, const SecureURL& endpoint )
        : _endpoint{ endpoint }
        , _pClient{ &client }
    {
    }

    TelemetryUploadResult HTTPCrashReportUploader::upload( const CrashReportPayload& payload )
    {
        using Internal = CrashReportUploaderInternal;
        HTTPRequest request;
        request._method = "POST";
        request._url    = _endpoint;
        StringBuilder<constant::buffer::kMax128> contentType;
        contentType.appendFormat( "multipart/form-data; boundary=%#", kBoundary );
        request._listHeader.push_back( { "Content-Type", string( contentType.view() ) } );
        request._listHeader.push_back( { "X-Crash-Session", payload._sessionID } );
        Internal::appendPartHeader( request._body, "manifest", "", "application/json" );
        request._body += payload._manifest;
        request._body += "\r\n";
        for ( const AbsolutePath& path : payload._listFilePath )
        {
            // 못 읽은 파일을 빼고 보내면 받는 쪽이 받아도 그 파일(덤프일 수 있다)은 가지 않았는데 묶음이 Sent 가 되어 덤프가 지워진다. 실패로 두고 다음에 다시 보낸다.
            vector<uint8> bytes;
            if ( FileUtil::readFile( path, bytes, ByteRange::whole(), kMaxFileBytes ).has_value() == false )
            {
                SW_LOG_WARNING_ID( "CrashReportUploader.FileUnreadable", "Crash report '%#': '%#' could not be read - not sent", payload._sessionID.c_str(), path.str() );
                return TelemetryUploadResult::Failed;
            }
            const string fileName{ PathText::getFileNamePart( path.str() ) };
            Internal::appendPartHeader( request._body, Internal::makeFieldName( fileName ), fileName, "application/octet-stream" );
            request._body.append( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
            request._body += "\r\n";
        }
        request._body += "--";
        request._body += kBoundary;
        request._body += "--\r\n";
        const HTTPResponse response = _pClient->send( request );
        if ( response.isSuccess() )
            return TelemetryUploadResult::Sent;
        SW_LOG_INFO_ID( "CrashReportUploader.CrashReportNotAccepted", "Crash report '%#' was not accepted (status %#, %#)", payload._sessionID.c_str(), response._status, response._error.c_str() );
        return TelemetryUploadResult::Failed;
    }
} // namespace sw
