#include "pch.h"

#include "GameFramework/Runtime/Online/HTTP/BlockingHTTPClient.h"

#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    namespace
    {
        struct BlockingHTTPClientInternal
        {
            static constexpr int64 kPollIntervalNanoseconds = constant::time::kNanosecondsPerMillisecond; ///< 응답을 기다리는 동안 한 번 도는 간격
        };
    } // namespace
} // namespace sw

namespace sw
{
    BlockingHTTPClient::BlockingHTTPClient()
        : _sendMutex{}
        , _clock{}
        , _client{ _clock }
    {
    }

    BlockingHTTPClient::~BlockingHTTPClient()
    {
        shutdown();
    }

    bool BlockingHTTPClient::initialize()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _sendMutex };
        return _client.initialize();
    }

    void BlockingHTTPClient::shutdown()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _sendMutex };
        _client.shutdown();
    }

    expected<void> BlockingHTTPClient::registerHostTLS( const SecureURL& url, string_view trustFile, string_view trustOption )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _sendMutex };
        return _client.registerHostTLS( url, trustFile, trustOption );
    }

    bool BlockingHTTPClient::makeClientRequest( const HTTPRequest& request, HTTPClientRequest& outRequest )
    {
        if ( StringUtil::equals( string_view( request._method ), "POST", true ) )
            outRequest._method = HTTPMethod::Post;
        else if ( StringUtil::equals( string_view( request._method ), "GET", true ) )
            outRequest._method = HTTPMethod::Get;
        else
            return false;
        outRequest._url = request._url; // 엔진 요청도 같은 형식이다 — 규칙 밖 주소는 담기지 않았다
        outRequest._bodyBytes.assign( reinterpret_cast<const uint8*>( request._body.data() ), reinterpret_cast<const uint8*>( request._body.data() ) + request._body.size() );
        outRequest._listHeader.clear();
        outRequest._listHeader.reserve( request._listHeader.size() );
        for ( const pair<string, string>& header : request._listHeader )
        {
            outRequest._listHeader.push_back( HTTPHeader{ header.first, header.second } );
        }
        return true;
    }

    HTTPResponse BlockingHTTPClient::send( const HTTPRequest& request )
    {
        using Internal = BlockingHTTPClientInternal;
        HTTPResponse      response;
        HTTPClientRequest clientRequest;
        if ( makeClientRequest( request, clientRequest ) == false )
        {
            StringBuilder<constant::buffer::kMax128> error;
            error.appendFormat( "unsupported HTTP method: %#", request._method );
            response._error = string( error.view() );
            return response;
        }
        const ScopedDeferredLog    deferredLog;
        ScopedLock<mutex>          lock{ _sendMutex };
        HTTPClient&                client    = _client.get();
        const uint64               requestID = client.submitRequest( clientRequest );
        vector<HTTPClientResponse> listResponse;
        for ( ;; )
        {
            client.update();
            listResponse.clear();
            (void)client.pollResponses( listResponse ); // 이 객체만 요청을 맡기므로 다른 요청의 응답은 없다
            for ( const HTTPClientResponse& clientResponse : listResponse )
            {
                if ( clientResponse._requestID != requestID )
                    continue;
                response._status = clientResponse.getStatusCode();
                if ( clientResponse.getKind() == HTTPResponseKind::TransportFailed )
                    response._error = clientResponse.getFailureText();
                else if ( clientResponse.isSuccess() == false )
                    response._error = string( clientResponse.getBodyText() );
                else
                    response._body.assign( clientResponse._bodyBytes.data(), clientResponse._bodyBytes.data() + clientResponse._bodyBytes.size() ); // 엔진 창구는 내려받기(Fileserve)만 본문을 쓴다 — 비밀 응답을 받는 쪽은 이 길을 지나지 않는다
                return response;
            }
            // 응답은 반드시 한 번 온다 — 시한이 지나면 `update` 가 전송 실패로 끝낸다
            MonotonicClock::sleepUntilNanoseconds( MonotonicClock::nowNanoseconds() + Internal::kPollIntervalNanoseconds );
        }
    }
} // namespace sw
