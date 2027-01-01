#include "pch.h"

#include "Core/Time/WallClock.h"

#include "Core/Time/DateTime.h"

#include <chrono>
#include <ctime>

namespace sw
{
    namespace
    {
        constexpr int64 kCalendarYearBase = 1900; ///< `tm_year` 는 1900 년부터 센다
    } // namespace

    UnixMilliseconds WallClock::nowUnixMilliseconds() noexcept
    {
        const std::chrono::system_clock::duration sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
        return UnixMilliseconds{ static_cast<int64>( std::chrono::duration_cast<std::chrono::milliseconds>( sinceEpoch ).count() ) };
    }

    bool WallClock::toLocalCalendar( int64 unixSeconds, DateTime& outCalendar ) noexcept
    {
        // 재진입 가능한 변형만 쓴다 — `localtime` 은 프로세스에 하나뿐인 정적 버퍼에 쓴다(TSan 이 로그 스레드 사이 레이스로 잡았다).
        const std::time_t timeSeconds = static_cast<std::time_t>( unixSeconds );
        std::tm           calendar{};
#if defined( SW_PLATFORM_WINDOWS )
        const bool bConverted = localtime_s( &calendar, &timeSeconds ) == 0;
#elif defined( SW_PLATFORM_POSIX )
        const bool bConverted = localtime_r( &timeSeconds, &calendar ) != nullptr;
#else
    #error "Unsupported platform"
#endif
        if ( bConverted == false )
        {
            outCalendar = DateTime{
                CalendarDate{ 0, 0, 0 },
                0, 0, 0
            }; // 기본값(1970-01-01)으로 두면 진짜 시각과 가려지지 않는다
            return false;
        }
        outCalendar = DateTime{
            CalendarDate{ calendar.tm_year + kCalendarYearBase, calendar.tm_mon + 1, calendar.tm_mday },
            calendar.tm_hour, calendar.tm_min, calendar.tm_sec
        };
        return true;
    }

    DateTime WallClock::getLocalCalendarNow() noexcept
    {
        DateTime calendar{};
        (void)toLocalCalendar( nowUnixMilliseconds().toSeconds(), calendar );
        return calendar;
    }
} // namespace sw
