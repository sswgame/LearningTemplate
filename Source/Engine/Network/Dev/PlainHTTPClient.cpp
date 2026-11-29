#include "pch.h"

#include "Engine/Network/Dev/PlainHTTPClient.h"

#include "Core/Container/vector.h"
#include "Core/Network/Transport/PlatformSocketUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Network/HTTP1MessageHead.h"

namespace sw
{
    namespace
    {
        struct PlainHTTPClientInternal
        {
            static constexpr string_view kScheme        = "http://";
            static constexpr string_view kLineEnd       = HTTP1MessageHead::kLineEnd;
            static constexpr string_view kHeaderEnd     = HTTP1MessageHead::kHeadEnd;
            static constexpr uint16      kDefaultPort   = 80;
            static constexpr int32       kFirstFinal    = 200; ///< 1xx 는 중간 응답이다
            static constexpr int32       kRawBodyFactor = 2;   ///< 원시 바이트 상한 = 머리말 상한 + 본문 상한 × 이 값
            static constexpr int32       kReceiveBytes  = 64 * 1024;
            static constexpr uint8       kFirstVisible  = 0x21;
            static constexpr uint8       kLastVisible   = 0x7E;

            static HTTPResponseParseStatus reject( HTTPResponse& outResponse, const utf8* pReason )
            {
                outResponse._status = 0;
                outResponse._body.clear();
                outResponse._error = pReason;
                return HTTPResponseParseStatus::Rejected;
            }

            static HTTPResponse fail( const utf8* pReason )
            {
                HTTPResponse response;
                response._error = pReason;
                return response;
            }

            /** @brief 남은 시한을 기다림 함수가 받는 ms 로 자릅니다(지났으면 0). */
            static int32 remainingMilliseconds( const Deadline& deadline ) { return PlatformSocketUtil::toWaitMilliseconds( deadline.getRemainingMilliseconds() ); }

            /**
             * @brief chunked 본문(@p bytes — 머리말 뒤)을 풉니다. 머리 줄 · 트레일러는 @p maxLineBytes, 본문 합은 @p maxBodyBytes 까지다.
             */
            static HTTPResponseParseStatus parseChunkedBody( string_view bytes, bool bStreamEnded, uint32 maxLineBytes, uint32 maxBodyBytes, HTTPResponse& outResponse )
            {
                const auto needMore = [&]( string_view rest ) -> HTTPResponseParseStatus
                {
                    if ( rest.size() > maxLineBytes )
                        return reject( outResponse, "chunk header or trailer too large" );
                    return bStreamEnded ? reject( outResponse, "connection closed inside a chunked body" ) : HTTPResponseParseStatus::Incomplete;
                };
                vector<uint8>& body = outResponse._body;
                body.clear();
                size_t position = 0;
                for ( ;; )
                {
                    const string_view rest    = bytes.substr( position );
                    const size_t      lineEnd = rest.find( kLineEnd );
                    if ( lineEnd == string_view::npos )
                        return needMore( rest );
                    if ( lineEnd > maxLineBytes )
                        return reject( outResponse, "chunk header too large" );
                    uint64 chunkSize = 0;
                    if ( HTTP1MessageHead::parseChunkSize( rest.substr( 0, lineEnd ), chunkSize ) == false )
                        return reject( outResponse, "malformed chunk size" );
                    position += lineEnd + kLineEnd.size();
                    if ( chunkSize == 0 )
                        break;
                    if ( chunkSize > maxBodyBytes || body.size() + chunkSize > maxBodyBytes )
                        return reject( outResponse, "response body exceeds the limit" );
                    if ( bytes.size() - position < chunkSize + kLineEnd.size() )
                        return bStreamEnded ? reject( outResponse, "connection closed inside a chunk" ) : HTTPResponseParseStatus::Incomplete;
                    const string_view data = bytes.substr( position, static_cast<size_t>( chunkSize ) );
                    if ( bytes.substr( position + data.size(), kLineEnd.size() ) != kLineEnd )
                        return reject( outResponse, "chunk data is not followed by CRLF" );
                    body.insert( body.end(), data.begin(), data.end() );
                    position += data.size() + kLineEnd.size();
                }
                // 트레일러: 빈 줄까지(필드는 쓰지 않는다).
                const string_view trailer = bytes.substr( position );
                if ( trailer.substr( 0, kLineEnd.size() ) == kLineEnd )
                    return HTTPResponseParseStatus::Complete;
                const size_t trailerEnd = trailer.find( kHeaderEnd );
                if ( trailerEnd == string_view::npos )
                    return needMore( trailer );
                if ( trailerEnd + kHeaderEnd.size() > maxLineBytes )
                    return reject( outResponse, "chunk trailer too large" );
                return HTTPResponseParseStatus::Complete;
            }
        };
    } // namespace

