#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Time/IClock.h"

#include "Game/Framework/Runtime/Online/HTTP/TelemetryUploadSubsystem.h"

namespace sw
{
    namespace
    {
        struct BlockingHTTPClientInternal
        {
            static constexpr Duration kMaxProgressWait = Duration::fromSeconds( 1 ); ///< 사건(응답 · 해석 끝 · 요청 시한)이 없을 때 한 번 잠드는 상한 — 깨우는 것은 사건이다
        };
    } // namespace

    TelemetryUploadSubsystem::BlockingHTTPClient::BlockingHTTPClient()
        : _sendMutex{}
        , _clock{}
        , _client{ _clock, HTTPProtocolMode::Negotiated }
    {
    }

    TelemetryUploadSubsystem::BlockingHTTPClient::~BlockingHTTPClient()
    {
        shutdown();
    }

    bool TelemetryUploadSubsystem::BlockingHTTPClient::initialize()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _sendMutex };
        return _client.initialize( HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ); // 올리기 끝점이 `h2` 를 고를 때의 상한. 게임 클라이언트 프로세스라 온라인 서버 설정이 없다
    }

    void TelemetryUploadSubsystem::BlockingHTTPClient::shutdown()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _sendMutex };
        _client.shutdown();
    }

    expected<void> TelemetryUploadSubsystem::BlockingHTTPClient::registerHostTLS( const SecureURL& url, string_view trustFile, string_view trustOption )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _sendMutex };
        return _client.registerHostTLS( url, trustFile, trustOption );
    }

    HTTPClientResponse TelemetryUploadSubsystem::BlockingHTTPClient::send( const HTTPClientRequest& request )
    {
        using Internal = BlockingHTTPClientInternal;
        const ScopedDeferredLog    deferredLog;
        ScopedLock<mutex>          lock{ _sendMutex };
        HTTPClient&                client    = _client.get();
        const uint64               requestID = client.submitRequest( request );
        vector<HTTPClientResponse> listResponse;
        for ( ;; )
        {
            client.update();
            listResponse.clear();
            (void)client.pollResponses( listResponse ); // 이 객체만 요청을 맡기므로 다른 요청의 응답은 없다
            HTTPClientResponse* const pResponse = VectorUtil::findBy<&HTTPClientResponse::_requestID>( listResponse, requestID );
            if ( pResponse != nullptr )
                return std::move( *pResponse );
            // 응답은 반드시 한 번 온다 — 시한이 지나면 `update` 가 전송 실패로 끝낸다. 응답이 쌓이거나 시한이 오면 깬다.
            client.waitForProgress( Internal::kMaxProgressWait );
        }
    }
} // namespace sw
