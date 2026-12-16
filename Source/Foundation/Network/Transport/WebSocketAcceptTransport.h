/**
 * @file WebSocketAcceptTransport.h
 * @brief 다른 스트림 전송을 감싸, 받은 연결 중 WebSocket 업그레이드로 시작하는 것을 바이트 관으로 풀어 주는 장식자입니다 — 브라우저 클라이언트가 같은 리슨에 붙는다.
 * @details 받은 연결의 첫 바이트로 가른다: `GET ` 이면 WebSocket(업그레이드 응답 → 이진 프레임의 몸만 위로), 아니면 원시 스트림(그대로 통과).
 *          원시 스트림의 첫 바이트는 TLS 레코드(0x16) 또는 `StreamFrame` 길이(LE u32 — `GET ` 은 약 542 MB 라 프레임 상한을 넘는다)라 겹치지 않는다.
 *          그래서 포트 · 서버 목록 · 설정을 따로 두지 않는다(유니티 Mirror 의 다중 전송처럼 포트를 나누지 않는 길).
 *          전제: 이 리슨의 프로토콜은 클라이언트가 먼저 말한다(TLS ClientHello · 요청). 첫 바이트가 오기 전에 위 층이 보낸 것은 갈래가 정해질 때까지 쌓아 둔다.
 *          위 층은 수락 때 `onStreamOpened` 를 받는다(원시 스트림과 같다). 내가 건 연결(`connect`)은 감싸지 않는다.
 *          Origin 은 보지 않는다 — 이 프로토콜은 쿠키 같은 주변 자격이 없고 로그인 토큰을 스트림 안에서 주고받아, 다른 출처 페이지가 사용자 자격을 빌릴 길이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/unordered_map.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"
#include "Core/Time/TokenBucket.h"

#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/WebSocketProtocol.h"

namespace sw
{
    class SW_API WebSocketAcceptTransport final : public StreamTransportDecorator
    {
    public:
        /** @param pInner 감쌀 전송(소유권을 받는다 — 보통 `StreamTransportFactory::createPlatformTransport()`). */
        explicit WebSocketAcceptTransport( unique_ptr<IStreamTransport> pInner );
        ~WebSocketAcceptTransport() override;

        // 덮어쓰지 않은 함수(shutdown · listen · connect · pollIO · getRemoteAddress · getStats …)는 기반이 안쪽 전송에 그대로 넘긴다.
        [[nodiscard]] bool initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings ) override;
        StreamSendResult   send( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void               close( StreamConnectionHandle handle, StreamCloseMode mode ) override;

    private:
        /** @brief 받은 연결의 갈래입니다. 받기 길(한 연결에 한 스레드씩)만 바꾸고, 바꿀 때는 그 연결의 보내기 잠금을 쥔다. */
        enum class ConnectionMode : uint8
        {
            Sniff,     ///< 첫 바이트를 기다린다
            Handshake, ///< `GET ` 을 봤다 — 머리 끝(빈 줄)을 기다린다
            WebSocket, ///< 업그레이드했다 — 받기는 프레임을 풀고 보내기는 이진 프레임으로 싼다
            Raw,       ///< 원시 스트림 — 그대로 통과
            Rejected   ///< 업그레이드를 거절했거나 Close 를 받아 닫는 중이다 — 받은 바이트는 버리고(더 오면 끊는다) 보내기는 Closed
        };

        /// 받은 Ping 의 빈도 상한 — 몰아서 4 번, 그 뒤로 250 ms 에 하나(초당 4 번, `StreamEndpointDesc::_maxPingsPerSecond` 의 기본과 같다). 넘으면 끊는다.
        /// 브라우저는 스스로 Ping 을 보내지 않아 정상 연결은 닿지 않는다. 막는 것은 Pong 반사로 대역 · CPU 를 부풀리는 일이다.
        static constexpr int32    kPingBurst          = 4;
        static constexpr Duration kPingRefillInterval = Duration::fromMilliseconds( 250 );

        struct Connection
        {
            mutex                  _sendMutex{};                   ///< 갈래 바꿈 · 보내기 · 쌓인 것 흘리기의 순서를 지킨다(안쪽 `send` 를 쥔 채 부른다 — 안쪽 콜백은 이 잠금을 잡지 않는다)
            atomic<ConnectionMode> _mode{ ConnectionMode::Sniff }; ///< 바꿀 때는 `_sendMutex` 를 쥔다(보내기와 순서를 맞춘다). 받기 길이 잠금 없이 읽어도 레이스가 아니게 원자 값이다
            // 바이트 버퍼는 모두 `SecretBuffer` 다. 위 층의 `StreamFrame`(로그인 비밀번호 · 세션 토큰)이 지나가므로 늘고 덜고 놓을 때 옛 바이트를 지운다.
            SecretBuffer                      _pendingSend{}; ///< 갈래가 정해지기 전에 위 층이 보낸 바이트
            SecretBuffer                      _sendFrame{};   ///< 보낼 프레임(머리 + 몸)을 짜는 재사용 버퍼 — `_sendMutex` 를 쥔 채만 쓰고, 보낸 뒤 지운다
            SecretBuffer                      _handshake{};   ///< 받기 길 전용 — 갈래를 정할 때까지 받은 바이트(원시 스트림이면 첫 프레임이 든다)
            WebSocketFrameDecoder             _decoder{};     ///< 받기 길 전용(몸 상한 = 받기 적체 기본 상한)
            TokenBucket<MonotonicNanoseconds> _pingBucket{};  ///< 받기 길 전용 — 받은 Ping 의 몫(`kPingBurst` · `kPingRefillInterval`, 수락할 때 채운다)
        };

        /** @brief 안쪽 전송의 처리기 — 받은 사건을 바깥 전송의 길로 넘긴다(전송이 처리기를 겸하지 않게 멤버로 든다). */
        class InnerHandler final : public IStreamHandler
        {
        public:
            explicit InnerHandler( WebSocketAcceptTransport& owner )
                : _owner{ owner }
            {
            }

            void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override { _owner.handleOpened( handle, remote, origin ); }
            void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override { _owner.handleReceived( handle, pData, size ); }
            void onStreamWritable( StreamConnectionHandle handle ) override { _owner._pHandler->onStreamWritable( handle ); }
            void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override { _owner.handleClosed( handle, reason ); }

        private:
            WebSocketAcceptTransport& _owner;
        };

        void handleOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin );
        void handleReceived( StreamConnectionHandle handle, const uint8* pData, int32 size );
        void handleClosed( StreamConnectionHandle handle, StreamCloseReason reason );

        shared_ptr<Connection> findConnection( StreamConnectionHandle handle ) const;
        /** @brief 첫 바이트를 모아 갈래를 정합니다. 업그레이드가 끝나면 머리 뒤에 붙어 온 바이트를 프레임 해독기에 넘깁니다. */
        void detectProtocol( StreamConnectionHandle handle, Connection& connection );
        void receiveFrames( StreamConnectionHandle handle, Connection& connection, const uint8* pData, int32 size );
        /** @brief 받기를 멈춘 갈래(`Rejected`)로 바꾸고 받은 머리 바이트를 지웁니다(받기 길에서 부른다 — 보내기 잠금을 잡는다). */
        static void markRejected( Connection& connection );
        /** @brief 프레임 하나를 연결의 재사용 버퍼에 싸서 보냅니다 — @p connection 의 `_sendMutex` 를 쥔 채 부른다. */
        StreamSendResult sendFrameLocked( StreamConnectionHandle handle, Connection& connection, WebSocketFrameKind kind, const uint8* pData, int32 size );

        static constexpr int32 kMaxRetainedSendFrameBytes = 64 * 1024; ///< 보내기 버퍼가 보낸 뒤에도 쥐고 있을 용량의 상한

    private:
        InnerHandler                                  _innerHandler;
        IStreamHandler*                               _pHandler;
        int32                                         _maxQueuedSendBytes;
        mutable mutex                                 _mutex;         ///< `_mapConnection` 만 지킨다(안쪽을 부르는 동안 쥐지 않는다)
        unordered_map<uint64, shared_ptr<Connection>> _mapConnection; ///< 받은 연결만(키 `StreamConnectionHandle::packed`)
    };
} // namespace sw
