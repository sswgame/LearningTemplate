/**
 * @file DebugChannel.h
 * @brief 디버그 채널: 실행 중인 서버(또는 클라이언트)에 붙어 개발 명령을 원격으로 부르는 읽기 중심의 TCP 채널입니다. Dev 의 디버그 채널(개발 명령 전부)과 Shipping 의 관리 채널(`ServerApp` 이 허용 목록 명령만 연결)이 이 클래스를 같이 씁니다 — 전송 · 토큰 · 루프백 규칙을 한 곳에 둡니다.
 * @details 루프백에만 묶음 · 토큰 필수. 채널 자신은 값을 쓰지 않고 받은 줄을 실행기에 넘깁니다. 임의 프로퍼티 쓰기는 개발 명령 `object.set` 하나이고 개발 빌드의 콘솔에만 있습니다 —
 *          Shipping 의 관리 채널은 허용 목록 밖의 줄을 거절하므로 그 명령에 닿지 않습니다.
 *          프로토콜 요청은 한 줄 `<토큰> <개발 명령 한 줄>\n`, 응답은 `OK <바이트 수>\n<본문>` 또는 `ERR <바이트 수>\n<본문>` 입니다.
 *          토큰이 틀리면 `ERR` 하나를 돌려주고 연결을 닫습니다(그 연결의 줄은 실행하지 않는다). 한 연결로 요청을 여러 번 보낼 수 있습니다.
 *          스레드 I/O 스레드는 줄을 큐에 쌓기만 하고, `poll()` 가 게임 스레드에서 명령을 실행해 답합니다 — 씬을 읽는 명령이 게임 스레드에서 돌아야 하고,
 *          서버가 `pause` 로 멈춰 있어도 루프는 `poll()` 를 계속 부르므로 멈춘 상태의 값을 읽을 수 있습니다(중단점에서 값을 보는 쓰임).
 *          실행기는 델리게이트로 받아 이 파일은 콘솔을 모릅니다(서버는 `DevConsole::execute`).
 *          `DebugChannelClient` 는 같은 프로토콜의 동기 클라이언트입니다(에디터 · 테스트 · 도구).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/condition_variable.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"

namespace sw
{
    /** @brief 명령 한 줄의 답입니다. 값은 `OK` 본문, 실패는 `ERR` 본문(받는 사람에게 보이는 오류 글 그대로)입니다. */
    using DebugChannelReply = expected<string, string>;
    /** @brief 명령 한 줄을 실행하고 답을 돌려줍니다. 게임 스레드에서만 부릅니다. */
    using DebugChannelExecuteDelegate = Delegate<DebugChannelReply( string_view line )>;

    /** @class DebugChannel @brief 서버 쪽 채널입니다. 전송은 빌려 쓴다(부르는 쪽이 만들고, 이것을 내린 뒤 지운다). */
    class SW_API DebugChannel final : public IStreamHandler
    {
    public:
        /** @brief 디버그 채널 설정입니다. */
        struct Desc
        {
            NetAddress _bindAddress{ NetAddress::makeLoopback( 0 ) }; ///< 루프백만 받는다(다른 주소면 시작을 거절). 포트 0 = 아무 포트
            SecretText _token;                                        ///< 비면 시작을 거절한다. 사라질 때 지우고 로그 서식에 넘길 수 없다
            int32      _maxLineBytes{ 4096 };                         ///< 요청 한 줄의 상한(넘으면 끊는다)
            int32      _maxQueuedLines{ 64 };                         ///< 게임 스레드가 아직 못 돌린 줄의 상한(넘는 줄은 `ERR busy`)
        };

        DebugChannel();
        ~DebugChannel() override;

        DebugChannel( const DebugChannel& )            = delete;
        DebugChannel& operator=( const DebugChannel& ) = delete;

        /** @brief 루프백 주소와 토큰이 올바르면 받기를 시작합니다. 아니면 false(이유는 로그). */
        [[nodiscard]] bool initialize( IStreamTransport* pTransport, const StreamTransportDesc& transportSettings, const Desc& settings,
                                       const DebugChannelExecuteDelegate& execute );
        /** @brief 전송을 내립니다. 두 번 불러도 됩니다. */
        void   shutdown();
        uint16 getListenPort() const;

        /** @brief 게임 스레드에서 쌓인 요청을 실행해 답합니다. 실행한 줄 수입니다. */
        uint32 poll();

        // IStreamHandler — I/O 스레드
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        struct Connection
        {
            SecretBuffer _buffer{}; ///< 줄마다 앞에 토큰이 온다. 덜어 내거나 닫으면 지운다
            uint64       _packedHandle{ 0 };
        };
        struct Request
        {
            uint64 _packedHandle{ 0 };
            string _command{};
        };

        void sendReply( uint64 packedHandle, bool bOk, string_view body ) const;

    private:
        vector<Connection> _listConnection    SW_GUARDED_BY( _mutex );
        vector<Request> _listRequest          SW_GUARDED_BY( _mutex );
        OnceInit<Desc>                        _settings;
        OnceInit<DebugChannelExecuteDelegate> _execute;
        mutex                                 _mutex;
        OnceInit<IStreamTransport*>           _pTransport;
    };

    /**
     * @class DebugChannelClient
     * @brief 같은 프로토콜의 동기 클라이언트입니다 — 연결하고, 요청 하나를 보내고 답이 올 때까지 기다립니다. 스레드 하나에서 씁니다.
     */
    class SW_API DebugChannelClient final : public IStreamHandler
    {
    public:
        DebugChannelClient();
        ~DebugChannelClient() override;

        DebugChannelClient( const DebugChannelClient& )            = delete;
        DebugChannelClient& operator=( const DebugChannelClient& ) = delete;

        /** @brief 사람이 친 주소 @p address(`127.0.0.1:<포트>`)를 읽습니다. 채널은 루프백에만 묶이므로 루프백이 아니거나 읽지 못하면 비어 있습니다. 붙기 전에 거절하는 입구다. */
        [[nodiscard]] static optional<NetAddress> parseLoopbackAddress( string_view address );
        /** @brief 서버에 붙습니다(@p timeout 안에 열려야 true). */
        [[nodiscard]] bool connect( const NetAddress& remote, string_view token, Duration timeout );
        void               disconnect();
        bool               isConnected() const;
        /**
         * @brief 명령 한 줄을 보내고 답을 기다립니다. 값은 `OK` 본문입니다. 실패는 서버의 `ERR` 본문이거나, 붙지 않았을 때 · 끊겼을 때 · 시한이 지났을 때 그 까닭을 적은 글입니다.
         */
        [[nodiscard]] DebugChannelReply request( string_view commandLine, Duration timeout );

        // IStreamHandler — I/O 스레드
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        unique_ptr<IStreamTransport> _transport;
        SecretText                   _token;
        string _received             SW_GUARDED_BY( _mutex );
        mutable mutex                _mutex;
        condition_variable           _stateChanged; ///< 전송 콜백이 열림 · 받은 바이트 · 닫힘을 적은 뒤 깨운다(`connect` · `request` 가 `_mutex` 아래에서 잠든다)
        StreamConnectionHandle       _handle;
        uint8                        _bOpen    : 1 SW_GUARDED_BY( _mutex );
        uint8                        _bClosed  : 1 SW_GUARDED_BY( _mutex );
        [[maybe_unused]] uint8       _reserved : 6;
    };
} // namespace sw
