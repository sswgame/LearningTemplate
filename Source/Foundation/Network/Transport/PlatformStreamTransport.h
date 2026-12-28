/**
 * @file PlatformStreamTransport.h
 * @brief 플랫폼 스트림 전송(IOCP · epoll)이 같은 모양으로 드는 상태 칸과, 연결 표에 바로 넘기는 `IStreamTransport` 함수입니다.
 * @details 플랫폼 전송은 OS 형식(SOCKET · OVERLAPPED · epoll fd)을 .cpp 의 상태 형식에만 둔다. 그 상태가 `PlatformStreamTransportState` 를 상속하고,
 *          전송 클래스는 `PlatformStreamTransport<그 상태>` 를 상속해 표 조회 · 통계 · 리슨 포트를 따로 적지 않는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/StreamConnectionTable.h"

namespace sw
{
    /**
     * @brief 플랫폼 전송 상태의 공통 칸입니다.
     * @tparam TConnection `StreamConnectionState` 를 상속한 플랫폼 연결 형식
     */
    template <typename TConnection>
    struct PlatformStreamTransportState
    {
        /** @brief `shutdown` 이 닫힘 콜백 · 걸린 작업이 끝나기를 기다리는 상한입니다. 넘으면 남은 연결을 그 자리에서 거둔다. */
        static constexpr Duration kShutdownTimeout = Duration::fromMilliseconds( 5000 );

        StreamConnectionTable<TConnection> _table;
        OnceInit<StreamTransportDesc>      _settings; ///< initialize 가 I/O 스레드를 띄우기 전에 한 번 정한다(shutdown 이 비운다).
        OnceInit<IStreamHandler*>          _pHandler; ///< 위와 같다.
        StopSource                         _stop;
        uint16                             _listenPort{ 0 };
        uint8                              _bInitialized{ SW_FALSE };

        /**
         * @brief 새 연결 슬롯을 @p openLockedFunction(TConnection&, uint32 index) 로 엽니다. 표가 가득 찼거나 받은 연결이 주소당 상한을 넘으면 nullptr 이다(부르는 쪽이 소켓을 닫는다).
         */
        template <typename FnOpenLocked>
        TConnection* allocateConnection( const NetAddress& remote, StreamConnectionPhase phase, FnOpenLocked&& openLockedFunction, StreamConnectionHandle& outHandle )
        {
            if ( phase == StreamConnectionPhase::Open )
                return _table.allocateAccepted( remote, _settings.get(), openLockedFunction, outHandle ); // 바로 열리는 것은 받은 연결뿐이다
            return _table.allocate( openLockedFunction, outHandle );
        }

        /** @brief I/O 스레드를 모두 합류한 뒤 다시 initialize 할 수 있게 공통 칸을 비웁니다(`shutdown` 의 끝). */
        void resetAfterShutdown()
        {
            _listenPort   = 0;
            _bInitialized = SW_FALSE;
            _settings.reset();
            _pHandler.reset();
        }
    };

    /**
     * @brief 연결 표에 바로 넘기는 `IStreamTransport` 함수를 둔 플랫폼 전송의 기반입니다.
     * @tparam TState .cpp 에 정의한 상태 형식(`PlatformStreamTransportState` 를 상속). 생성자 · 소멸자가 그 정의 뒤에서 지어져야 한다.
     */
    template <typename TState>
    class PlatformStreamTransport : public IStreamTransport
    {
    public:
        uint16             getListenPort() const override { return _state->_listenPort; }
        void               markHandshakeComplete( StreamConnectionHandle handle ) override { _state->_table.markHandshakeComplete( handle ); }
        [[nodiscard]] bool setRemoteAddress( StreamConnectionHandle handle, const NetAddress& remote ) override
        {
            return _state->_table.rebindRemote( handle, remote, _state->_settings->_maxConnectionsPerRemote );
        }
        NetAddress           getRemoteAddress( StreamConnectionHandle handle ) const override { return _state->_table.findRemote( handle ); }
        StreamTransportStats getStats() const override { return _state->_table.getStats(); }

    protected:
        PlatformStreamTransport()
            : _state{ make_unique<TState>() }
        {
        }

    protected:
        unique_ptr<TState> _state;
    };
} // namespace sw
