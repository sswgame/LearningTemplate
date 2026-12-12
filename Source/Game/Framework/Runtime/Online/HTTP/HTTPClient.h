/**
 * @file HTTPClient.h
 * @brief 최소 HTTP/1.1 클라이언트입니다. 요청을 보내고(`submitRequest`) 응답을 회수합니다(`pollResponses`). 요청마다 연결 하나이고, TLS 는 호스트마다 등록한 컨텍스트로 합니다.
 * @details - 전송은 이 객체가 갖는다(처리기 = 이 객체). I/O 스레드가 없는 전송(루프백 테스트)은 `tick` 이 `pollIO` 를 돈다. 콜백은 I/O 스레드라 상태는 잠금 하나로 지킨다.
 *          - `https://` 는 그 호스트에 `registerTLSContext` 한 컨텍스트가 있어야 한다(서버 이름 검사와 신뢰는 컨텍스트가 정한다). 없으면 전송 실패로 끝난다.
 *          - 시한은 요청한 때부터 센다(`_timeout`). 시각은 생성자에서 받은 단조 시계(`IClock`)로 읽어 벽시계 보정에 흔들리지 않는다. 넘으면 연결을 끊고 전송 실패다. 응답 본문 상한을 넘어도 전송 실패다.
 *          - 호스트가 이름이면 해석 스레드(`HostNameResolver`, 처음 쓸 때 시작한다)에 맡기고, 해석되면 `update` 가 연결한다.
 *            DNS 왕복은 막는 호출이라 요청 경로(주인 스레드, 잠금)와 TaskSubsystem 워커에서 하지 않는다. libcurl 의 스레드 해석기에 해당한다.
 *            풀리지 않으면 전송 실패("could not resolve host"), 해석 중에도 시한은 흐른다. 숫자 주소는 해석 없이 바로 연결한다.
 *          언리얼 FHttpModule 과 libcurl multi 처럼 비동기 요청과 완료 회수 구조다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/HTTP/HostNameResolver.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/StreamPeer.h"

namespace sw
{
    class ITLSContext;
} // namespace sw

namespace sw
{
    /**
     * @class HTTPClient
     * @brief HTTP 클라이언트 하나입니다. `submitRequest`, `pollResponses`, `tick` 은 한 스레드(주인)에서 부른다.
     */
    class SW_GAME_API HTTPClient final : public IStreamHandler
    {
    public:
        /** @brief TLS 컨텍스트가 협상할 ALPN 이름입니다. 비어 있어 ALPN 을 보내지 않는다(`OwnedClient` 가 HTTP/2 와 같은 자리에서 읽는다). */
        static constexpr const utf8* kALPNProtocol = "";

        /** @param clock 시한을 재는 단조 시계입니다(운영 `SystemMonotonicClock`, 테스트 `ManualClock`). 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        explicit HTTPClient( const IClock& clock );
        ~HTTPClient() override;

        HTTPClient( const HTTPClient& )            = delete;
        HTTPClient& operator=( const HTTPClient& ) = delete;

        /** @brief 전송(넘겨받는다)을 띄웁니다. */
        [[nodiscard]] bool initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const HTTPClientDesc& settings );
        /** @brief 날아가던 요청은 전송 실패로 끝나고 다음 `pollResponses` 가 회수한다. */
        void shutdown();

        /** @brief @p host 의 `https://` 요청에 쓸 TLS 컨텍스트를 등록합니다. 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        void registerTLSContext( string_view host, ITLSContext* pTLSContext );
        /** @brief 요청을 맡깁니다. 0 이 아닌 요청 id 입니다(응답의 `_requestID`). 응답은 반드시 한 번 온다(실패도). */
        uint64 submitRequest( const HTTPClientRequest& request );
        /** @brief 전송을 돌리고(I/O 스레드가 없을 때) 시한을 봅니다. */
        void update();
        /**
         * @brief 끝난 응답이 쌓이거나 이름 해석이 끝나거나 @p maxWait 가 지날 때까지 잠듭니다. 가장 가까운 요청 시한에서도 깬다. 깬 뒤에 `update` · `pollResponses` 를 부른다.
         * @details I/O 스레드가 없는 전송은 잠드는 대신 `pollIO` 로 소켓 사건을 기다린다. 응답을 기다리는 동안 고정 간격으로 자며 도는 루프를 두지 않으려는 입구다.
         */
        void waitForProgress( Duration maxWait );
        /** @brief 끝난 응답을 @p outListResponse 뒤에 붙입니다. 붙인 수입니다. */
        int32 pollResponses( vector<HTTPClientResponse>& outListResponse );
        int32 getPendingCount() const;

        // IStreamHandler: I/O 스레드
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        struct Call
        {
            unique_ptr<StreamPeer> _link{};        ///< 연결을 맺은 뒤에 연다(`connectLocked`). 그 전에는 비어 있다
            ITLSContext*           _pTLSContext{}; ///< 링크를 열 때 쓸 TLS 맥락(평문이면 nullptr)
            HTTPMessageParser      _parser{};
            SecretBuffer           _requestBytes{}; ///< 키 · 토큰을 실은 머리와 본문이다. 보낸 뒤 지우고, 보내지 못하고 끝나도 사라질 때 지운다
            SecretBuffer           _plainBytes{};   ///< TLS 가 푼 응답 조각(토큰 응답). 파서에 넘긴 뒤 지운다
            NetAddress             _address{};      ///< 연결할 주소. 해석이 끝나면 채운다
            uint64                 _requestID{ 0 };
            MonotonicMilliseconds  _deadline{ 0 };
            AsyncLoadState         _resolveState{ AsyncLoadState::Pending };
            uint8                  _bOpened{ SW_FALSE };
        };

        /** @brief 잠금 안에서 부릅니다. 요청을 끝내고 응답을 쌓습니다(연결은 부르는 쪽이 닫는다). */
        void finishLocked( Call& call, const utf8* pFailure ) SW_REQUIRES_LOCK( _mutex );
        void failImmediately( uint64 requestID, const utf8* pFailure ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. @p call 의 주소로 연결하고 연결 테이블에 넣습니다. 연결하지 못하면 응답을 쌓습니다. */
        void connectLocked( unique_ptr<Call> call ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 해석이 끝났거나 시한이 지난 요청을 연결하거나 끝냅니다(`update`). */
        void advanceResolvingLocked( MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠금 안에서 부릅니다. 끝나지 않은 요청 수(이름 해석 중 + 연결된 것)입니다. 동시 상한(`_maxConcurrentRequests`)과 `getPendingCount` 가 함께 씁니다. */
        int32 countPendingLocked() const SW_REQUIRES_LOCK( _mutex );
        /** @brief 해석 스레드입니다. 푼 주소를 요청에 적습니다(`update` 가 연결한다). */
        void onHostResolved( uint64 requestID, const NetAddress& address, bool bResolved );

    private:
        const IClock&                                            _clock;
        mutable mutex                                            _mutex;
        unordered_map<uint64, unique_ptr<Call>> _mapCall         SW_GUARDED_BY( _mutex ); ///< 연결(packed) → 요청
        unordered_map<string, ITLSContext*> _mapHostToTLSContext SW_GUARDED_BY( _mutex );
        vector<unique_ptr<Call>> _listResolvingCall              SW_GUARDED_BY( _mutex ); ///< 이름 해석을 기다리는 요청
        vector<HTTPClientResponse> _listDone                     SW_GUARDED_BY( _mutex );
        FutexBroadcast                                           _progressBroadcast; ///< 응답이 쌓이거나 해석이 끝나면 `waitForProgress` 를 깨운다
        OnceInit<unique_ptr<IStreamTransport>>                   _transport;
        OnceInit<HTTPClientDesc>                                 _settings;
        HostNameResolver                                         _resolver; ///< 이름 해석 스레드(요청 id 를 번호로 받는다). 처음 이름을 받을 때 띄운다
        IDAllocator<uint64> _requestIDAllocator                  SW_GUARDED_BY( _mutex );
        int32                                                    _ioThreadCount;
        atomic<bool>                                             _bInitialized; ///< 시작했는가 — 소유 스레드가 쓰고 update 가 읽는다(원자값)
    };
} // namespace sw
