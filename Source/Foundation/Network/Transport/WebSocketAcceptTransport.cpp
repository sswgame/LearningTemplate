#include "pch.h"

#include "Foundation/Network/Transport/WebSocketAcceptTransport.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    WebSocketAcceptTransport::WebSocketAcceptTransport( unique_ptr<IStreamTransport> pInner )
        : StreamTransportDecorator{ std::move( pInner ) }
        , _innerHandler{ *this }
        , _pHandler{ nullptr }
        , _maxQueuedSendBytes{ StreamLimit::kDefaultMaxQueuedSendBytes }
        , _mutex{}
        , _mapConnection{}
    {
    }

    WebSocketAcceptTransport::~WebSocketAcceptTransport()
    {
        if ( _pInner != nullptr )
            _pInner->shutdown(); // 안쪽이 닫힘 콜백을 이 객체로 부르므로 멤버가 사라지기 전에 내린다
    }

    bool WebSocketAcceptTransport::initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings )
    {
        if ( _pInner == nullptr || pHandler == nullptr )
            return false;
        _pHandler           = pHandler;
        _maxQueuedSendBytes = settings._maxQueuedSendBytes;
        return _pInner->initialize( &_innerHandler, settings );
    }

    shared_ptr<WebSocketAcceptTransport::Connection> WebSocketAcceptTransport::findConnection( StreamConnectionHandle handle ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        found = _mapConnection.find( handle.packed() );
        return found != _mapConnection.end() ? found->second : nullptr;
    }

    StreamSendResult WebSocketAcceptTransport::send( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        const shared_ptr<Connection> connection = findConnection( handle );
        if ( connection == nullptr )
            return _pInner->send( handle, pData, size ); // 내가 건 연결 · 이미 닫힌 핸들 — 안쪽이 답한다
        ScopedLock<mutex> lock{ connection->_sendMutex };
        switch ( connection->_mode )
        {
            case ConnectionMode::Sniff:
            case ConnectionMode::Handshake:
            {
                if ( static_cast<int64>( connection->_pendingSend.size() ) + size > _maxQueuedSendBytes )
                    return StreamSendResult::QueueFull;
                connection->_pendingSend.append( pData, static_cast<size_t>( size ) );
                return StreamSendResult::Queued;
            }
            case ConnectionMode::WebSocket:
            {
                return sendFrameLocked( handle, *connection, WebSocketFrameKind::Binary, pData, size );
            }
            case ConnectionMode::Raw:
            {
                break;
            }
            case ConnectionMode::Rejected:
            {
                return StreamSendResult::Closed; // 거절했거나 닫는 중이다 — 쌓아 두면 아무도 흘리지 않는다
            }
        }
        return _pInner->send( handle, pData, size );
    }

    StreamSendResult WebSocketAcceptTransport::sendFrameLocked( StreamConnectionHandle handle, Connection& connection, WebSocketFrameKind kind, const uint8* pData, int32 size )
    {
        SecretBuffer& frame = connection._sendFrame; // 늘 빈 채로 온다(아래에서 지운다)
        WebSocketProtocol::appendFrame( frame, kind, pData, size );
        const StreamSendResult result = _pInner->send( handle, frame.data(), static_cast<int32>( frame.size() ) );
        // 큰 메시지 한 번이 연결마다 그 용량을 붙잡지 않게 상한을 넘은 버퍼는 놓는다(연결 수 × 가장 큰 메시지가 되지 않게).
        if ( frame.capacity() > static_cast<size_t>( kMaxRetainedSendFrameBytes ) )
            frame = SecretBuffer{};
        else
            frame.secureZero(); // 다음 보내기까지 토큰을 들고 있지 않게
        return result;
    }

    void WebSocketAcceptTransport::close( StreamConnectionHandle handle, StreamCloseMode mode )
    {
        const shared_ptr<Connection> connection = findConnection( handle );
        if ( connection != nullptr && mode == StreamCloseMode::Graceful )
        {
            ScopedLock<mutex> lock{ connection->_sendMutex };
            if ( connection->_mode == ConnectionMode::WebSocket )
            {
                // 닫는 까닭 코드를 앞에 둔 Close 프레임(RFC 6455 5.5.1) — 브라우저의 close 이벤트가 깨끗한 닫힘(wasClean)으로 본다
                const uint8 arrCode[] = { static_cast<uint8>( WebSocketProtocol::kCloseCodeNormal >> 8 ), static_cast<uint8>( WebSocketProtocol::kCloseCodeNormal & 0xFFu ) };
                (void)sendFrameLocked( handle, *connection, WebSocketFrameKind::Close, arrCode, static_cast<int32>( sizeof( arrCode ) ) );
            }
        }
        _pInner->close( handle, mode );
    }

    void WebSocketAcceptTransport::handleOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        if ( origin == StreamOpenOrigin::Accepted )
        {
            shared_ptr<Connection> connection = make_shared<Connection>();
            connection->_pingBucket.initialize( kPingBurst, kPingRefillInterval, MonotonicClock::now() );
            ScopedLock<mutex> lock{ _mutex };
            _mapConnection[handle.packed()] = std::move( connection );
        }
        _pHandler->onStreamOpened( handle, remote, origin );
    }

    void WebSocketAcceptTransport::handleClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            _mapConnection.erase( handle.packed() );
        }
        _pHandler->onStreamClosed( handle, reason );
    }

    void WebSocketAcceptTransport::handleReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        const shared_ptr<Connection> connection = findConnection( handle );
        if ( connection == nullptr )
        {
            _pHandler->onStreamReceived( handle, pData, size );
            return;
        }
        // 갈래는 이 받기 길만 바꾸므로 잠금 없이 읽어도 된다(쓰는 쪽이 이 스레드다).
        switch ( connection->_mode )
        {
            case ConnectionMode::Raw:
            {
                _pHandler->onStreamReceived( handle, pData, size );
                return;
            }
            case ConnectionMode::WebSocket:
            {
                receiveFrames( handle, *connection, pData, size );
                return;
            }
            case ConnectionMode::Sniff:
            case ConnectionMode::Handshake:
            {
                connection->_handshake.append( pData, static_cast<size_t>( size ) );
                detectProtocol( handle, *connection );
                return;
            }
            case ConnectionMode::Rejected:
            {
                // 거절 · Close 뒤에도 보내는 상대다 — 쌓지 않고(머리 줄이 끝없이 늘었다) 바로 끊는다.
                _pInner->close( handle, StreamCloseMode::Abort );
                return;
            }
        }
    }

    void WebSocketAcceptTransport::markRejected( Connection& connection )
    {
        ScopedLock<mutex> lock{ connection._sendMutex };
        connection._mode = ConnectionMode::Rejected;
        connection._pendingSend.secureZero();
        connection._handshake.secureZero();
    }

    void WebSocketAcceptTransport::detectProtocol( StreamConnectionHandle handle, Connection& connection )
    {
        const string_view received = connection._handshake.view();
        const string_view prefix{ WebSocketProtocol::kRequestPrefix };
        if ( connection._mode == ConnectionMode::Sniff )
        {
            const size_t compared = MathUtil::min( received.size(), prefix.size() );
            if ( received.substr( 0, compared ) != prefix.substr( 0, compared ) )
            {
                // 원시 스트림 — 쌓아 둔 보내기를 먼저 흘리고(위 층이 보낸 순서) 받은 바이트를 그대로 올린다.
                {
                    ScopedLock<mutex> lock{ connection._sendMutex };
                    connection._mode = ConnectionMode::Raw;
                    if ( connection._pendingSend.empty() == false )
                        (void)_pInner->send( handle, connection._pendingSend.data(), static_cast<int32>( connection._pendingSend.size() ) );
                    connection._pendingSend = SecretBuffer{};
                }
                const SecretBuffer bytes = std::move( connection._handshake ); // 옮기면 원본은 빈다. 올린 뒤 사라지며 지운다
                _pHandler->onStreamReceived( handle, bytes.data(), static_cast<int32>( bytes.size() ) );
                return;
            }
            if ( compared < prefix.size() )
                return; // `GE` 까지만 왔다 — 더 받는다
            // 보내기는 Sniff · Handshake 를 같게 다루지만, 다른 스레드의 보내기가 이 칸을 읽고 있으므로 바꾸기는 다른 갈래 바꿈처럼 보내기 잠금 안에서 한다.
            ScopedLock<mutex> lock{ connection._sendMutex };
            connection._mode = ConnectionMode::Handshake;
        }

        const size_t headerEnd = received.find( WebSocketProtocol::kHeaderTerminator );
        if ( headerEnd == string_view::npos )
        {
            if ( static_cast<int32>( received.size() ) > WebSocketProtocol::kMaxHandshakeBytes )
            {
                markRejected( connection );
                _pInner->close( handle, StreamCloseMode::Abort );
            }
            return;
        }
        const size_t headerSize = headerEnd + string_view{ WebSocketProtocol::kHeaderTerminator }.size();
        string       clientKey;
        if ( static_cast<int32>( headerSize ) > WebSocketProtocol::kMaxHandshakeBytes ||
             WebSocketProtocol::parseUpgradeRequest( received.substr( 0, headerSize ), clientKey ) == false )
        {
            // 한 번만 답한다 — 갈래를 그대로 두면 뒤에 오는 바이트마다 머리를 다시 읽어 400 을 되풀이하고 머리 줄이 닫힐 때까지 끝없이 늘었다.
            markRejected( connection );
            const string reject = WebSocketProtocol::makeRejectResponse();
            (void)_pInner->send( handle, reinterpret_cast<const uint8*>( reject.data() ), static_cast<int32>( reject.size() ) );
            _pInner->close( handle, StreamCloseMode::Graceful );
            return;
        }
        {
            ScopedLock<mutex> lock{ connection._sendMutex };
            const string      response = WebSocketProtocol::makeUpgradeResponse( clientKey );
            (void)_pInner->send( handle, reinterpret_cast<const uint8*>( response.data() ), static_cast<int32>( response.size() ) );
            connection._mode = ConnectionMode::WebSocket;
            if ( connection._pendingSend.empty() == false )
                (void)sendFrameLocked( handle, connection, WebSocketFrameKind::Binary, connection._pendingSend.data(), static_cast<int32>( connection._pendingSend.size() ) );
            connection._pendingSend = SecretBuffer{};
        }
        // 머리 뒤에 붙어 온 프레임은 사본 없이 그 자리에서 해독기로 넘긴다. 옮겨 받은 지역 버퍼가 사라지며 지운다.
        const SecretBuffer handshake = std::move( connection._handshake );
        if ( handshake.size() > headerSize )
            receiveFrames( handle, connection, handshake.data() + headerSize, static_cast<int32>( handshake.size() - headerSize ) );
    }

    void WebSocketAcceptTransport::receiveFrames( StreamConnectionHandle handle, Connection& connection, const uint8* pData, int32 size )
    {
        connection._decoder.append( pData, size );
        WebSocketFrameView frame;
        while ( true )
        {
            const FrameDecodeResult result = connection._decoder.next( frame );
            if ( result == FrameDecodeResult::NeedMore )
                return;
            if ( result == FrameDecodeResult::Malformed )
            {
                markRejected( connection );
                _pInner->close( handle, StreamCloseMode::Abort ); // 위 층은 onStreamClosed 로 안다
                return;
            }
            switch ( frame._kind )
            {
                case WebSocketFrameKind::Binary:
                case WebSocketFrameKind::Continuation: // 조각난 이진 메시지 — 스트림이라 몸을 그대로 잇는다
                {
                    if ( frame._payloadSize > 0 )
                        _pHandler->onStreamReceived( handle, frame._pPayload, frame._payloadSize );
                    break;
                }
                case WebSocketFrameKind::Ping:
                {
                    if ( connection._pingBucket.tryConsume( MonotonicClock::now() ) == false )
                    {
                        markRejected( connection ); // Pong 반사로 대역 · CPU 를 부풀리는 상대다(`kPingBurst`)
                        _pInner->close( handle, StreamCloseMode::Abort );
                        return;
                    }
                    ScopedLock<mutex> lock{ connection._sendMutex };
                    (void)sendFrameLocked( handle, connection, WebSocketFrameKind::Pong, frame._pPayload, frame._payloadSize );
                    break;
                }
                case WebSocketFrameKind::Pong:
                {
                    break;
                }
                case WebSocketFrameKind::Close:
                {
                    // 저쪽이 닫는다 — 같은 코드로 답하고 닫는다(RFC 6455 5.5.1). 위 층은 안쪽의 닫힘 까닭을 받는다.
                    {
                        ScopedLock<mutex> lock{ connection._sendMutex };
                        (void)sendFrameLocked( handle, connection, WebSocketFrameKind::Close, frame._pPayload, frame._payloadSize );
                        connection._mode = ConnectionMode::Rejected; // Close 뒤의 프레임(RFC 6455 5.5.1 은 보내지 않는다)은 위로 올리지 않는다
                    }
                    _pInner->close( handle, StreamCloseMode::Graceful );
                    return;
                }
                case WebSocketFrameKind::Text: // 이 관은 이진만 쓴다 — 텍스트는 프로토콜 오류다
                {
                    {
                        ScopedLock<mutex> lock{ connection._sendMutex };
                        const uint8       arrCode[] = { static_cast<uint8>( WebSocketProtocol::kCloseCodeProtocol >> 8 ), static_cast<uint8>( WebSocketProtocol::kCloseCodeProtocol & 0xFFu ) };
                        (void)sendFrameLocked( handle, connection, WebSocketFrameKind::Close, arrCode, static_cast<int32>( sizeof( arrCode ) ) );
                        connection._mode = ConnectionMode::Rejected;
                    }
                    _pInner->close( handle, StreamCloseMode::Graceful );
                    return;
                }
            }
        }
    }
} // namespace sw
