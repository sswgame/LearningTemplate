#include "pch.h"

#include "Core/Concurrency/atomic.h"

#include "Foundation/Process/ShutdownSignal.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"

namespace sw
{
    namespace
    {
        struct WindowsShutdownSignalInternal
        {
            /** @brief 창 닫기에 OS 가 주는 시간(약 5 초)보다 짧게 기다린다 — 넘기면 OS 가 정리 도중에 프로세스를 끝낸다. */
            static constexpr DWORD kCloseWaitMilliseconds = 4500;

            static inline atomic<bool>   s_bInstalled{ false };
            static inline atomic<uint32> s_serviceMode{ 0 };
            static inline atomic<uint32> s_interruptCount{ 0 };

            /** @brief 종료 완료 사건 — 첫 호출이 만든다. 함수 안 정적 변수라 여러 스레드가 동시에 처음 불러도 한 번만 만든다(실패하면 nullptr). */
            static HANDLE completeEvent()
            {
                static const HANDLE s_hComplete = CreateEventW( nullptr, TRUE, FALSE, nullptr );
                return s_hComplete;
            }

            static void waitForShutdownComplete()
            {
                const HANDLE hComplete = completeEvent();
                if ( hComplete != nullptr )
                    (void)WaitForSingleObject( hComplete, kCloseWaitMilliseconds );
            }

            /** @brief 콘솔 제어 처리기 — OS 가 새 스레드에서 부른다. TRUE 를 돌려주면 다음 처리기(기본 = 즉시 종료)로 넘기지 않는다. */
            static BOOL WINAPI onConsoleControl( DWORD controlType )
            {
                const bool                 bInterrupt = controlType == CTRL_C_EVENT || controlType == CTRL_BREAK_EVENT;
                const uint32               earlier    = bInterrupt ? s_interruptCount.fetch_add( 1, std::memory_order_relaxed ) : 0u;
                const ShutdownSignalAction action =
                    ShutdownSignal::decideConsoleControl( static_cast<uint32>( controlType ), earlier, s_serviceMode.load( std::memory_order_relaxed ) != 0 );
                if ( action._bPassToDefault || action._cause == ShutdownCause::None )
                    return FALSE;
                ShutdownSignal::request( action._cause );
                if ( action._bWaitForCompletion )
                    waitForShutdownComplete();
                return TRUE;
            }
        };
    } // namespace

    bool ShutdownSignal::install()
    {
        // 교환으로 "내가 설치할 차례" 를 한 스레드만 얻는다 — 두 스레드가 동시에 부르면 같은 처리기가 두 번 걸려 첫 Ctrl+C 가 둘째 호출로 세어진다.
        if ( WindowsShutdownSignalInternal::s_bInstalled.exchange( true, std::memory_order_acq_rel ) )
            return true;
        // 인터럽트 수는 설치 한 번마다 센다. 앞 설치에서 받은 Ctrl+C 가 남으면 다시 건 뒤의 첫 Ctrl+C 가 둘째로 세어져 바로 끝난다.
        WindowsShutdownSignalInternal::s_interruptCount.store( 0, std::memory_order_relaxed );
        // 완료 사건을 먼저 만든다. 처리기만 걸고 false 를 돌려주면 설치됨으로 남아 다음 호출이 true 가 된다.
        const bool bInstalled = WindowsShutdownSignalInternal::completeEvent() != nullptr && SetConsoleCtrlHandler( &WindowsShutdownSignalInternal::onConsoleControl, TRUE ) != FALSE;
        if ( bInstalled == false )
            WindowsShutdownSignalInternal::s_bInstalled.store( false, std::memory_order_release );
        return bInstalled;
    }

    void ShutdownSignal::uninstall()
    {
        if ( WindowsShutdownSignalInternal::s_bInstalled.exchange( false, std::memory_order_acq_rel ) )
            (void)SetConsoleCtrlHandler( &WindowsShutdownSignalInternal::onConsoleControl, FALSE );
        // 사건 핸들은 프로세스 끝까지 둔다 — 처리기 스레드가 아직 기다리고 있을 수 있다.
    }

    void ShutdownSignal::notifyShutdownComplete()
    {
        const HANDLE hComplete = WindowsShutdownSignalInternal::completeEvent();
        if ( hComplete != nullptr )
            (void)SetEvent( hComplete );
    }

    void ShutdownSignal::setServiceMode( bool bServiceMode )
    {
        WindowsShutdownSignalInternal::s_serviceMode.store( bServiceMode ? 1u : 0u, std::memory_order_relaxed );
    }

    ShutdownSignalAction ShutdownSignal::decideConsoleControl( uint32 controlType, uint32 earlierInterruptCount, bool bServiceMode )
    {
        switch ( controlType )
        {
            case CTRL_C_EVENT:
            case CTRL_BREAK_EVENT:
            {
                if ( earlierInterruptCount >= 1 )
                    return ShutdownSignalAction{ ShutdownCause::None, true, false };
                return ShutdownSignalAction{ ShutdownCause::Interrupt, false, false };
            }
            case CTRL_CLOSE_EVENT:
            {
                return ShutdownSignalAction{ ShutdownCause::ConsoleClose, false, true };
            }
            case CTRL_LOGOFF_EVENT:
            {
                if ( bServiceMode )
                    return ShutdownSignalAction{ ShutdownCause::None, true, false }; // 서비스는 사용자가 로그오프해도 돈다
                return ShutdownSignalAction{ ShutdownCause::SystemShutdown, false, true };
            }
            case CTRL_SHUTDOWN_EVENT:
            {
                return ShutdownSignalAction{ ShutdownCause::SystemShutdown, false, true };
            }
            default:
            {
                return ShutdownSignalAction{ ShutdownCause::None, true, false };
            }
        }
    }
} // namespace sw

#endif
