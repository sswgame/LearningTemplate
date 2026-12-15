#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Concurrency/atomic.h"

#include "Foundation/Process/ShutdownSignal.h"

#if defined( SW_PLATFORM_POSIX )
    #include <signal.h>
    #include <unistd.h>

namespace sw
{
    namespace
    {
        struct PosixShutdownSignalInternal
        {
            static constexpr int32 kArrHandledSignal[] = { SIGINT, SIGTERM, SIGHUP };
            static constexpr int32 kInterruptExitCode  = 128 + SIGINT; ///< 셸이 Ctrl+C 로 끝난 프로세스에 주는 종료 코드(130)

            static inline struct sigaction s_arrPreviousAction[SW_COUNT_OF( kArrHandledSignal )]{};
            static inline struct sigaction s_previousPipeAction{};
            static inline atomic<bool>     s_bInstalled{ false };
            static inline atomic<uint32>   s_interruptCount{ 0 };

            /** @brief 신호 처리기 — async-signal-safe 함수만 부른다(원자 연산 · write · _exit). */
            static void onSignal( int32 signalNumber )
            {
                const uint32               earlier = signalNumber == SIGINT ? s_interruptCount.fetch_add( 1, std::memory_order_relaxed ) : 0u;
                const ShutdownSignalAction action  = ShutdownSignal::decideSignal( signalNumber, earlier );
                if ( action._bPassToDefault )
                {
                    static constexpr utf8 kMessage[] = "\nSecond interrupt - exiting immediately\n";
                    (void)write( STDERR_FILENO, kMessage, sizeof( kMessage ) - 1 ); // 신호 처리기 안 — 알림을 못 써도 바로 _exit 한다
                    _exit( kInterruptExitCode );
                }
                ShutdownSignal::request( action._cause );
            }
        };
    } // namespace

    bool ShutdownSignal::install()
    {
        if ( PosixShutdownSignalInternal::s_bInstalled.exchange( true ) ) // 첫 호출 하나만 설치한다
            return true;
        // 인터럽트 수는 설치 한 번마다 센다. 앞 설치에서 받은 SIGINT 가 남으면 다시 건 뒤의 첫 SIGINT 가 둘째로 세어져 `_exit(130)` 한다.
        PosixShutdownSignalInternal::s_interruptCount.store( 0, std::memory_order_relaxed );
        struct sigaction action{};
        action.sa_handler = &PosixShutdownSignalInternal::onSignal;
        sigemptyset( &action.sa_mask );
        action.sa_flags       = SA_RESTART;
        size_t installedCount = 0;
        while ( installedCount < SW_COUNT_OF( PosixShutdownSignalInternal::kArrHandledSignal ) &&
                sigaction( PosixShutdownSignalInternal::kArrHandledSignal[installedCount], &action, &PosixShutdownSignalInternal::s_arrPreviousAction[installedCount] ) == 0 )
        {
            ++installedCount;
        }

        struct sigaction ignore{};
        ignore.sa_handler = SIG_IGN;
        sigemptyset( &ignore.sa_mask );
        if ( installedCount == SW_COUNT_OF( PosixShutdownSignalInternal::kArrHandledSignal ) &&
             sigaction( SIGPIPE, &ignore, &PosixShutdownSignalInternal::s_previousPipeAction ) == 0 )
            return true;

        // 하나라도 못 걸면 건 것을 되돌리고 설치 전으로 둔다(Windows 판과 같은 계약). 설치됨으로 남기면 다음 호출이 걸리지 않은 처리기를 성공으로 알린다.
        for ( size_t index = 0; index < installedCount; ++index )
        {
            (void)sigaction( PosixShutdownSignalInternal::kArrHandledSignal[index], &PosixShutdownSignalInternal::s_arrPreviousAction[index], nullptr );
        }
        PosixShutdownSignalInternal::s_bInstalled.store( false );
        return false;
    }

    void ShutdownSignal::uninstall()
    {
        if ( PosixShutdownSignalInternal::s_bInstalled.exchange( false ) == false )
            return;
        for ( size_t index = 0; index < SW_COUNT_OF( PosixShutdownSignalInternal::kArrHandledSignal ); ++index )
        {
            (void)sigaction( PosixShutdownSignalInternal::kArrHandledSignal[index], &PosixShutdownSignalInternal::s_arrPreviousAction[index], nullptr );
        }
        (void)sigaction( SIGPIPE, &PosixShutdownSignalInternal::s_previousPipeAction, nullptr );
    }

    void ShutdownSignal::notifyShutdownComplete()
    {
    }

    void ShutdownSignal::setServiceMode( [[maybe_unused]] bool bServiceMode )
    {
    }

    ShutdownSignalAction ShutdownSignal::decideSignal( int32 signalNumber, uint32 earlierInterruptCount )
    {
        if ( signalNumber == SIGINT && earlierInterruptCount >= 1 )
            return ShutdownSignalAction{ ShutdownCause::None, true, false };
        const ShutdownCause cause = signalNumber == SIGTERM ? ShutdownCause::Terminate : ( signalNumber == SIGHUP ? ShutdownCause::Hangup : ShutdownCause::Interrupt );
        return ShutdownSignalAction{ cause, false, false }; // 신호 처리기 안에서는 기다리지 않는다(async-signal-safe 만)
    }
} // namespace sw

#endif
