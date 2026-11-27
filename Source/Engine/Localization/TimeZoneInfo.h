/**
 * @file TimeZoneInfo.h
 * @brief 시간대(IANA 이름)를 UTC 오프셋으로 바꾸고 UTC 유닉스 시각을 그 시간대의 날짜 · 시각으로 바꿉니다.
 * @details tz 데이터베이스를 들이지 않는다. 지원하는 시간대는 시간대 표(`TimeZoneTable`, 기본은 `EngineDefaultAssets::_timeZoneTable`)에 있는 이름뿐이고,
 *          표준 오프셋과 일광 절약 규칙 두 가지(미국 · 유럽 연합)로 계산한다. 과거 규칙 변경(2007 년 이전 미국 등)은 반영하지 않는다.
 *          표는 데이터다 — 언리얼도 ICU 시간대 데이터를 코드가 아니라 `Engine/Content/Internationalization` 에 둔다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Localization/CultureInfo.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /** @brief 일광 절약 시간 규칙입니다. */
    ENUM()
    enum class DaylightRule : uint8
    {
        None = 0,
        UnitedStates, ///< 3 월 둘째 일요일 현지 02:00 ~ 11 월 첫째 일요일 현지 02:00
        Europe        ///< 3 월 마지막 일요일 01:00 UTC ~ 10 월 마지막 일요일 01:00 UTC
    };

    struct TimeZoneTable;

    /**
     * @brief 시간대 한 줄입니다.
     * @code
     *     <TimeZoneInfo _name="Asia/Seoul" _standardOffsetMinutes="540" _daylightRule="None" />
     * @endcode
     */
    REFLECT()
    struct SW_API TimeZoneInfo
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "IANA name (Asia/Seoul)" )
        string _name{};
        PROPERTY( Required, Min = -720, Max = 840, Tooltip = "Minutes from UTC in standard time" )
        int16 _standardOffsetMinutes{ 0 };
        PROPERTY( Required, Tooltip = "Daylight saving rule (None, UnitedStates, Europe)" )
        DaylightRule _daylightRule{ DaylightRule::None };

        // UTC ↔ 현지 날짜 변환입니다. 상태가 없습니다(시간대는 `TimeZoneTable` 이 찾는다).
        /** @brief UTC 유닉스 시각(초)에서 그 시간대의 UTC 오프셋(분)입니다. 일광 절약 시간 중이면 표준 오프셋에 60 분이 더해집니다. */
        static int32 computeOffsetMinutes( int64 unixSeconds, const TimeZoneInfo& zone );
        /** @brief UTC 유닉스 시각(밀리초)을 그 시간대의 날짜 · 시각으로 바꿉니다. `_bZoned` 와 `_utcOffsetMinutes` 가 채워집니다. */
        static TextDateTime convertUnixMilliseconds( int64 unixMilliseconds, const TimeZoneInfo& zone );
        /** @brief 날짜 · 시각(오프셋은 무시)을 UTC 로 보고 유닉스 시각(초)으로 바꿉니다. */
        static int64 computeUnixSeconds( const TextDateTime& value );
        /** @brief `UTC`, `UTC+9`, `UTC+5:30` 모양의 오프셋 글입니다. @p bPadded 면 `UTC+09:00` 입니다. */
        static string formatOffset( int32 offsetMinutes, bool bPadded );
    };

    /** @brief 시간대 표 한 벌입니다(`engine/localization/timezones.xml`). 이름은 비지 않고 겹치지 않으며 `UTC` 가 있어야 합니다. */
    REFLECT()
    struct SW_API TimeZoneTable
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Time zones this build can convert to" )
        vector<TimeZoneInfo> _listZone;

        /** @brief 에셋 경로의 XML 을 읽고 검사합니다. 실패하면(파일 없음, 모르는 키, 빠진 칸, 검사 실패) 오류를 남기고 false 이며 표는 비어 있습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 이름의 시간대입니다(대소문자 구분, 없으면 nullptr). */
        const TimeZoneInfo* findZone( string_view zoneName ) const;

        /** @brief 이름이 비지 않고 겹치지 않는지, UTC 가 있는지 봅니다. 어긋나면 @p context 에 오류를 적습니다(로더의 검사). */
        void validate( ValidationContext& context ) const;
    };
} // namespace sw
