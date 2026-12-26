/**
 * @file StreamPeer.h
 * @brief 스트림 연결 하나의 바이트 경로입니다. 스트림 핸들과 선택적 TLS 세션으로 이루어집니다.
 *        평문을 네트워크로 보내고(TLS 면 세션을 거쳐) 받은 바이트를 평문으로 복호화합니다. HTTP 클라이언트 · 서버와 RESP 연결이 같이 쓴다.
 * @details Godot `StreamPeer`(`StreamPeerTCP` · `StreamPeerTLS`)와 같은 자리다. 프로토콜을 모르므로 Core 의 전송 옆에 둔다.
 *          스레드 안전하지 않다. 주인(`HTTPClient`, `HTTPServer`, `RESPConnection`)이 잠금을 잡고 부른다.
 *          피어는 연결 핸들을 받아야 생긴다(`open`). 핸들을 나중에 넣던 모양(`setHandle`)은 빠뜨려도 컴파일되어 HTTP/2 전송이 모두 졌다.
 *          주인은 연결 전에는 피어 없이(`unique_ptr` 빈 값) TLS 맥락만 들고, 연결을 맺거나 받은 자리에서 피어를 연다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Network/Transport/StreamTransportDesc.h"

namespace sw
{
    class IStreamTransport;
    class ITLSContext;
    class ITLSSession;
    class SecretBuffer;

    /**
     * @class StreamPeer
     * @brief 바이트 길 하나입니다.
     */
    class SW_API StreamPeer
    {
    public:
        /** @brief @p tlsSession 이 비면 평문 피어입니다. 보통은 `open` 으로 만든다. */
        StreamPeer( StreamConnectionHandle handle, unique_ptr<ITLSSession> tlsSession );
        ~StreamPeer();

        StreamPeer( const StreamPeer& )            = delete;
        StreamPeer& operator=( const StreamPeer& ) = delete;

        /**
         * @brief 맺거나 받은 연결 @p handle 의 피어를 엽니다. @p pTLSContext 가 있으면 TLS 세션을 만들고, 만들지 못하면 nullptr 입니다(평문으로 물러서지 않는다).
         * @details 연결이 없으면 피어도 없다. 핸들이 무효면 nullptr 입니다.
         */
        [[nodiscard]] static unique_ptr<StreamPeer> open( StreamConnectionHandle handle, ITLSContext* pTLSContext );
        /**
         * @brief 평문을 연결에 싣습니다(TLS 핸드셰이크 전이면 세션이 모았다가 보낸다). TLS 세션이 받지 않으면 `Closed` 입니다.
         * @details 전송의 보낼 줄 상한(`_maxQueuedSendBytes`)보다 큰 것은 한 번에 실을 수 없다. 나눠 싣고 `QueuedAboveHighWatermark` 면 `onStreamWritable` 을 기다린다.
         *          핸드셰이크 전에 모으는 평문에는 상한이 없다 — 큰 본문은 `isEstablished` 뒤에 싣는다.
         */
        [[nodiscard]] StreamSendResult writePlain( IStreamTransport& transport, const uint8* pData, size_t size );
        /** @brief 받은 바이트를 평문으로 복호화해 @p outPlainBytes 뒤에 붙입니다. TLS 실패거나 세션이 내놓은 레코드를 보내지 못했으면 false. 응답에 토큰이 실리므로 지우는 버퍼에만 꺼낸다. */
        [[nodiscard]] bool readReceived( IStreamTransport& transport, const uint8* pData, int32 size, SecretBuffer& outPlainBytes );
        /** @brief TLS 핸드셰이크를 시작합니다. 클라이언트가 연결이 열린 직후 부릅니다. */
        [[nodiscard]] bool flushHandshake( IStreamTransport& transport );

        StreamConnectionHandle getHandle() const { return _handle; }
        bool                   isSecure() const { return _tlsSession != nullptr; }
        const utf8*            getFailureText() const;
        /** @brief TLS 핸드셰이크가 끝났는가(평문 연결은 늘 true). */
        bool isEstablished() const;
        /** @brief 핸드셰이크가 끝난 뒤 협상된 ALPN 프로토콜 이름입니다. 평문이거나 합의가 없으면 빈 문자열. */
        string getNegotiatedProtocol() const;

    private:
        [[nodiscard]] StreamSendResult flushCiphertext( IStreamTransport& transport );

    private:
        vector<uint8>                _cipherBytes;
        unique_ptr<ITLSSession>      _tlsSession;
        const StreamConnectionHandle _handle;
    };
} // namespace sw
