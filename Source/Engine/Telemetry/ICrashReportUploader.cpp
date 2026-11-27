#include "pch.h"

#include "Engine/Telemetry/ICrashReportUploader.h"

#include "Core/File/FileUtil.h"

#include "Engine/Network/IHTTPClient.h"

namespace sw
{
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
    CrashReportUploadResult NullCrashReportUploader::upload( const CrashReportUploadBundle& bundle )
    {
        (void)bundle;
        return CrashReportUploadResult::Kept;
    }

    HTTPCrashReportUploader::HTTPCrashReportUploader( IHTTPClient& client, const SecureURL& endpoint )
        : _endpoint{ endpoint }
        , _pClient{ &client }
    {
    }

    CrashReportUploadResult HTTPCrashReportUploader::upload( const CrashReportUploadBundle& bundle )
    {
        using Internal = CrashReportUploaderInternal;
        HTTPRequest request;
        request._method = "POST";
        request._url    = _endpoint;
        StringBuilder<constant::buffer::kMax128> contentType;
        contentType.appendFormat( "multipart/form-data; boundary=%#", kBoundary );
        request._listHeader.push_back( { "Content-Type", string( contentType.view() ) } );
        request._listHeader.push_back( { "X-Crash-Session", bundle._sessionID } );
        Internal::appendPartHeader( request._body, "manifest", "", "application/json" );
        request._body += bundle._manifest;
        request._body += "\r\n";
        for ( const AbsolutePath& path : bundle._listFilePath )
        {
            vector<uint8> bytes;
            if ( FileUtil::readFile( path, bytes ).has_value() == false )
                continue;
            const string fileName = PathText::getFileNamePart( path.str() );
            Internal::appendPartHeader( request._body, Internal::makeFieldName( fileName ), fileName, "application/octet-stream" );
            request._body.append( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
            request._body += "\r\n";
        }
        request._body += "--";
        request._body += kBoundary;
        request._body += "--\r\n";
        const HTTPResponse response = _pClient->send( request );
        if ( response.isSuccess() )
            return CrashReportUploadResult::Sent;
        SW_LOG_INFO_ID( "CrashReportUploader.CrashReportNotAccepted", "Crash report '%#' was not accepted (status %#, %#)", bundle._sessionID.c_str(), response._status, response._error.c_str() );
        return CrashReportUploadResult::Failed;
    }
} // namespace sw
