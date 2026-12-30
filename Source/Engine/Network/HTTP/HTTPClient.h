/**
 * @file HTTPClient.h
 * @brief HTTP 클라이언트입니다. 요청을 보내고(`submitRequest`) 응답을 회수합니다(`pollResponses`). `https://` 연결의 프로토콜은 TLS 의 ALPN 이 고릅니다.
 *        서버가 `h2` 를 고르면 그 연결을 오래 열어 두고 요청을 스트림으로 겹치고(HTTP/2), 고르지 않으면 요청마다 연결 하나인 HTTP/1.1 입니다.
 * @details - 전송은 이 객체가 갖는다(처리기 = 이 객체). I/O 스레드가 없는 전송(루프백 테스트)은 `update` 가 `pollIO` 를 돈다. 콜백은 I/O 스레드라 상태는 잠금 하나로 지킨다.
 *          - `https://` 는 그 호스트에 `registerTLSContext` 한 컨텍스트가 있어야 한다(서버 이름 검사 · 신뢰 · 제시할 ALPN 이름은 컨텍스트가 정한다). 없으면 전송 실패로 끝난다.
 *          - 프로토콜 고르기: `h2` 는 ALPN 이 고른 때만 쓴다(RFC 9113 3.2, https://www.rfc-editor.org/rfc/rfc9113#section-3.2). 서버가 ALPN 을 모르거나
 *            `http/1.1` 을 고르면 HTTP/1.1 로 보낸다. `HTTPProtocolMode::RequireHTTP2` 요청은 그때 보내지 않고 전송 실패다("server did not negotiate h2").
 *            평문 주소(개발 빌드의 루프백)는 ALPN 이 없어 HTTP/1.1 뿐이다(h2c 는 없다).
 *          - 연결: 호스트 · 포트의 첫 요청이 연결 하나를 맺고, 프로토콜이 정해지기 전에 온 요청은 그 연결에서 함께 기다린다. HTTP/2 면 모두 그 연결의 스트림이 되고,
 *            HTTP/1.1 이면 첫 요청만 그 연결로 가고 나머지는 요청마다 새 연결을 맺는다. HTTP/1.1 로 알려진 호스트의 뒤 요청은 기다리지 않고 바로 제 연결을 맺는다.
 *            HTTP/2 연결이 닫히면 날아가던 요청은 전송 실패로 끝나고 다음 요청이 새 연결을 맺는다. GOAWAY 를 받은 연결은 새 요청을 받지 않고 남은 스트림이 끝나면 닫는다.
 *          - 시한은 요청한 때부터 센다(`_timeout`). 시각은 생성자에서 받은 단조 시계(`ClockReference`)로 읽어 벽시계 보정에 흔들리지 않는다. 넘으면 전송 실패다:
 *            HTTP/2 스트림은 RST_STREAM(CANCEL)으로 취소하고 연결은 두며, HTTP/1.1 은 연결을 끊는다. 응답 본문 상한을 넘어도 전송 실패다.
 *          - 프로토콜이 정해지기 전(연결 · 핸드셰이크)에 기다리던 요청이 모두 시한을 넘긴 연결은 닫는다. 말없이 멎은 상대의 연결을 남기면 그 호스트의 뒤 요청이 모두 같은 연결에서 시한을 넘긴다.
 *          - 호스트가 이름이면 해석 스레드(`HostNameResolver`, 처음 쓸 때 시작한다)에 맡기고, 해석되면 `update` 가 연결한다.
 *            DNS 왕복은 막는 호출이라 요청 경로(주인 스레드, 잠금)와 TaskSubsystem 워커에서 하지 않는다. libcurl 의 스레드 해석기에 해당한다.
 *            풀리지 않으면 전송 실패("could not resolve host"), 해석 중에도 시한은 흐른다. 숫자 주소는 해석 없이 바로 연결한다.
 *          - HTTP/2 의 프로토콜 상태(스트림 · 흐름 제어 · SETTINGS · GOAWAY)는 `HTTP2Connection` 이, HTTP/1.1 응답 읽기는 `HTTPMessageParser` 가 맡는다.
 *          언리얼 FHttpModule 과 libcurl multi 처럼 비동기 요청과 완료 회수 구조이고, 프로토콜을 ALPN 으로 고르는 것도 libcurl(`CURL_HTTP_VERSION_2TLS`)과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTP/HTTP2Connection.h"
#include "Engine/Network/HTTP/HTTPMessageParser.h"
#include "Engine/Network/HTTP/HostNameResolver.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Network/Transport/Stream/StreamPeer.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ITLSContext;

    /**
     * @class HTTPClient
     * @brief HTTP 클라이언트 하나입니다. `submitRequest`, `pollResponses`, `update`, `waitForProgress` 는 한 스레드(주인)에서 부른다.
     */
    REFLECT( DevReflect )
    class SW_API HTTPClient final : public IStreamHandler
    {
    public:
        REFLECT_BODY( DevReflect );

        static constexpr const utf8* kHTTP2ProtocolID = "h2";       ///< HTTP/2 의 ALPN 프로토콜 식별자(RFC 9113 3.1)
        static constexpr const utf8* kHTTP1ProtocolID = "http/1.1"; ///< HTTP/1.1 의 ALPN 프로토콜 식별자(RFC 7301 6)

        /** @param clock 시한을 재는 단조 시계입니다(운영 `ClockReference::realTime()`, 테스트 `ManualClock`). 빌린 시계는 이 객체보다 오래 살아야 합니다. */
        explicit HTTPClient( ClockReference clock );
        ~HTTPClient() override;

        HTTPClient( const HTTPClient& )            = delete;
        HTTPClient& operator=( const HTTPClient& ) = delete;

        /**
         * @brief 전송(넘겨받는다)을 띄웁니다.
         * @param http2Settings 서버가 `h2` 를 고른 연결마다 쓰는 상한입니다. `_maxControlRepliesPerSecond` 가 1 보다 작으면 띄우지 않고 false 입니다
         *                      (어느 `https://` 연결이든 HTTP/2 가 될 수 있어 상한 없이 서지 않는다). 응답 본문 상한은 @p settings 의 값을 씁니다.
         */
        [[nodiscard]] bool initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const HTTPClientDesc& settings, const HTTP2ConnectionDesc& http2Settings );
        /** @brief 날아가던 요청은 전송 실패로 끝나고 다음 `pollResponses` 가 회수한다. 등록한 TLS 컨텍스트도 놓는다(띄우기 전에 불러도). */
        void shutdown();

        /** @brief @p host 의 `https://` 요청에 쓸 TLS 컨텍스트를 등록합니다. 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        void registerTLSContext( string_view host, ITLSContext* pTLSContext );
        /** @brief @p host 에 TLS 컨텍스트를 등록했습니다(`registerTLSContext`). */
        [[nodiscard]] bool hasTLSContext( const string& host ) const;
        /** @brief 요청을 맡깁니다. 0 이 아닌 요청 id 입니다(응답의 `_requestID`). 응답은 반드시 한 번 온다(실패도). */
        uint64 submitRequest( const HTTPClientRequest& request );
        /** @brief 전송을 돌리고(I/O 스레드가 없을 때) 이름 해석 · 시한을 봅니다. */
        void update();
        /**
         * @brief 끝난 응답이 쌓이거나 이름 해석이 끝나거나 @p maxWait 가 지날 때까지 잠듭니다. 가장 가까운 요청 시한에서도 깬다. 깬 뒤에 `update` · `pollResponses` 를 부른다.
         * @details I/O 스레드가 없는 전송은 잠드는 대신 `pollIO` 로 소켓 사건을 기다린다. 응답을 기다리는 동안 고정 간격으로 자며 도는 루프를 두지 않으려는 입구다.
         */
        void waitForProgress( Duration maxWait );
        /** @brief 끝난 응답을 @p outListResponse 뒤에 붙입니다. 붙인 수입니다. */
        int32 pollResponses( vector<HTTPClientResponse>& outListResponse );

        // IStreamHandler: I/O 스레드
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void onStreamWritable( StreamConnectionHandle handle ) override;
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        ENUM()
        enum class SessionState : uint8
        {
            Resolving = 0, ///< 이름을 푸는 중
            Connecting,    ///< 연결을 맺는 중
            Handshaking,   ///< TLS 핸드셰이크 중
            HTTP1,         ///< HTTP/1.1 요청 하나를 싣는다(평문이거나 ALPN 이 `h2` 를 고르지 않았다)
            HTTP2,         ///< ALPN 이 `h2` 를 골라 HTTP/2 가 섰다
        };

        /**
         * @brief 프로토콜이 정해지기를 기다리는 요청입니다. 맡을 때 보낼 꼴로 써 두므로 `HTTPClientRequest` 사본(머리 · 본문의 평문)을 들지 않는다.
         * @details 어느 프로토콜이 될지 모르는 동안은 두 꼴을 모두 든다. 쓰지 않은 꼴은 요청이 연결에 넘어갈 때 함께 지워진다.
         */
        struct Pending
        {
            SecretBuffer        _http1Bytes{};   ///< HTTP/1.1 요청 줄 · 머리 · 본문. HTTP/2 만 받는 요청과 이미 HTTP/2 인 연결에 맡긴 요청은 비어 있다
            HTTP2EncodedRequest _http2Request{}; ///< HPACK 헤더 블록 · 본문. 평문 주소의 요청은 비어 있다
            uint64              _requestID{ 0 };
            HTTPProtocolMode    _protocolMode{ HTTPProtocolMode::Negotiated };
        };

    public:
        /** @brief 연결 하나입니다. 값 구조체뿐이라 공개하고, 테스트가 반사 개발 칸 `_mapSession` 의 원소 형식을 이름으로 쓴다. */
        struct Session
        {
            unique_ptr<StreamPeer>                       _link{};        ///< 연결을 맺은 뒤에 연다(`connectSessionLocked`). 연결 핸들은 링크만 든다
            ITLSContext*                                 _pTLSContext{}; ///< 링크를 열 때 쓸 TLS 맥락(평문이면 nullptr)
            unique_ptr<HTTP2Connection>                  _connection{};  ///< HTTP/2 가 서면 생긴다
            HTTPMessageParser                            _parser{};      ///< HTTP/1.1 응답을 읽는다
            vector<Pending>                              _listWaiting{}; ///< 프로토콜이 정해질 때까지 기다리는 요청
            unordered_map<uint64, MonotonicMilliseconds> _mapDeadline{}; ///< 끝나지 않은 요청(기다리는 것 + 날아가는 것)의 시한
            SecretBuffer                                 _plainBytes{};  ///< TLS 가 푼 받은 바이트(토큰 응답). 파서 · 연결에 먹인 뒤 지운다
            SecretBuffer                                 _outBytes{};    ///< 보낼 바이트(HTTP/1.1 요청 하나 또는 HTTP/2 프레임 — 토큰이 든다). 전송이 다 받으면 지운다(`flushOutLocked`)
            string                                       _key{};         ///< 호스트:포트
            uint64                                       _sessionID{ 0 };
            uint64                                       _http1RequestID{ 0 }; ///< 이 연결로 보낸 HTTP/1.1 요청. 끝났거나 없으면 0
            size_t                                       _outOffset{ 0 };      ///< `_outBytes` 가운데 전송에 넘긴 앞부분
            NetAddress                                   _address{};           ///< 연결할 주소. 해석이 끝나면 채운다
            SessionState                                 _state{ SessionState::Resolving };
            AsyncLoadState                               _resolveState{ AsyncLoadState::Pending };
            uint8                                        _bAccepting{ SW_TRUE };         ///< 새 요청을 받는가 — HTTP/1.1 연결 · 실패 · GOAWAY 뒤에는 꺼진다
            uint8                                        _bAwaitingWritable{ SW_FALSE }; ///< 보낼 줄이 높은 물금을 넘어 `onStreamWritable` 을 기다린다

            /** @brief 연결 핸들입니다. 아직 연결하지 않았으면(이름 해석 중) 무효 핸들입니다. */
            StreamConnectionHandle getHandle() const { return _link != nullptr ? _link->getHandle() : StreamConnectionHandle{}; }
        };

    private:
        /** @brief 잠금 안에서 부릅니다. 연결 칸을 만들어 표에 넣습니다(아직 연결하지 않는다). */
        Session& addSessionLocked( ITLSContext* pTLSContext, string_view key ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 호스트의 연결을 만들고(숫자 주소면 바로 연결, 이름이면 해석을 맡긴다) 돌려줍니다. 연결하지 못하면 nullptr. */
        Session* createSessionLocked( const HTTPAddress& url, ITLSContext* pTLSContext, string_view key ) SW_REQUIRES_LOCK( _mutex );
        bool     connectSessionLocked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. @p key 의 새 요청을 받는 연결입니다. 없거나 더 받지 않으면 nullptr. */
        Session* findAcceptingSessionLocked( const string& key ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 해석이 끝났거나 시한이 지난 연결을 이어 가거나 정리합니다. */
        void advanceResolvingLocked() SW_REQUIRES_LOCK( _mutex );
        /** @brief 해석 스레드입니다. 푼 주소를 연결에 적습니다(`update` 가 연결한다). */
        void onHostResolved( uint64 sessionID, const NetAddress& address, bool bResolved );
        /**
         * @brief 잠금 안에서 부릅니다. 핸드셰이크가 끝난(평문이면 열린) 연결에서 ALPN 결과로 프로토콜을 정하고 기다리던 요청을 보냅니다.
         * @return false 면 이 연결로 보낼 것이 없거나 보내지 못했다(부르는 쪽이 닫는다).
         */
        [[nodiscard]] bool establishLocked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. HTTP/1.1 로 정해진 연결에 기다리던 첫 요청을 싣고, 나머지는 요청마다 새 연결로 옮깁니다. HTTP/2 만 받는 요청은 실패로 끝냅니다. */
        [[nodiscard]] bool establishHTTP1Locked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 받은 평문을 HTTP/1.1 응답으로 읽고, 응답이 끝나면 연결을 닫습니다. */
        void receiveHTTP1Locked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 이 연결의 HTTP/1.1 요청을 끝내고 응답을 쌓습니다(@p pFailure 가 nullptr 이면 파서가 읽은 응답). 연결은 부르는 쪽이 닫는다. */
        void finishHTTP1Locked( Session& session, const utf8* pFailure ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 시한이 지난 요청을 실패로 끝냅니다. false 면 연결을 닫아야 한다(HTTP/1.1 요청이 시한을 넘겼거나 취소 쓰기가 실패했다). */
        [[nodiscard]] bool expireRequestsLocked( Session& session, MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 쓸 일이 끝난 연결(프로토콜이 정해지지 못한 채 요청이 모두 끝났거나, 더 받지 않는 HTTP/2 연결에 남은 스트림이 없다)이면 true 입니다. */
        [[nodiscard]] static bool isSpent( const Session& session );
        /** @brief 잠금 안에서 부릅니다. 쌓인 HTTP/2 프레임을 쓰고 끝난 응답을 회수합니다. false 면 쓰기가 실패했다. */
        [[nodiscard]] bool pollLocked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 잠금 안에서 부릅니다. `_outBytes` 를 보낼 줄이 높은 물금을 넘을 때까지 싣고, 남은 것은 `onStreamWritable` 이 잇습니다. false 면 쓰기가 실패했다.
         * @details 한 번에 다 넘기면 보낼 줄 상한(기본 4 MiB)보다 큰 요청(크래시 덤프 묶음)은 늘 거절된다.
         */
        [[nodiscard]] bool flushOutLocked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        static void        clearOut( Session& session );
        /** @brief 잠금 안에서 부릅니다. 기다리던 요청을 HTTP/2 연결에 맡기고 `pollLocked` 합니다. */
        [[nodiscard]] bool sendWaitingLocked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        void               collectLocked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 연결의 모든 요청을 실패로 끝내고 더는 새 요청을 받지 않게 합니다(전송을 닫는 일은 부르는 쪽이 한다). */
        void failSessionLocked( Session& session, const utf8* pFailure ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 응답을 다 받은 연결을 닫습니다. TLS 면 close_notify 를 먼저 싣습니다. */
        void closeFinishedLocked( Session& session ) SW_REQUIRES_LOCK( _mutex );
        void removeSessionLocked( uint64 sessionID ) SW_REQUIRES_LOCK( _mutex );
        void failImmediately( uint64 requestID, const utf8* pFailure ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 끝난 응답을 쌓고 기다리는 주인(`waitForProgress`)을 깨웁니다. */
        void     addDoneLocked( HTTPClientResponse&& response ) SW_REQUIRES_LOCK( _mutex );
        Session* findByHandleLocked( StreamConnectionHandle handle ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 끝나지 않은 요청 수(기다리는 것 + 날아가는 것)입니다. 동시 상한(`_maxConcurrentRequests`)이 쓰고, 테스트는 개발 메서드로 부른다. */
        FUNCTION( TestCallable )
        int32 countPendingLocked() const SW_REQUIRES_LOCK( _mutex );

    private:
        const ClockReference _clock;
        PROPERTY( NoSave ) ///< 테스트가 잠금을 쥐고 연결 수 · 끝나지 않은 요청 수를 읽는다(개발 구성 칸)
        mutable mutex _mutex;
        PROPERTY( NoSave )
        unordered_map<uint64, unique_ptr<Session>> _mapSession   SW_GUARDED_BY( _mutex ); ///< 연결 id → 연결
        unordered_map<string, uint64> _mapKeyToSession           SW_GUARDED_BY( _mutex ); ///< 새 요청을 받는 연결(호스트:포트). 프로토콜이 정해지기 전이거나 HTTP/2 인 것만 든다
        unordered_map<uint64, uint64> _mapHandleToSession        SW_GUARDED_BY( _mutex ); ///< 스트림 연결(packed) → 연결 id
        unordered_map<string, ITLSContext*> _mapHostToTLSContext SW_GUARDED_BY( _mutex );
        unordered_set<string> _uniqueHTTP1Keys                   SW_GUARDED_BY( _mutex ); ///< ALPN 이 `h2` 를 고르지 않은 호스트:포트. 뒤 요청은 기다리지 않고 요청마다 연결을 맺는다
        EventBuffer<HTTPClientResponse> _doneBuffer              SW_GUARDED_BY( _mutex ); ///< 끝난 응답. `pollResponses` 가 넘긴 수를 그대로 돌려준다
        EventCount                                               _progressBroadcast;      ///< 응답이 쌓이거나 해석이 끝나면 `waitForProgress` 를 깨운다
        OnceInit<unique_ptr<IStreamTransport>>                   _transport;
        OnceInit<HTTPClientDesc>                                 _settings;
        OnceInit<HTTP2ConnectionDesc>                            _http2Settings; ///< HTTP/2 연결마다 복사해 넘긴다(본문 상한은 `_settings` 값으로 덮는다)
        HostNameResolver                                         _resolver;      ///< 이름 해석 스레드(연결 id 를 번호로 받는다). 처음 이름을 받을 때 띄운다
        IDAllocator<uint64> _requestIDAllocator                  SW_GUARDED_BY( _mutex );
        IDAllocator<uint64> _sessionIDAllocator                  SW_GUARDED_BY( _mutex );
        int32                                                    _ioThreadCount;
        atomic<bool>                                             _bInitialized; ///< 시작했는가 — 소유 스레드가 쓰고 update 가 읽는다(원자값)
    };
} // namespace sw