    PlainHTTPClient::PlainHTTPClient( const FileServeConfig& settings )
        : _settings{ settings }
    {
    }

    bool PlainHTTPClient::splitURL( string_view url, string& outHostAndPort, string& outTarget )
    {
        if ( url.substr( 0, PlainHTTPClientInternal::kScheme.size() ) != PlainHTTPClientInternal::kScheme )
            return false;
        for ( const char character : url )
        {
            const uint8 byte = static_cast<uint8>( character );
            if ( byte < PlainHTTPClientInternal::kFirstVisible || byte > PlainHTTPClientInternal::kLastVisible || character == '#' )
                return false;
        }
        const string_view rest         = url.substr( PlainHTTPClientInternal::kScheme.size() );
        const size_t      authorityEnd = rest.find_first_of( "/?" );
        const string_view authority    = rest.substr( 0, authorityEnd );
        if ( authority.empty() || authority.find( '@' ) != string_view::npos )
            return false;
        outHostAndPort.assign( authority.data(), authority.size() );
        const string_view target = authorityEnd == string_view::npos ? string_view{} : rest.substr( authorityEnd );
        outTarget.clear();
        if ( target.empty() || target.front() != '/' )
            outTarget.push_back( '/' );
        outTarget.append( target.data(), target.size() );
        return true;
    }

    bool PlainHTTPClient::isServerRootURL( string_view url )
    {
        string hostAndPort;
        string target;
        return splitURL( url, hostAndPort, target ) && target == "/" && url.back() != '/' && url.find( '?' ) == string_view::npos;
    }

    HTTPResponseParseStatus PlainHTTPClient::parseResponse( string_view bytes, bool bStreamEnded, uint32 maxHeaderBytes, uint32 maxBodyBytes, HTTPResponse& outResponse )
    {
        using Internal      = PlainHTTPClientInternal;
        outResponse._status = 0;
        outResponse._error.clear();
        outResponse._body.clear();
        if ( bytes.size() > uint64{ maxHeaderBytes } + uint64{ maxBodyBytes } * Internal::kRawBodyFactor )
            return Internal::reject( outResponse, "response exceeds the raw size limit" );

        size_t headerEnd = 0;
        switch ( HTTP1MessageHead::findEnd( bytes, maxHeaderBytes, headerEnd ) )
        {
            case HTTPHeadScan::TooLarge:
                return Internal::reject( outResponse, "response header too large" );
            case HTTPHeadScan::NeedMore:
                return bStreamEnded ? Internal::reject( outResponse, "connection closed before the response header ended" ) : HTTPResponseParseStatus::Incomplete;
            case HTTPHeadScan::Found:
                break;
        }
        HTTP1MessageHead head;
        if ( HTTP1MessageHead::parse( bytes.substr( 0, headerEnd ), HTTPMessageKind::Response, head ) == false )
            return Internal::reject( outResponse, head._pError );
        const int32 status = head._statusCode;
        if ( status < Internal::kFirstFinal )
            return Internal::reject( outResponse, "interim (1xx) responses are not supported" ); // GET 만 보내니 서버가 보낼 까닭이 없다

        const string_view       body   = bytes.substr( headerEnd + Internal::kHeaderEnd.size() );
        HTTPResponseParseStatus result = HTTPResponseParseStatus::Incomplete;
        switch ( head._framing )
        {
            case HTTPBodyFraming::None:
                result = HTTPResponseParseStatus::Complete;
                break;
            case HTTPBodyFraming::Chunked:
                result = Internal::parseChunkedBody( body, bStreamEnded, maxHeaderBytes, maxBodyBytes, outResponse );
                break;
            case HTTPBodyFraming::ContentLength:
            {
                if ( head._contentLength > maxBodyBytes )
                    return Internal::reject( outResponse, "response body exceeds the limit" );
                if ( body.size() < head._contentLength )
                    return bStreamEnded ? Internal::reject( outResponse, "connection closed before the body ended" ) : HTTPResponseParseStatus::Incomplete;
                outResponse._body.assign( body.begin(), body.begin() + static_cast<ptrdiff_t>( head._contentLength ) ); // 뒤에 더 온 바이트는 버린다(요청마다 연결을 닫는다)
                result = HTTPResponseParseStatus::Complete;
                break;
            }
            case HTTPBodyFraming::UntilClose:
            {
                if ( body.size() > maxBodyBytes )
                    return Internal::reject( outResponse, "response body exceeds the limit" );
                if ( bStreamEnded == false )
                    return HTTPResponseParseStatus::Incomplete;
                outResponse._body.assign( body.begin(), body.end() );
                result = HTTPResponseParseStatus::Complete;
                break;
            }
        }
        if ( result == HTTPResponseParseStatus::Complete )
            outResponse._status = status;
        else if ( result == HTTPResponseParseStatus::Incomplete )
            outResponse._body.clear();
        return result;
    }

