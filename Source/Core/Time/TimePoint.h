/**
 * @file TimePoint.h
 * @brief 시각의 종류를 형식으로 나눕니다 — 유닉스 시각(`UnixMilliseconds`, 1970-01-01 UTC 기준)과 단조 시각(`MonotonicMilliseconds`, 기준점 없음).
 * @details 둘 다 정수 밀리초를 싸지만 시계 태그가 달라 서로 바뀌지 않는다. 서명 토큰의 `iat` · `exp`, 인증서 유효 기간처럼 바깥 세계와 견주는 자리는 `UnixMilliseconds` 만 받아
 *          단조 시각(`IClock`)을 넣으면 컴파일이 안 된다. 정수에서 만들 때는 명시적 생성자만 있어 "이 정수가 유닉스 시각이다" 를 그 자리에 적게 한다.
 *          (구글 영수증 제공자가 단조 시각을 JWT `iat` 로 보내던 결함이 이 모양이다.) 같은 폴더의 `TimeSeconds<TTag>` 와 같은 틀이고, `std::chrono::time_point<Clock>` 자리다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/CalendarDate.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePointFwd.h"

#include <limits>
#include <type_traits>

namespace sw
{
    /**
     * @class TimePoint
     * @brief 시계 @p TClockTag 의 시각(정수 틱, 한 틱이 @p kTickNanoseconds 나노초)입니다. 같은 시계 · 같은 틱끼리만 비교하고, 길이를 더해 시한을 만들며, 둘의 차이는 `Duration` 이다.
     * @details `std::chrono::time_point<Clock, Duration>` 처럼 시계와 해상도를 함께 형식에 든다. 바깥 시각(JWT · 서버 루프)은 밀리초, 시계 계약(`IClock::now`)은 나노초다.
     */
    template <typename TClockTag, int64 kTickNanoseconds>
    class TimePoint
    {
    public:
        /** @brief 틱 수의 형식입니다. 리플렉션 · 레이아웃 스키마가 이 형식의 칸 하나로 싣는다(`LayoutFieldDesc::getLayoutScalarType`). */
        using TickCount = int64;

        /** @brief 시계의 기준점(틱 0)입니다. 칸 · 맵 값의 기본값이다(`std::chrono::time_point` 의 기본 생성과 같다). */
        constexpr TimePoint() noexcept = default;
        constexpr explicit TimePoint( int64 count ) noexcept
            : _count{ count }
        {
        }

        constexpr int64 count() const noexcept { return _count; }

        /**
         * @brief 가장 이른 · 가장 늦은 시각입니다(`std::chrono::time_point::min` · `max`). "아직 없다" · "기한 없음" 표지로 쓴다.
         * @details 산술이 끝에서 포화하므로 `now - min()` 은 가장 긴 길이가 되어 "아주 오래전" 으로 견줘진다.
         */
        static constexpr TimePoint min() noexcept { return TimePoint{ std::numeric_limits<int64>::min() }; }
        static constexpr TimePoint max() noexcept { return TimePoint{ std::numeric_limits<int64>::max() }; }

        /** @brief 초로 내림한 값입니다(JWT 의 `iat` · `exp`, 인증서 검증 시각). 1970 앞의 음수도 내린다(-1 ms 는 -1 초). 유닉스 시각에만 있다(단조 시각의 초는 뜻이 없다). */
        template <typename TTag = TClockTag, std::enable_if_t<std::is_same_v<TTag, UnixClockTag>, int> = 0>
        constexpr int64 toSeconds() const noexcept
        {
            return MathUtil::floorDivide( _count, constant::time::kMillisecondsPerSecond );
        }

        /** @brief 밀리초로 자른 단조 시각입니다. 나노초 단조 시각(`MonotonicNanoseconds`)에만 있다. */
        template <typename TTag = TClockTag, std::enable_if_t<std::is_same_v<TTag, MonotonicClockTag> && kTickNanoseconds == 1, int> = 0>
        constexpr MonotonicMilliseconds toMilliseconds() const noexcept
        {
            return MonotonicMilliseconds{ _count / constant::time::kNanosecondsPerMillisecond };
        }

        /** @brief 이 시각이 기간 [@p start, @p end) 안이면 true 입니다. @p end 가 기준점(0)이면 끝이 열려 있다(판매 · 점검 · 공지 기간의 데이터 규약). 유닉스 시각에만 있다. */
        template <typename TTag = TClockTag, std::enable_if_t<std::is_same_v<TTag, UnixClockTag>, int> = 0>
        constexpr bool isWithinPeriod( TimePoint start, TimePoint end ) const noexcept
        {
            return start <= *this && ( end == TimePoint{} || *this < end );
        }

        friend constexpr bool operator==( TimePoint left, TimePoint right ) noexcept { return left._count == right._count; }
        friend constexpr bool operator!=( TimePoint left, TimePoint right ) noexcept { return left._count != right._count; }
        friend constexpr bool operator<( TimePoint left, TimePoint right ) noexcept { return left._count < right._count; }
        friend constexpr bool operator<=( TimePoint left, TimePoint right ) noexcept { return left._count <= right._count; }
        friend constexpr bool operator>( TimePoint left, TimePoint right ) noexcept { return left._count > right._count; }
        friend constexpr bool operator>=( TimePoint left, TimePoint right ) noexcept { return left._count >= right._count; }
        /** @brief 길이 @p delta 뒤의 시각입니다. 틱 아래는 버리고, int64 틱 끝을 넘으면 끝에 붙는다(아래 `addTicksSaturating`). */
        friend constexpr TimePoint operator+( TimePoint time, Duration delta ) noexcept { return TimePoint{ addTicksSaturating( time._count, delta.toNanoseconds() / kTickNanoseconds ) }; }
        friend constexpr TimePoint operator-( TimePoint time, Duration delta ) noexcept { return TimePoint{ subtractTicksSaturating( time._count, delta.toNanoseconds() / kTickNanoseconds ) }; }
        // 정수 판은 지운 채 둔다. 정수 밀리초를 더하게 하면 단위가 이름에만 남은 정수 시각이 형식 검사 없이 퍼진다.
        friend TimePoint     operator+( TimePoint time, int64 delta ) = delete;
        friend TimePoint     operator-( TimePoint time, int64 delta ) = delete;
        TimePoint&           operator+=( int64 delta )                = delete;
        constexpr TimePoint& operator+=( Duration delta ) noexcept
        {
            _count = addTicksSaturating( _count, delta.toNanoseconds() / kTickNanoseconds );
            return *this;
        }
        /**
         * @brief 두 시각 사이의 길이입니다. 틱 수로 돌려주면 단위가 이름에만 남아 밀리초 · 나노초를 섞어 빼는 결함이 컴파일된다.
         * @details 차이가 int64 나노초(약 292 년)를 넘으면 그 끝 길이다. 밀리초 시각의 차를 나노초로 곱하면 먼 기한(영구 정지 `kPermanent`)에서 넘쳐 음수가 되던 자리다.
         */
        friend constexpr Duration operator-( TimePoint left, TimePoint right ) noexcept { return Duration::fromNanoseconds( toNanosecondsSaturated( subtractTicksSaturating( left._count, right._count ) ) ); }

    private:
        static_assert( kTickNanoseconds > 0, "a tick is a positive number of nanoseconds" );

        static constexpr int64 kMaxTicks = std::numeric_limits<int64>::max();
        static constexpr int64 kMinTicks = std::numeric_limits<int64>::min();

        /**
         * @brief 틱 덧셈 · 뺄셈 · 나노초 바꿈은 넘치면 int64 끝에서 멈춘다(포화).
         * @details 최댓값을 "끝없음" 표지로 쓰는 시각(`ServiceSanctionState::kPermanent`)이 더하고 빼도 "아주 먼 시각 · 아주 긴 길이" 로 남아 크기 비교가 맞는다.
         *          언리얼 `FDateTime` 은 범위를 9999 년까지로 막아 넘침을 없앴지만, 이 형식은 와이어 · 저장소의 int64 를 그대로 실으므로 범위를 막지 않고 끝에 붙인다.
         */
        static constexpr int64 addTicksSaturating( int64 left, int64 right ) noexcept
        {
            if ( right > 0 && left > kMaxTicks - right )
                return kMaxTicks;
            if ( right < 0 && left < kMinTicks - right )
                return kMinTicks;
            return left + right;
        }
        static constexpr int64 subtractTicksSaturating( int64 left, int64 right ) noexcept
        {
            if ( right < 0 && left > kMaxTicks + right )
                return kMaxTicks;
            if ( right > 0 && left < kMinTicks + right )
                return kMinTicks;
            return left - right;
        }
        static constexpr int64 toNanosecondsSaturated( int64 ticks ) noexcept
        {
            if constexpr ( kTickNanoseconds == 1 )
            {
                return ticks;
            }
            else
            {
                if ( ticks > kMaxTicks / kTickNanoseconds )
                    return kMaxTicks;
                if ( ticks < kMinTicks / kTickNanoseconds )
                    return kMinTicks;
                return ticks * kTickNanoseconds;
            }
        }

    private:
        int64 _count{ 0 };
    };

    /** @brief @p T 가 시각 형식(`TimePoint`)이면 true 입니다. 내장 타입 표의 글 · 표시 갈래가 씁니다. */
    template <typename T>
    inline constexpr bool kIsTimePoint = false;
    template <typename TClockTag, int64 kTickNanoseconds>
    inline constexpr bool kIsTimePoint<TimePoint<TClockTag, kTickNanoseconds>> = true;

    static_assert( sizeof( UnixMilliseconds ) == sizeof( int64 ) && std::is_trivially_copyable_v<UnixMilliseconds>, "a time point is one int64 tick count" );
    static_assert( std::is_convertible_v<UnixMilliseconds, MonotonicMilliseconds> == false && std::is_convertible_v<MonotonicMilliseconds, UnixMilliseconds> == false,
                   "유닉스 시각과 단조 시각은 서로 바뀌지 않는다" );
    static_assert( std::is_convertible_v<FileTimeMilliseconds, UnixMilliseconds> == false && std::is_convertible_v<UnixMilliseconds, FileTimeMilliseconds> == false,
                   "파일 시각(1601 기원)과 유닉스 시각은 서로 바뀌지 않는다" );
} // namespace sw
