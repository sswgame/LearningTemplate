/**
 * @file HTTPServer.h
 * @brief 최소 HTTP/1.1 서버입니다. 연결마다 요청 하나를 받아 처리기에 넘기고 답한 뒤 닫습니다.
 *        PC 외부 로그인의 루프백 리다이렉트 받기(127.0.0.1), 테스트의 가짜 제공자, 전용 서버의 운영 엔드포인트(`OpsHTTPEndpoint`)가 씁니다.
 * @details 게임 서비스 통신은 이것을 쓰지 않는다(`Online/Service`). 요청 문법 · 상한은 `HTTPMessageParser` 하나가 보고, 실패는 그 상태 코드(400 · 405 · 413 · 431)로 답한 뒤 닫는다.
 *          처리기를 부르는 스레드는 `HTTPServerDispatch` 로 고른다. 언리얼 `HTTPServer` 모듈(`FHttpServerModule` · `FHttpListener`)도 OAuth 리다이렉트와
 *          원격 제어를 한 서버 모듈로 받고 처리기는 `Tick` 에서 부른다. 운영 탐침만 I/O 스레드에서 답하는 것이 다르다(아래 열거).
 *          연결이 놀면 전송의 `_idleTimeoutSeconds` 가 닫고, 동시 연결은 전송의 `_maxConnections` 가 막는다. 바이트를 조금씩 흘려 idle 시한을 피하는 요청(slowloris)은
 *          요청 마감(`_requestTimeoutMs`, 연결을 받은 때부터 몸 끝까지)을 넘으면 408 로 답하고 닫는다. 언리얼 `FHttpConnection` 이 `ConnectionTimeout` 을 넘은 연결을 Tick 에서 닫고,
 *          nginx 가 `client_header_timeout` · `client_body_timeout` 을 넘으면 408 로 끊는 자리다. 마감은 받을 때와 `update` 에서 주입한 시계로 잰다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/StreamPeer.h"

namespace sw
{
    class ITLSContext;

    /**
     * @brief 요청 하나에 답을 채우는 함수입니다(`HTTPServerDispatch` 가 정한 스레드). 주인은 서버를 내릴 때까지 살아 있어야 한다.
     */
    using HTTPRequestFunction = Delegate<void( const HTTPServerRequest& request, HTTPServerResponse& outResponse )>;

    /** @brief 처리기를 부르는 자리입니다. */
    enum class HTTPServerDispatch : uint8
    {
        OnUpdate = 0, ///< 받은 요청을 모아 `update` 를 부른 스레드에서 부른다(루프백 리다이렉트 · 가짜 제공자 — 게임 스레드 상태를 바꾼다)
        OnReceive     ///< 받은 I/O 스레드에서 바로 부른다(운영 탐침 — 서비스 스레드가 멈춰도 답해야 하고, 처리기는 원자 값 · 자기 잠금만 읽는다)
    };

    /** @brief HTTP 서버 설정입니다. */
    struct HTTPServerDesc
    {
        NetAddress         _listenAddress{ NetAddress::makeLoopback( 0 ) }; ///< 포트 0 = 아무 포트(`getListenPort`)
        ITLSContext*       _pTLSContext{ nullptr };                         ///< 있으면 HTTPS(빌려 쓴다)
        int32              _maxRequestHeadBytes{ 8 * 1024 };                ///< 요청 줄 + 머리 상한(넘으면 431)
        int32              _maxRequestBodyBytes{ 64 * 1024 };               ///< 몸 상한(넘으면 413). 0 이면 몸을 받지 않는다
        Duration           _requestTimeoutMs{};                             ///< 필수. 연결을 받은 때부터 몸 끝까지의 상한(넘으면 408). 0 이하면 `initialize` 가 거절한다
        HTTPServerDispatch _dispatch{ HTTPServerDispatch::OnUpdate };
    };
} // namespace sw

namespace sw
{
    /**
     * @class HTTPServer
     * @brief HTTP 서버 하나입니다.
     */
    class SW_API HTTPServer final : public IStreamHandler
    {
    public:
        /** @param clock 요청 마감을 재는 시계입니다(엔진 시계 · 테스트의 `ManualClock`). 빌려 쓰므로 서버보다 오래 살아야 한다. */
        explicit HTTPServer( const IClock& clock );
        ~HTTPServer() override;

        HTTPServer( const HTTPServer& )            = delete;
        HTTPServer& operator=( const HTTPServer& ) = delete;

        /** @brief 전송(넘겨받는다)을 띄우고 듣습니다. 요청마다 @p onRequest 를 부른다. */
        [[nodiscard]] bool initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const HTTPServerDesc& settings,
                                       const HTTPRequestFunction& onRequest );
        void               shutdown();
        /** @brief 전송을 돌리고(I/O 스레드가 없을 때) 마감이 지난 요청에는 408 로, 모인 요청에는 처리기로 답합니다. `OnReceive` 서버도 마감을 보려면 주기적으로 부른다. */
        void update();

        uint16            getListenPort() const;
        const DevCounter& getHandledCount() const { return _handledCount; }

        // IStreamHandler: I/O 스레드
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        struct Peer
        {
            unique_ptr<StreamPeer> _link{}; ///< 연결을 받은 자리에서 연다(`onStreamOpened`)
            HTTPMessageParser      _parser{};
            SecretBuffer           _plainBytes{};  ///< TLS 가 푼 요청 조각(폼 · 리다이렉트 코드). 파서에 넘긴 뒤 지운다
            MonotonicNanoseconds   _deadline{ 0 }; ///< 이 시각(`_pClock`)까지 요청을 다 받지 못하면 408
            uint8                  _bComplete{ SW_FALSE };
        };

        struct ReadyRequest
        {
            HTTPServerRequest      _request{};
            StreamConnectionHandle _handle{};
            int32                  _failureStatus{ 0 }; ///< 0 이 아니면 처리기를 부르지 않고 이 코드로 답한다
        };

        /** @brief 요청 하나에 답을 쓰고 연결을 닫습니다. 잠금 밖에서 부른다(처리기가 오래 걸려도 I/O 를 막지 않게). */
        void answer( ReadyRequest& ready );
        /** @brief 마감이 지난 미완 요청을 끝난 것으로 표시하고 408 답을 @p outListExpired 에 담습니다(잠금 안). */
        void collectExpiredLocked( vector<ReadyRequest>& outListExpired ) SW_REQUIRES_LOCK( _mutex );

    private:
        const IClock*                                    _pClock; ///< 요청 마감을 잰다(빌려 쓴다)
        mutable mutex                                    _mutex;
        unordered_map<uint64, unique_ptr<Peer>> _mapPeer SW_GUARDED_BY( _mutex );
        vector<ReadyRequest> _listReady                  SW_GUARDED_BY( _mutex );
        OnceInit<unique_ptr<IStreamTransport>>           _transport;
        OnceInit<HTTPServerDesc>                         _settings;
        OnceInit<HTTPRequestFunction>                    _onRequest;
        int32                                            _ioThreadCount;
        DevCounter                                       _handledCount;
        atomic<bool>                                     _bInitialized; ///< 시작했는가 — 소유 스레드가 쓰고 update 가 읽는다(원자값)
    };
} // namespace sw
