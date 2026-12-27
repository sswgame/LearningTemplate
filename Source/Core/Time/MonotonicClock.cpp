#include "pch.h"

#include "Core/Time/MonotonicClock.h"

#include "Core/Time/IClock.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
    #include "Core/Base/Windows/ScopedWindowsHandle.h"
#elif defined( SW_PLATFORM_POSIX )
    #include <time.h>
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        [[maybe_unused]] constexpr int32 kNanosecondsPerTimerTick = 100;
    } // namespace

    MonotonicNanoseconds SystemMonotonicClock::now() const noexcept
    {
        return MonotonicClock::now();
    }

    void SystemMonotonicClock::sleep( Duration duration ) noexcept
    {
        MonotonicClock::sleepUntil( MonotonicClock::now() + duration );
    }

    int64 MonotonicClock::readCounter() noexcept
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
                dueTime.QuadPart = -( remaining / kNanosecondsPerTimerTick ); // 음수 = 상대, 100 ns 단위
                if ( dueTime.QuadPart == 0 )
                    dueTime.QuadPart = -1;
                if ( SetWaitableTimer( hTimer, &dueTime, 0, nullptr, nullptr, FALSE ) != FALSE )
                {
                    (void)WaitForSingleObject( hTimer, INFINITE );
                    continue;
                }
            }
            Sleep( static_cast<DWORD>( ( remaining + constant::time::kNanosecondsPerMillisecond - 1 ) / constant::time::kNanosecondsPerMillisecond ) );
#elif defined( SW_PLATFORM_POSIX )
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
