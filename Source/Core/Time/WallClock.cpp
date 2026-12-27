#include "pch.h"

#include "Core/Time/WallClock.h"

#include <chrono>
#include <ctime>

namespace sw
{
    namespace
    {
        struct WallClockInternal
        {
            static constexpr int32 kCalendarYearBase = 1900; ///< `tm_year` 는 1900 년부터 센다

            static constexpr uint32 kYearDigitCount  = 4;
            static constexpr uint32 kFieldDigitCount = 2; ///< 월 · 일 · 시 · 분 · 초
            static constexpr uint32 kDecimalBase     = 10;

            /**
             * @brief @p separator(널이면 건너뜀)와 @p value 의 낮은 @p digitCount 자리를 0 을 채워 @p pOut 의 @p inoutLength 자리에 잇습니다.
             * @details 음수는 0 으로 본다(바꾸지 못한 달력은 0 날짜다). 자릿수가 정해져 있어 글 길이는 값과 상관없이 같다 — 받는 배열 형식이 그 길이를 정한다.
             */
            static void appendField( utf8* pOut, size_t& inoutLength, utf8 separator, int32 value, uint32 digitCount ) noexcept
            {
                if ( separator != '\0' )
                    pOut[inoutLength++] = separator;
                uint32 remaining = value < 0 ? 0u : static_cast<uint32>( value );
                for ( uint32 index = digitCount; index > 0; --index )
                {
                    pOut[inoutLength + index - 1] = static_cast<utf8>( '0' + remaining % kDecimalBase );
                    remaining /= kDecimalBase;
                }
                inoutLength += digitCount;
            }

            /** @brief 날짜 칸 사이에 @p dateSeparator, 날짜와 시각 사이에 @p middle, 시각 칸 사이에 @p timeSeparator 를 두고 널로 끝냅니다. */
            static void writeCalendar( utf8* pOut, const LocalCalendarTime& calendar, utf8 dateSeparator, utf8 middle, utf8 timeSeparator ) noexcept
            {
                size_t length = 0;
                appendField( pOut, length, '\0', calendar._year, kYearDigitCount );
                appendField( pOut, length, dateSeparator, calendar._month, kFieldDigitCount );
                appendField( pOut, length, dateSeparator, calendar._day, kFieldDigitCount );
                appendField( pOut, length, middle, calendar._hour, kFieldDigitCount );
                appendField( pOut, length, timeSeparator, calendar._minute, kFieldDigitCount );
                appendField( pOut, length, timeSeparator, calendar._second, kFieldDigitCount );
                pOut[length] = '\0';
            }
        };
    } // namespace

    void LocalCalendarTime::writeFileNameText( utf8 ( &outText )[kFileNameTextLength + 1] ) const noexcept
    {
        WallClockInternal::writeCalendar( outText, *this, '\0', '-', '\0' );
    }

    void LocalCalendarTime::writeDisplayText( utf8 ( &outText )[kDisplayTextLength + 1] ) const noexcept
    {
        WallClockInternal::writeCalendar( outText, *this, '-', ' ', ':' );
    }

    UnixMilliseconds WallClock::nowUnixMilliseconds() noexcept
    {
        const std::chrono::system_clock::duration sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
        return UnixMilliseconds{ static_cast<int64>( std::chrono::duration_cast<std::chrono::milliseconds>( sinceEpoch ).count() ) };
    }

    bool WallClock::toLocalCalendar( int64 unixSeconds, LocalCalendarTime& outCalendar ) noexcept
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
            return false;
        outCalendar._year   = calendar.tm_year + WallClockInternal::kCalendarYearBase;
        outCalendar._month  = calendar.tm_mon + 1;
        outCalendar._day    = calendar.tm_mday;
        outCalendar._hour   = calendar.tm_hour;
        outCalendar._minute = calendar.tm_min;
        outCalendar._second = calendar.tm_sec;
        return true;
    }

    LocalCalendarTime WallClock::getLocalCalendarNow() noexcept
    {
        LocalCalendarTime calendar{};
        (void)toLocalCalendar( nowUnixMilliseconds().toSeconds(), calendar );
        return calendar;
    }
} // namespace sw
