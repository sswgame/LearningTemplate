/**
 * @file IStreamTransport.h
 * @brief 스트림(TCP) 전송의 이벤트 루프 인터페이스 — 수락 · 연결 · 읽기 · 쓰기 완료를 처리기에 알립니다. 구현은 Windows IOCP · 리눅스 epoll · 루프백(테스트).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/unordered_map.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class IStreamHandler
     * @brief 전송이 부르는 콜백입니다. I/O 스레드(또는 `pollIO` 를 부른 스레드)에서 불립니다.
     * @details 약속: 한 연결의 `onStreamReceived` 는 받은 순서대로 하나씩 온다. `onStreamWritable` 은 다른 I/O 스레드에서 겹칠 수 있다.
     *          `onStreamClosed` 는 그 연결의 마지막 콜백이고 정확히 한 번이다(열린 적 없는 연결, 곧 연결 실패도 한 번). 콜백 안에서 `send` · `close` ·
     *          `setReceivePaused` 를 불러도 된다. 콜백은 오래 막지 않는다 — 무거운 일은 게임 스레드 큐로 넘긴다(`StreamMessageEndpoint`).
     */
    class SW_API IStreamHandler
    {
    public:
        IStreamHandler()          = default;
        virtual ~IStreamHandler() = default;

        IStreamHandler( const IStreamHandler& )            = default;
        IStreamHandler& operator=( const IStreamHandler& ) = default;

        /** @brief 연결이 열렸습니다. @p origin 은 리슨으로 받은 연결인지, 이쪽이 `connect` 한 것인지입니다. */
        virtual void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) = 0;
        /** @brief 받은 바이트입니다. @p pData 는 콜백 동안만 유효합니다. */
        virtual void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) = 0;
        /** @brief 높은 물금을 넘었던 보낼 줄이 낮은 물금 아래로 내려갔습니다. */
        virtual void onStreamWritable( StreamConnectionHandle /*handle*/ ) {}
        /** @brief 연결이 닫혔습니다 — 이 핸들의 마지막 콜백입니다. */
        virtual void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) = 0;
    };

    /**
     * @class StreamHandlerRelay
     * @brief 안쪽 스트림 전송의 콜백을 주인 @p TOwner 의 `handleOpened` · `handleReceived` · `handleWritable` · `handleClosed` 로 넘기는 처리기입니다.
     * @details 전송이 처리기를 겸하지 않게 주인이 멤버로 든다(장식자 · 데이터그램 전송). 주인은 `friend class StreamHandlerRelay<주인>;` 으로 그 네 함수를 비공개로 둔다.
     */
    template <typename TOwner>
    class StreamHandlerRelay final : public IStreamHandler
    {
    public:
        explicit StreamHandlerRelay( TOwner& owner )
            : _owner{ owner }
        {
        }

        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override { _owner.handleOpened( handle, remote, origin ); }
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override { _owner.handleReceived( handle, pData, size ); }
        void onStreamWritable( StreamConnectionHandle handle ) override { _owner.handleWritable( handle ); }
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override { _owner.handleClosed( handle, reason ); }

    private:
        TOwner& _owner;
    };

    /**
     * @brief 연결 핸들에서 연결마다의 상태(`shared_ptr<T>`)로 가는 표입니다(장식자 · 메시지 엔드포인트 · 데이터그램 전송). 잠금은 주인이 쥔다 — 주인마다 표와 한 잠금 아래 지킬 칸이 따로 있다.
     * @details 찾은 상태는 `shared_ptr` 로 돌려준다. 잠금을 놓은 뒤 I/O 스레드가 연결을 닫아 표에서 빼도 쥔 쪽은 끝까지 쓴다.
     *          핸들은 안쪽 전송이 발행하므로 표가 핸들을 발행하는 `SlotHandleTable` 을 쓰지 않는다.
     */
    template <typename T>
    class StreamConnectionMap
    {
    public:
        /** @brief @p handle 의 상태입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] shared_ptr<T> find( StreamConnectionHandle handle ) const
        {
            const auto found = _mapState.find( handle.getPacked() );
            return found != _mapState.end() ? found->second : shared_ptr<T>{};
        }

        /** @brief @p handle 의 상태를 @p pState 로 둡니다(같은 핸들이 있으면 바꾼다). */
        void insert( StreamConnectionHandle handle, shared_ptr<T> pState ) { _mapState[handle.getPacked()] = std::move( pState ); }

        /** @brief @p handle 의 상태를 표에서 빼 돌려줍니다. 없으면 nullptr 입니다. */
        shared_ptr<T> take( StreamConnectionHandle handle )
        {
            const auto found = _mapState.find( handle.getPacked() );
            if ( found == _mapState.end() )
                return shared_ptr<T>{};
            shared_ptr<T> pState = std::move( found->second );
            _mapState.erase( found );
            return pState;
        }

        /** @brief 상태마다 fn(T&) 를 부릅니다. 도는 동안 표를 고치지 않습니다. */
        template <typename Fn>
        void forEach( Fn&& fn ) const
        {
            for ( const auto& entry : _mapState )
            {
                fn( *entry.second );
            }
        }

        void clear() { _mapState.clear(); }

    private:
        unordered_map<uint64, shared_ptr<T>> _mapState; ///< 키 `StreamConnectionHandle::packed`
    };

    /**
     * @class IStreamTransport
     * @brief 스트림 전송 하나 — 리슨 하나와 여러 연결(받은 것 · 건 것)을 한 이벤트 루프(들)에서 돕니다.
     * @details `send` · `close` · `setReceivePaused` · `connect` 는 아무 스레드에서나. `initialize` · `listen` · `shutdown` 은 한 스레드(소유자)에서.
     *          `shutdown` 이 돌아오면 콜백은 더 오지 않는다(열린 연결은 모두 `Shutdown` 으로 닫히며 `onStreamClosed` 를 받는다).
     *          `connect` 는 콜백 안이면 `shutdown` 과 겹쳐도 된다. 다른 스레드에서 부르는 쪽은 `shutdown` 을 부르기 전에 멈춘다 — 전송이 다 내려간 뒤에 올라온 연결은 닫을 스레드가 없다.
     */
    class IStreamTransport
    {
    public:
        IStreamTransport()          = default;
        virtual ~IStreamTransport() = default;

        IStreamTransport( const IStreamTransport& )            = delete;
        IStreamTransport& operator=( const IStreamTransport& ) = delete;

        /** @brief 처리기와 설정을 정하고 I/O 스레드를 띄웁니다. */
        [[nodiscard]] virtual bool initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings ) = 0;
        /** @brief 모든 연결을 끊고(Shutdown) I/O 스레드를 합류합니다. 두 번 불러도 됩니다. */
        virtual void shutdown() = 0;

        /**
         * @brief @p bindAddress 에서 받기 시작합니다. 포트 0 = 아무 포트(`getListenPort` 로 읽는다).
         * @details 주소가 묶을 인터페이스다 — `NetAddress::makeLoopback( port )` 은 이 기계에서만(운영 서버의 기본),
         *          `NetAddress::makeAnyInterface( port )` 는 모든 인터페이스(게임 · 서비스 서버). 루프백 망은 포트만 본다.
         */
        [[nodiscard]] virtual bool listen( const NetAddress& bindAddress ) = 0;
        virtual uint16             getListenPort() const                   = 0;
        /** @brief 연결을 겁니다. 시작도 못 하면 무효 핸들, 아니면 결과는 `onStreamOpened` 또는 `onStreamClosed( ConnectFailed )` 입니다. */
        virtual StreamConnectionHandle connect( const NetAddress& remote ) = 0;

        /** @brief 바이트를 보낼 줄에 쌓습니다(복사). 순서는 부른 순서 — 같은 연결을 두 스레드가 동시에 보내면 두 덩어리가 섞이지는 않지만 순서는 정해지지 않는다. */
        virtual StreamSendResult send( StreamConnectionHandle handle, const uint8* pData, int32 size ) = 0;
        virtual void             close( StreamConnectionHandle handle, StreamCloseMode mode )          = 0;
        /** @brief 읽기를 멈추고 · 다시 합니다(위 층의 받은 줄이 찼을 때 — 커널 버퍼가 차면 TCP 창이 닫혀 상대가 멈춘다). */
        virtual void setReceivePaused( StreamConnectionHandle handle, bool bPaused ) = 0;

        /**
         * @brief 위 층이 받은 연결의 핸드셰이크를 끝냈음을 알립니다. 이 뒤로는 `_handshakeTimeout` 로 닫지 않는다. 아무 스레드에서나.
         * @details 핸드셰이크를 모두 끝낸 맨 위 층(앱 Hello 를 받은 서버)이 부른다. 장식자는 넘기기만 한다 — 기한은 수락부터 이 호출까지 한 번 잰다.
         */
        virtual void markHandshakeComplete( StreamConnectionHandle handle ) = 0;
        /**
         * @brief 받은 연결의 원래 주소를 알립니다(PROXY 머리를 푼 장식자). 이 뒤로 `getRemoteAddress` 는 이 주소이고, 주소당 상한(`_maxConnectionsPerRemote`)도 이 주소로 센다.
         * @return 상한을 넘었거나 살아 있는 연결이 아니면 false 다. 부르는 쪽이 닫는다.
         */
        [[nodiscard]] virtual bool setRemoteAddress( StreamConnectionHandle handle, const NetAddress& remote ) = 0;

        /**
         * @brief `_ioThreadCount == 0` 일 때 부르는 쪽이 이벤트 루프를 한 번 돕니다(@p timeoutMilli 까지 기다림, 0 = 기다리지 않음). 처리한 완료 수입니다.
         *        I/O 스레드가 있으면 아무것도 하지 않고 0 입니다.
         */
        virtual int32 pollIO( int32 timeoutMilli ) = 0;

        virtual NetAddress           getRemoteAddress( StreamConnectionHandle handle ) const = 0;
        virtual StreamTransportStats getStats() const                                        = 0;

        /** @brief 바이트를 쌓았으면(물금을 넘었어도) true 입니다. 보내기의 성공 판정은 이것 하나로 한다. */
        [[nodiscard]] static constexpr bool isQueued( const StreamSendResult result ) noexcept
        {
            return result == StreamSendResult::Queued || result == StreamSendResult::QueuedAboveHighWatermark;
        }
    };

    /**
     * @brief 이 플랫폼의 실제 스트림 전송(Windows IOCP · 리눅스 · Android epoll · 웹 WebSocket)을 만듭니다.
     * @details 정의는 플랫폼 폴더의 전송 .cpp 끝에 하나씩 있다(`Windows/` · `LinuxKernel/` · `Web/` — 그 플랫폼에서만 지어진다). 구현이 없는 플랫폼은 링크에서 멈춘다.
     */
    struct SW_API StreamTransportFactory
    {
        static unique_ptr<IStreamTransport> createPlatformTransport();
    };

    /*
     * StreamTransportDecorator: 기본 호출을 안쪽 전송에 위임하는 장식자 기반입니다.
     * 각 장식자는 바꿀 함수만 재정의합니다. `initialize`는 처리기 등록 방식이 장식자마다 달라 직접 구현합니다.
     * 안쪽 전송은 `unique_ptr`로 소유하며 장식자와 함께 수명을 관리합니다.
     */
    class SW_API StreamTransportDecorator : public IStreamTransport
    {
    public:
        void                   shutdown() override { _pInner->shutdown(); }
        [[nodiscard]] bool     listen( const NetAddress& bindAddress ) override { return _pInner->listen( bindAddress ); }
        uint16                 getListenPort() const override { return _pInner->getListenPort(); }
        StreamConnectionHandle connect( const NetAddress& remote ) override { return _pInner->connect( remote ); }
        StreamSendResult       send( StreamConnectionHandle handle, const uint8* pData, int32 size ) override { return _pInner->send( handle, pData, size ); }
        void                   close( StreamConnectionHandle handle, StreamCloseMode mode ) override { _pInner->close( handle, mode ); }
        void                   setReceivePaused( StreamConnectionHandle handle, bool bPaused ) override { _pInner->setReceivePaused( handle, bPaused ); }
        void                   markHandshakeComplete( StreamConnectionHandle handle ) override { _pInner->markHandshakeComplete( handle ); }
        [[nodiscard]] bool     setRemoteAddress( StreamConnectionHandle handle, const NetAddress& remote ) override { return _pInner->setRemoteAddress( handle, remote ); }
        int32                  pollIO( int32 timeoutMilli ) override { return _pInner->pollIO( timeoutMilli ); }
        NetAddress             getRemoteAddress( StreamConnectionHandle handle ) const override { return _pInner->getRemoteAddress( handle ); }
        StreamTransportStats   getStats() const override { return _pInner->getStats(); }

    protected:
        /** @param pInner 감쌀 전송(소유권을 받는다). */
        explicit StreamTransportDecorator( unique_ptr<IStreamTransport> pInner )
            : _pInner{ std::move( pInner ) }
        {
        }

    protected:
        unique_ptr<IStreamTransport> _pInner;
    };

    /** @brief `StreamReceiveHold::accept` 의 결과입니다. */
    ENUM()
    enum class [[nodiscard]] StreamReceiveHoldResult : uint8
    {
        Deliver = 0, ///< 멈추지 않았고 든 것이 없다 — 받은 바이트를 바로 위 층에 넘긴다
        Held,        ///< 들었다(멈췄거나, 먼저 든 것이 아직 넘어가지 않아 순서를 지킨다)
        Overflow,    ///< 상한을 넘었다 — 들지 않았다, 연결을 닫는다
    };

    /**
     * @class StreamReceiveHold
     * @brief 읽기를 멈출 수 없는 전송(브라우저 WebSocket)의 받는 쪽 배압 — 멈춘 동안 받은 바이트를 들고 있다가 다시 열면 `pollIO` 가 넘긴다.
     * @details OS 소켓은 읽기를 멈추면 TCP 윈도우가 닫혀 상대가 멈추지만, 브라우저 WebSocket 에는 흐름 제어가 없다(WebSocketStream 은 Chromium 전용이다).
     *          그래서 전송이 위 층 대신 바이트를 들고, 위 층의 `setReceivePaused` 계약(멈춘 동안 `onStreamReceived` 가 오지 않는다)을 지킨다. 들고 있는 양이
     *          상한을 넘으면 `Overflow` 다 — 전송은 그 연결을 닫는다. 잠금은 소유자(연결 칸)가 잡는다.
     */
    REFLECT( DevReflect )
    class SW_API StreamReceiveHold
    {
    public:
        REFLECT_BODY( DevReflect );
        StreamReceiveHold();

        void setPaused( bool bPaused ) { _bPaused = bPaused ? SW_TRUE : SW_FALSE; }

        /** @brief 받은 바이트를 판정합니다. 들 때는 복사합니다. @p maxHeldBytes 를 넘게 되면 `Overflow` 입니다. */
        [[nodiscard]] StreamReceiveHoldResult accept( const uint8* pData, int32 size, int32 maxHeldBytes );
        /** @brief 멈추지 않았고 든 것이 있으면 그것을 꺼내 돌려줍니다(받은 순서 그대로 이어 붙인 바이트). 아니면 빈 버퍼입니다. */
        [[nodiscard]] SecretBuffer takeReleasable();

    private:
        PROPERTY( NoSave )
        SecretBuffer _heldBytes; ///< 위 층의 StreamFrame(로그인 비밀번호 · 세션 토큰)이 실린다 — 늘고 비우고 사라질 때 지운다
        PROPERTY( NoSave )
        uint8 _bPaused;
    };
} // namespace sw
