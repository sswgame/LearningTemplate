#include "pch.h"

#include "Dev/Engine/Network/PlainHTTPClient.h"

#include "Core/Container/vector.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Foundation/Network/Transport/PlatformSocketUtil.h"

namespace sw
{
    namespace
    {
        struct PlainHTTPClientInternal
        {
            static constexpr string_view kScheme       = "http://";
            static constexpr uint16      kDefaultPort  = 80;
            static constexpr int32       kReceiveBytes = 64 * 1024;
            static constexpr uint8       kFirstVisible = 0x21;
            static constexpr uint8       kLastVisible  = 0x7E;

            /** @brief 파서 상태를 응답으로 옮깁니다. @p bStreamEnded 면 닫힘을 먼저 알린다(길이 없는 본문의 끝 · 끝나기 전 닫힘의 거절). */
            static HTTPResponseParseStatus takeResponse( HTTPMessageParser& parser, bool bStreamEnded, HTTPResponse& outResponse )
            {
                const StreamParseResult state = bStreamEnded ? parser.finishOnClose() : parser.getState();
                outResponse._status           = 0;
                outResponse._error.clear();
                outResponse._body.clear();
                if ( state == StreamParseResult::NeedMore )
                    return HTTPResponseParseStatus::Incomplete;
                if ( state == StreamParseResult::Failed )
                {
                    outResponse._error = parser.getFailureText();
                    return HTTPResponseParseStatus::Rejected;
                }
                const SecretBuffer& body = parser.getBody();
                outResponse._body.assign( body.data(), body.data() + body.size() );
                outResponse._status = parser.getStatusCode();
                return HTTPResponseParseStatus::Complete;
            }

            static HTTPResponse fail( const utf8* pReason )
            {
                HTTPResponse response;
                response._error = pReason;
                return response;
            }

            /** @brief 남은 시한을 기다림 함수가 받는 ms 로 자릅니다(지났으면 0). */
            static int32 remainingMilliseconds( const Deadline& deadline ) { return PlatformSocketUtil::toWaitMilliseconds( deadline.getRemaining().toMilliseconds() ); }
        };
    } // namespace

    PlainHTTPClient::PlainHTTPClient( const FileServeSettings& settings )
        : _settings{ settings }
    {
    }

    bool PlainHTTPClient::splitURL( string_view url, string& outHostAndPort, string& outTarget )
    {
        if ( url.substr( 0, PlainHTTPClientInternal::kScheme.size() ) != PlainHTTPClientInternal::kScheme )
            return false;
        for ( const char character : url )
        {
            const uint8 byte     = static_cast<uint8>( character );
            const bool  bVisible = PlainHTTPClientInternal::kFirstVisible <= byte && byte <= PlainHTTPClientInternal::kLastVisible;
            if ( bVisible == false || character == '#' )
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
        HTTPMessageParser parser;
        parser.reset( HTTPMessageKind::Response, maxBodyBytes, maxHeaderBytes );
        (void)parser.append( reinterpret_cast<const uint8*>( bytes.data() ), bytes.size() );
        return PlainHTTPClientInternal::takeResponse( parser, bStreamEnded, outResponse );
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
        const Deadline deadline = Deadline::after( SystemMonotonicClock::get(), _settings._requestTimeoutMs );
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

        HTTPMessageParser parser;
        parser.reset( HTTPMessageKind::Response, _settings._maxResponseBodyBytes, _settings._maxResponseHeaderBytes );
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
            (void)parser.append( buffer.data(), static_cast<size_t>( receivedSize ) );
            if ( Internal::takeResponse( parser, bStreamEnded, response ) != HTTPResponseParseStatus::Incomplete )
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