    HTTPResponse PlainHTTPClient::send( const HTTPRequest& request )
    {
        using Internal = PlainHTTPClientInternal;
        if ( request._method != "GET" )
            return Internal::fail( "only GET is supported" );
        string hostAndPort;
        string target;
        if ( splitURL( request._url.str(), hostAndPort, target ) == false ) // 평문 주소는 `SecureURL` 이 개발 빌드의 루프백으로만 만든다
            return Internal::fail( "malformed URL (http:// only, printable ASCII, no userinfo or fragment)" );
        const Deadline deadline = Deadline::afterMilliseconds( SystemMonotonicClock::get(), _settings._requestTimeoutMs );
        NetAddress     address{};
        if ( PlatformSocketUtil::resolveAddress( hostAndPort, Internal::kDefaultPort, address ) == false )
            return Internal::fail( "could not resolve the host" );
        const uint64 socketHandle = PlatformSocketUtil::connectTCPSocket( address, Internal::remainingMilliseconds( deadline ) );
        if ( socketHandle == PlatformSocketUtil::kInvalidSocket )
            return Internal::fail( "could not connect" );

        StringBuilder<constant::buffer::kMax512> requestBuilder;
        requestBuilder.appendFormat( "GET %# HTTP/1.1\r\nHost: %#\r\nConnection: close\r\nAccept-Encoding: identity\r\n\r\n", target, hostAndPort );
        const string_view requestBytes = requestBuilder.view();
        HTTPResponse      response;
        size_t            sentBytes = 0;
        while ( sentBytes < requestBytes.size() )
        {
            const int32 sent = PlatformSocketUtil::sendStream( socketHandle, reinterpret_cast<const uint8*>( requestBytes.data() + sentBytes ), static_cast<int32>( requestBytes.size() - sentBytes ) );
            if ( sent == PlatformSocketUtil::kStreamSendFailed )
            {
                PlatformSocketUtil::closeSocket( socketHandle );
                return Internal::fail( "send failed" );
            }
            sentBytes += static_cast<size_t>( sent );
            if ( sent == 0 && PlatformSocketUtil::waitWritable( socketHandle, Internal::remainingMilliseconds( deadline ) ) == false )
            {
                PlatformSocketUtil::closeSocket( socketHandle );
                return Internal::fail( "request timed out while sending" );
            }
        }

        string        received;
        vector<uint8> buffer( static_cast<size_t>( Internal::kReceiveBytes ) );
        for ( ;; )
        {
            int32                     receivedSize = 0;
            const SocketReceiveResult result       = PlatformSocketUtil::receiveStream( socketHandle, buffer.data(), Internal::kReceiveBytes, receivedSize );
            if ( result == SocketReceiveResult::Error )
            {
                response = Internal::fail( "receive failed" );
                break;
            }
            if ( result == SocketReceiveResult::WouldBlock )
            {
                const int32 remaining = Internal::remainingMilliseconds( deadline );
                if ( remaining == 0 || PlatformSocketUtil::waitReadable( socketHandle, remaining ) == false )
                {
                    response = Internal::fail( "request timed out" );
                    break;
                }
                continue;
            }
            const bool bStreamEnded = receivedSize == 0;
            received.append( reinterpret_cast<const char*>( buffer.data() ), static_cast<size_t>( receivedSize ) );
            const HTTPResponseParseStatus status = parseResponse( received, bStreamEnded, _settings._maxResponseHeaderBytes, _settings._maxResponseBodyBytes, response );
            if ( status != HTTPResponseParseStatus::Incomplete )
                break;
            if ( Internal::remainingMilliseconds( deadline ) == 0 )
            {
                response = Internal::fail( "request timed out" );
                break;
            }
        }
        PlatformSocketUtil::closeSocket( socketHandle );
        return response;
    }
} // namespace sw
