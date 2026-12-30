#include "pch.h"

#include "Engine/Text/Localization/TimeZoneInfo.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct TimeZoneInfoInternal
        {
            static constexpr int32 kLongMonthLastDay     = 31; ///< 3 월 · 10 월의 마지막 날
            static constexpr int32 kDaylightStartMonth   = 3;  ///< 미국 · 유럽 모두 3 월에 시작한다
            static constexpr int32 kEuropeEndMonth       = 10; ///< 유럽은 10 월 마지막 일요일에 끝난다
            static constexpr int32 kUnitedStatesEndMonth = 11; ///< 미국은 11 월 첫 일요일에 끝난다
            static constexpr int32 kDaylightShiftMinutes = 60;

            /** @brief 일 수의 요일입니다(0 이 일요일). 1970-01-01 은 목요일입니다. */
            static int32 computeWeekday( int64 days )
            {
                const int64 weekday = ( days + 4 ) % 7;
                return static_cast<int32>( weekday < 0 ? weekday + 7 : weekday );
            }

            /** @brief 그 달의 @p ordinal 번째(1 부터) 일요일의 일 수입니다. */
            static int64 computeNthSunday( int32 year, int32 month, int32 ordinal )
            {
                const int64 firstOfMonth = CalendarDate{ year, month, 1 }.toUnixDays();
                const int32 untilSunday  = ( 7 - computeWeekday( firstOfMonth ) ) % 7;
                return firstOfMonth + untilSunday + static_cast<int64>( ordinal - 1 ) * 7;
            }

            /** @brief 그 달 마지막 일요일의 일 수입니다(3 월과 10 월은 31 일까지 있다). */
            static int64 computeLastSunday( int32 year, int32 month )
            {
                const int64 lastOfMonth = CalendarDate{ year, month, kLongMonthLastDay }.toUnixDays();
                return lastOfMonth - computeWeekday( lastOfMonth );
            }

            /** @brief 그 UTC 시각이 일광 절약 시간 안인지입니다. */
            static bool isDaylightSavingTime( int64 unixSeconds, const TimeZoneInfo& zone )
            {
                if ( zone._daylightRule == DaylightRule::None )
                    return false;
                const int64 standardSeconds = static_cast<int64>( zone._standardOffsetMinutes ) * constant::time::kSecondsPerMinute;
                const int32 year            = static_cast<int32>( CalendarDate::fromUnixDays( MathUtil::floorDivide( unixSeconds + standardSeconds, constant::time::kSecondsPerDay ) )._year );
                int64       startSeconds{ 0 };
                int64       endSeconds{ 0 };
                if ( zone._daylightRule == DaylightRule::UnitedStates )
                {
                    const int64 daylightSeconds = standardSeconds + kDaylightShiftMinutes * constant::time::kSecondsPerMinute;
                    startSeconds                = computeNthSunday( year, kDaylightStartMonth, 2 ) * constant::time::kSecondsPerDay + 2 * constant::time::kSecondsPerHour - standardSeconds;
                    endSeconds                  = computeNthSunday( year, kUnitedStatesEndMonth, 1 ) * constant::time::kSecondsPerDay + 2 * constant::time::kSecondsPerHour - daylightSeconds;
                }
                else
                {
                    startSeconds = computeLastSunday( year, kDaylightStartMonth ) * constant::time::kSecondsPerDay + constant::time::kSecondsPerHour;
                    endSeconds   = computeLastSunday( year, kEuropeEndMonth ) * constant::time::kSecondsPerDay + constant::time::kSecondsPerHour;
                }
                return startSeconds <= unixSeconds && unixSeconds < endSeconds;
            }
        };
    } // namespace

    void TimeZoneTable::validate( ValidationContext& context ) const
    {
        for ( size_t index = 0; index < _listZone.size(); ++index )
        {
            const string& name = _listZone[index]._name;
            if ( name.empty() )
                context.addError( "TimeZoneTable.EmptyName", "[Localization] Time zone #%# has an empty name", index );
            else if ( findZone( name ) != &_listZone[index] )
                context.addError( "TimeZoneTable.DuplicateName", "[Localization] Time zone '%#' is listed twice", name.c_str() );
        }
        if ( findZone( "UTC" ) == nullptr )
            context.addError( "TimeZoneTable.MissingUTC", "[Localization] Time zone table has no 'UTC' row" );
    }

    const TimeZoneInfo* TimeZoneTable::findZone( string_view zoneName ) const
    {
        return VectorUtil::findBy<&TimeZoneInfo::_name>( _listZone, zoneName );
    }

    int32 TimeZoneInfo::computeOffsetMinutes( int64 unixSeconds, const TimeZoneInfo& zone )
    {
        const int32 daylightMinutes = TimeZoneInfoInternal::isDaylightSavingTime( unixSeconds, zone ) ? TimeZoneInfoInternal::kDaylightShiftMinutes : 0;
        return zone._standardOffsetMinutes + daylightMinutes;
    }

    TextDateTime TimeZoneInfo::convertUnixMilliseconds( int64 unixMilliseconds, const TimeZoneInfo& zone )
    {
        const int64 unixSeconds   = MathUtil::floorDivide( unixMilliseconds, constant::time::kMillisecondsPerSecond );
        const int32 offsetMinutes = computeOffsetMinutes( unixSeconds, zone );
        const int64 localSeconds  = unixSeconds + static_cast<int64>( offsetMinutes ) * constant::time::kSecondsPerMinute;
        const int64 days          = MathUtil::floorDivide( localSeconds, constant::time::kSecondsPerDay );
        const int64 secondOfDay   = localSeconds - days * constant::time::kSecondsPerDay;

        const CalendarDate date = CalendarDate::fromUnixDays( days );

        TextDateTime value;
        value._year             = static_cast<int32>( date._year );
        value._month            = static_cast<uint8>( date._month );
        value._day              = static_cast<uint8>( date._day );
        value._hour             = static_cast<uint8>( secondOfDay / constant::time::kSecondsPerHour );
        value._minute           = static_cast<uint8>( secondOfDay % constant::time::kSecondsPerHour / constant::time::kSecondsPerMinute );
        value._second           = static_cast<uint8>( secondOfDay % constant::time::kSecondsPerMinute );
        value._utcOffsetMinutes = static_cast<int16>( offsetMinutes );
        value._bZoned           = true;
        return value;
    }

    int64 TimeZoneInfo::computeUnixSeconds( const TextDateTime& value )
    {
        const int64 days = CalendarDate{ value._year, value._month, value._day }.toUnixDays();
        return days * constant::time::kSecondsPerDay + value._hour * constant::time::kSecondsPerHour +
               value._minute * constant::time::kSecondsPerMinute + value._second;
    }

    string TimeZoneInfo::formatOffset( int32 offsetMinutes, bool bPadded )
    {
        if ( offsetMinutes == 0 )
            return "UTC";
        const int32 magnitude = offsetMinutes < 0 ? -offsetMinutes : offsetMinutes;
        const int32 hours     = magnitude / constant::time::kMinutesPerHour;
        const int32 minutes   = magnitude % constant::time::kMinutesPerHour;
        string      text      = offsetMinutes < 0 ? "UTC-" : "UTC+";
        StringUtil::appendPaddedNumber( text, static_cast<uint64>( hours ), bPadded ? 2u : 1u );
        if ( bPadded || minutes != 0 )
        {
            text.push_back( ':' );
            StringUtil::appendPaddedNumber( text, static_cast<uint64>( minutes ), 2u );
        }
        return text;
    }
} // namespace sw
