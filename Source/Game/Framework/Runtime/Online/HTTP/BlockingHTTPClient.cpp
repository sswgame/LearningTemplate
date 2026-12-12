#include "pch.h"

#include "Game/Framework/Runtime/Online/HTTP/BlockingHTTPClient.h"

#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

namespace sw
{
    namespace
    {
        struct BlockingHTTPClientInternal
        {
            static constexpr Duration kMaxProgressWait = Duration::fromSeconds( 1 ); ///< 사건(응답 · 해석 끝 · 요청 시한)이 없을 때 한 번 잠드는 상한 — 깨우는 것은 사건이다
        };
    } // namespace
} // namespace sw

namespace sw
{
    BlockingHTTPClient::BlockingHTTPClient()
        : _sendMutex{}
        , _clock{}
        , _client{ _clock, HTTPProtocolMode::Negotiated }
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
        return _client.initialize( HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ); // 올리기 끝점이 `h2` 를 고를 때의 상한. 게임 클라이언트 프로세스라 온라인 서버 설정이 없다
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
        if ( StringUtil::equals( string_view( request._method ), "POST", TextCase::IgnoreCase ) )
            outRequest._method = HTTPMethod::Post;
        else if ( StringUtil::equals( string_view( request._method ), "GET", TextCase::IgnoreCase ) )
            outRequest._method = HTTPMethod::Get;
        else
            return false;
        outRequest._url = request._url; // 엔진 요청도 같은 형식이다 — 규칙 밖 주소는 담기지 않았다
        outRequest._bodyBytes.assign( request._body.data(), request._body.size() );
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
            // 응답은 반드시 한 번 온다 — 시한이 지나면 `update` 가 전송 실패로 끝낸다. 응답이 쌓이거나 시한이 오면 깬다.
            client.waitForProgress( Internal::kMaxProgressWait );
        }
    }
} // namespace sw
