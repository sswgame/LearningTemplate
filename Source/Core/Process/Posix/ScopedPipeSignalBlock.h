/**
 * @file ScopedPipeSignalBlock.h
 * @brief 파이프에 쓰는 동안 이 스레드에서만 SIGPIPE 를 막는 범위 객체입니다(POSIX 전용).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include <cerrno>
#include <csignal>
#include <ctime>
#include <pthread.h>

namespace sw
{
    /**
     * @class ScopedPipeSignalBlock
     * @brief 범위 동안 이 스레드의 SIGPIPE 를 막고, 범위를 나갈 때 앞 마스크로 되돌립니다.
     * @details 상대가 읽기를 닫은 파이프에 쓰면 SIGPIPE 가 프로세스를 죽인다. 처리기를 전역 무시(`signal( SIGPIPE, SIG_IGN )`)로 바꾸면
     *          그 설정이 exec 를 넘어 이후 띄우는 모든 자식에 상속되므로 이 스레드의 마스크만 바꾼다. 파이프에는 소켓의 `MSG_NOSIGNAL` 이 없다(소켓은 그것을 쓴다).
     *          쓰기가 EPIPE 로 지면 `consumeBrokenPipeSignal` 로 그 쓰기가 낸 신호를 거둔다. 안 거두면 마스크를 되돌리는 순간 전달된다.
     */
    class ScopedPipeSignalBlock
    {
    public:
        ScopedPipeSignalBlock() noexcept
            : _pipeSignal{}
            , _previousMask{}
            , _bPendingBefore{ SW_FALSE }
        {
            sigemptyset( &_pipeSignal );
            sigaddset( &_pipeSignal, SIGPIPE );
            sigset_t pendingSignal;
            sigpending( &pendingSignal );
            _bPendingBefore = sigismember( &pendingSignal, SIGPIPE ) == 1 ? SW_TRUE : SW_FALSE;
            pthread_sigmask( SIG_BLOCK, &_pipeSignal, &_previousMask );
        }
        ~ScopedPipeSignalBlock() { pthread_sigmask( SIG_SETMASK, &_previousMask, nullptr ); }

        ScopedPipeSignalBlock( const ScopedPipeSignalBlock& )            = delete;
        ScopedPipeSignalBlock& operator=( const ScopedPipeSignalBlock& ) = delete;

        /**
         * @brief 쓰기가 @p writeError(`errno`)로 졌을 때 부릅니다. EPIPE 면 그 쓰기가 낸 SIGPIPE 를 기다리지 않고 거둡니다.
         * @details 범위에 들기 전부터 걸려 있던 SIGPIPE 는 이 범위의 쓰기가 낸 것이 아니라 거두지 않는다.
         */
        void consumeBrokenPipeSignal( int32 writeError ) noexcept
        {
            if ( writeError != EPIPE || _bPendingBefore == SW_TRUE )
                return;
            const timespec noWait{ 0, 0 };
            (void)sigtimedwait( &_pipeSignal, nullptr, &noWait );
        }

    private:
        sigset_t _pipeSignal;
        sigset_t _previousMask;
        uint8    _bPendingBefore : 1;
    };
} // namespace sw
