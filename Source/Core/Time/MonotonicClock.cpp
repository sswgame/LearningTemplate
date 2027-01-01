#include "pch.h"

#include "Core/Time/MonotonicClock.h"

#include "Core/Time/Clock.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
    #include "Core/Base/Windows/ScopedWindowsHandle.h"
#elif defined( SW_PLATFORM_POSIX )
    #include <time.h>
#else
    #error "Unsupported platform"
#endif

#if defined( SW_PLATFORM_WEB )
    #include <emscripten/emscripten.h>
    #include <emscripten/threading.h>
#endif

namespace sw
{
    namespace
    {
        [[maybe_unused]] constexpr int32 kNanosecondsPerTimerTick = 100;

        /** @brief OS 카운터의 현재 값입니다(단위는 `getCountsPerSecond`). */
        int64 readCounter()
        {
#if defined( SW_PLATFORM_WINDOWS )
            LARGE_INTEGER counter{};
            QueryPerformanceCounter( &counter );
            return static_cast<int64>( counter.QuadPart );
#elif defined( SW_PLATFORM_POSIX )
            timespec time{};
            clock_gettime( CLOCK_MONOTONIC, &time );
            return static_cast<int64>( time.tv_sec ) * constant::time::kNanosecondsPerSecond + static_cast<int64>( time.tv_nsec );
#else
    #error "Unsupported platform"
#endif
        }
    } // namespace

    MonotonicNanoseconds ClockReference::readRealTime() noexcept
    {
        return MonotonicClock::now();
    }

    int64 MonotonicClock::getCountsPerSecond() noexcept
    {
#if defined( SW_PLATFORM_WINDOWS )
        static const int64 s_countsPerSecond = []
        {
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency( &frequency );
            return static_cast<int64>( frequency.QuadPart );
        }();
        return s_countsPerSecond;
#elif defined( SW_PLATFORM_POSIX )
        return constant::time::kNanosecondsPerSecond; // Linux 는 readCounter 가 이미 나노초다
#else
    #error "Unsupported platform"
#endif
    }

    MonotonicNanoseconds MonotonicClock::now() noexcept
    {
        return MonotonicNanoseconds{ countsToNanoseconds( readCounter(), getCountsPerSecond() ) };
    }

    void MonotonicClock::sleep( Duration duration ) noexcept
    {
        sleepUntil( now() + duration );
    }

    void MonotonicClock::sleepUntil( MonotonicNanoseconds deadline ) noexcept
    {
        for ( ;; )
        {
            const int64 remaining = ( deadline - now() ).toNanoseconds();
            if ( remaining <= 0 )
                return;
#if defined( SW_PLATFORM_WINDOWS )
            // 스레드마다 타이머 하나(만들기 비용을 틱마다 내지 않는다). 스레드가 끝나면 닫혀 작업 풀 · 일회성 스레드마다 핸들이 남지 않는다
            thread_local const ScopedWindowsHandle t_timer{ CreateWaitableTimerExW( nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS ) };
            const HANDLE                           hTimer = t_timer.get();
            if ( hTimer != nullptr )
            {
                LARGE_INTEGER dueTime{};
                const int64   ticks = remaining / kNanosecondsPerTimerTick;
                dueTime.QuadPart    = -( ticks > 0 ? ticks : 1 ); // 음수 = 상대, 100 ns 단위. 한 틱보다 짧으면 한 틱을 기다린다
                if ( SetWaitableTimer( hTimer, &dueTime, 0, nullptr, nullptr, FALSE ) != FALSE )
                {
                    (void)WaitForSingleObject( hTimer, INFINITE );
                    continue;
                }
            }
            Sleep( static_cast<DWORD>( ( remaining + constant::time::kNanosecondsPerMillisecond - 1 ) / constant::time::kNanosecondsPerMillisecond ) );
#elif defined( SW_PLATFORM_POSIX )
    #if defined( SW_PLATFORM_WEB )
            // 브라우저 메인 스레드의 `clock_nanosleep` 은 바쁜 반복이라 이벤트 루프가 돌지 않는다 — WebGPU 완료 · fetch 콜백을 묻고 자는 되풀이가 시한까지 끝나지 않았다.
            // JSPI 로 멈춰 콜백을 돌린다(`main` 의 스택에서만 된다 — DOM 콜백 안에서는 자지 않는다, docs/agents/Platform.md).
            // https://emscripten.org/docs/api_reference/emscripten.h.html#c.emscripten_sleep
            if ( emscripten_is_main_browser_thread() )
            {
                emscripten_sleep( static_cast<uint32>( ( remaining + constant::time::kNanosecondsPerMillisecond - 1 ) / constant::time::kNanosecondsPerMillisecond ) );
                continue;
            }
    #endif
            timespec request{};
            request.tv_sec  = static_cast<time_t>( remaining / constant::time::kNanosecondsPerSecond );
            request.tv_nsec = static_cast<decltype( request.tv_nsec )>( remaining % constant::time::kNanosecondsPerSecond );
            (void)clock_nanosleep( CLOCK_MONOTONIC, 0, &request, nullptr ); // 신호에 깨면 루프가 남은 시간을 다시 측정한다
#else
    #error "Unsupported platform"
#endif
        }
    }
} // namespace sw
