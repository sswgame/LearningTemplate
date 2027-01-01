/**
 * @file DateTime.h
 * @brief 사람이 읽는 달력 값입니다 — 날짜(`CalendarDate`)와 날짜 · 시각(`DateTime`, 언리얼 `FDateTime` · .NET `DateTime`). 유닉스 일 수 · 초와 서로 바꾼다.
 * @details 시간대 · 시계를 모르는 순수 계산이다. 지금 시각은 `WallClock`, 시간대 변환은 `TimeZoneInfo` 가 준다.
 *          날짜 식은 Howard Hinnant 의 days_from_civil · civil_from_days(C++20 `std::chrono::year_month_day` 와 같은 식). 시간대 표 · 스토어 시각 · HTTP 날짜가 같은 식을 각자 적던 것을 모았다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /** @struct CalendarDate @brief 그레고리력 날짜입니다(월 · 일은 1 부터). */
    struct CalendarDate
    {
        int64 _year{ 1970 };
        int32 _month{ 1 };
        int32 _day{ 1 };

        /** @brief 1970-01-01 부터 그 날짜까지의 일 수입니다. 그 달에 없는 날(02-31)은 다음 달로 넘어간 날짜의 일 수다(`isValid` 로 먼저 본다). */
        constexpr int64 toUnixDays() const
        {
            const int64 year         = _year - ( _month <= kMonthBeforeMarch ? 1 : 0 );
            const int64 era          = MathUtil::floorDivide( year, kYearPerEra );
            const int64 yearOfEra    = year - era * kYearPerEra;
            const int64 monthShifted = _month > kMonthBeforeMarch ? _month - kMarch : _month + kMonthPerYear - kMarch;
            const int64 dayOfYear    = ( kDaySlope * monthShifted + kDayBias ) / kDayDivisor + _day - 1;
            const int64 dayOfEra     = yearOfEra * kDayPerYear + yearOfEra / kFourYear - yearOfEra / kHundredYear + dayOfYear;
            return era * kDayPerEra + dayOfEra - kDayToUnixEpoch;
        }

        /** @brief 유닉스 일 수의 날짜입니다. */
        static constexpr CalendarDate fromUnixDays( int64 unixDays )
        {
            const int64  shifted      = unixDays + kDayToUnixEpoch;
            const int64  era          = MathUtil::floorDivide( shifted, kDayPerEra );
            const int64  dayOfEra     = shifted - era * kDayPerEra;
            const int64  yearOfEra    = ( dayOfEra - dayOfEra / kDayPerFourYear + dayOfEra / kDayPerHundredYear - dayOfEra / ( kDayPerEra - 1 ) ) / kDayPerYear;
            const int64  dayOfYear    = dayOfEra - ( kDayPerYear * yearOfEra + yearOfEra / kFourYear - yearOfEra / kHundredYear );
            const int64  monthShifted = ( kDayDivisor * dayOfYear + kDayBias ) / kDaySlope;
            CalendarDate date{};
            date._day   = static_cast<int32>( dayOfYear - ( kDaySlope * monthShifted + kDayBias ) / kDayDivisor + 1 );
            date._month = static_cast<int32>( monthShifted + kMarch <= kMonthPerYear ? monthShifted + kMarch : monthShifted + kMarch - kMonthPerYear );
            date._year  = yearOfEra + era * kYearPerEra + ( date._month <= kMonthBeforeMarch ? 1 : 0 );
            return date;
        }

        /** @brief 그 달에 있는 날짜인지입니다. */
        constexpr bool isValid() const
        {
            const bool bMonthInRange = 1 <= _month && _month <= kMonthPerYear;
            const bool bDayInRange   = 1 <= _day && _day <= kMaxDay;
            if ( bMonthInRange == false || bDayInRange == false )
                return false;
            const CalendarDate echo = fromUnixDays( toUnixDays() );
            return echo._month == _month && echo._day == _day;
        }

    private:
        // 해를 3 월부터 세면 2 월(윤일)이 끝에 온다. 한 주기는 400 년이고, 3 월부터 센 달의 첫날은 (153 · 달 + 2) / 5 다.
        static constexpr int64 kYearPerEra        = 400;
        static constexpr int64 kHundredYear       = 100;
        static constexpr int64 kFourYear          = 4;
        static constexpr int64 kDayPerYear        = 365;
        static constexpr int64 kDayPerFourYear    = 1460;   ///< 윤일을 뺀 4 년의 일 수
        static constexpr int64 kDayPerHundredYear = 36524;  ///< 윤일을 하나 뺀 100 년의 일 수
        static constexpr int64 kDayPerEra         = 146097; ///< 400 년의 일 수
        static constexpr int64 kDayToUnixEpoch    = 719468; ///< 0000-03-01 부터 1970-01-01 까지
        static constexpr int64 kDaySlope          = 153;
        static constexpr int64 kDayBias           = 2;
        static constexpr int64 kDayDivisor        = 5;
        static constexpr int32 kMonthPerYear      = 12;
        static constexpr int32 kMonthBeforeMarch  = 2;
        static constexpr int32 kMarch             = 3;
        static constexpr int32 kMaxDay            = 31;
    };

    /**
     * @struct DateTime
     * @brief 날짜와 하루 안의 시각입니다. 어느 시간대의 값인지는 들지 않는다 — 만든 함수가 정한다(`fromUnixSeconds` 는 UTC, `WallClock::toLocalCalendar` 는 이 기계의 시간대).
     * @details 글 두 꼴(파일 이름 `yyyyMMdd-HHmmss`, 로그 · 보고 `yyyy-MM-dd HH:mm:ss`)도 여기서만 짓는다. Core/Time 은 서식 함수(Core/String)보다 아래라 자릿수를 직접 쓴다.
     */
    struct SW_API DateTime
    {
        CalendarDate _date{};
        int32        _hour{ 0 };
        int32        _minute{ 0 };
        int32        _second{ 0 }; ///< 0 ~ 60. 60 은 윤초다(HTTP · 스토어 시각이 적을 수 있다)

        /** @brief `yyyyMMdd-HHmmss` 의 글자 수입니다(널 제외). */
        static constexpr size_t kFileNameTextLength = 15;
        /** @brief `yyyy-MM-dd HH:mm:ss` 의 글자 수입니다(널 제외). */
        static constexpr size_t kDisplayTextLength = 19;

        /** @brief 이 값을 UTC 로 본 유닉스 시각(초)입니다. 윤초(60)는 다음 분의 0 초와 같다(유닉스 시각에는 윤초가 없다). */
        constexpr int64 toUnixSeconds() const
        {
            return _date.toUnixDays() * constant::time::kSecondsPerDay + _hour * constant::time::kSecondsPerHour + _minute * constant::time::kSecondsPerMinute + _second;
        }

        /** @brief 유닉스 시각(초)의 UTC 날짜 · 시각입니다. 다른 시간대의 값은 그 오프셋을 더한 초를 넘겨 얻는다. */
        static constexpr DateTime fromUnixSeconds( int64 unixSeconds )
        {
            const int64 days        = MathUtil::floorDivide( unixSeconds, constant::time::kSecondsPerDay );
            const int64 secondOfDay = unixSeconds - days * constant::time::kSecondsPerDay;
            return DateTime{ CalendarDate::fromUnixDays( days ), static_cast<int32>( secondOfDay / constant::time::kSecondsPerHour ),
                             static_cast<int32>( secondOfDay % constant::time::kSecondsPerHour / constant::time::kSecondsPerMinute ), static_cast<int32>( secondOfDay % constant::time::kSecondsPerMinute ) };
        }

        /** @brief 달력에 있는 날짜이고 시 · 분 · 초가 범위 안인지입니다(윤초 60 까지). */
        constexpr bool isValid() const
        {
            const bool bHourInRange   = 0 <= _hour && _hour < constant::time::kSecondsPerDay / constant::time::kSecondsPerHour;
            const bool bMinuteInRange = 0 <= _minute && _minute < constant::time::kMinutesPerHour;
            const bool bSecondInRange = 0 <= _second && _second <= constant::time::kSecondsPerMinute;
            return bHourInRange && bMinuteInRange && bSecondInRange && _date.isValid();
        }

        /** @brief 파일 · 폴더 이름의 시각 `yyyyMMdd-HHmmss` 를 널로 끝나게 씁니다(스크린샷 · BugReport · MemorySnapshot). 칸이 자릿수를 넘으면 낮은 자리만 써 길이는 늘 같다. */
        void writeFileNameText( utf8 ( &outText )[kFileNameTextLength + 1] ) const noexcept;
        /** @brief 사람이 읽는 시각 `yyyy-MM-dd HH:mm:ss` 를 널로 끝나게 씁니다(로그 줄 · 자동화 보고). 자릿수 규칙은 `writeFileNameText` 와 같다. */
        void writeDisplayText( utf8 ( &outText )[kDisplayTextLength + 1] ) const noexcept;
    };
} // namespace sw
