/**
 * @file TimePoint.h
 * @brief 시각의 종류를 형식으로 나눕니다 — 유닉스 시각(`UnixMilliseconds`, 1970-01-01 UTC 기준)과 단조 시각(`MonotonicMilliseconds`, 기준점 없음).
 * @details 둘 다 정수 밀리초를 싸지만 시계 태그가 달라 서로 바뀌지 않는다. 서명 토큰의 `iat` · `exp`, 인증서 유효 기간처럼 바깥 세계와 견주는 자리는 `UnixMilliseconds` 만 받아
 *          단조 시각(`IClock`)을 넣으면 컴파일이 안 된다. 정수에서 만들 때는 명시적 생성자만 있어 "이 정수가 유닉스 시각이다" 를 그 자리에 적게 한다.
 *          (구글 영수증 제공자가 단조 시각을 JWT `iat` 로 보내던 결함이 이 모양이다.) 같은 폴더의 `TimeSeconds<TTag>` 와 같은 틀이고, `std::chrono::time_point<Clock>` 자리다.
 */
#pragma once
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/TypeAliases.h"

#include <type_traits>

namespace sw
{
    /** @brief 유닉스 시계(UTC) 태그입니다. 서버 루프의 `nowMs` 와 `WallClock` 이 이 시계다. */
    struct UnixClockTag;
    /** @brief 단조 시계 태그입니다. 기준점이 없어 두 시각의 차이나 같은 시계로 만든 만료 시각과의 비교로만 쓴다. */
    struct MonotonicClockTag;

    /**
     * @class TimePoint
     * @brief 시계 @p TClockTag 의 시각(정수 틱, 한 틱이 @p kTickNanoseconds 나노초)입니다. 같은 시계 · 같은 틱끼리만 비교하고, 길이를 더해 시한을 만들며, 둘의 차이는 `Duration` 이다.
     * @details `std::chrono::time_point<Clock, Duration>` 처럼 시계와 해상도를 함께 형식에 든다. 바깥 시각(JWT · 서버 루프)은 밀리초, 시계 계약(`IClock::now`)은 나노초다.
     */
    template <typename TClockTag, int64 kTickNanoseconds>
    class TimePoint
    {
    public:
        /** @brief 시계의 기준점(틱 0)입니다. 칸 · 맵 값의 기본값이다(`std::chrono::time_point` 의 기본 생성과 같다). */
        constexpr TimePoint() noexcept = default;
        constexpr explicit TimePoint( int64 count ) noexcept
            : _count{ count }
        {
        }

        constexpr int64 count() const noexcept { return _count; }

        /** @brief 초로 내림한 값입니다(JWT 의 `iat` · `exp`, 인증서 검증 시각). 유닉스 시각에만 있다(단조 시각의 초는 뜻이 없다). */
        template <typename TTag = TClockTag, std::enable_if_t<std::is_same_v<TTag, UnixClockTag>, int> = 0>
        constexpr int64 toSeconds() const noexcept
        {
            return _count / constant::time::kMillisecondsPerSecond;
        }

        friend constexpr bool      operator==( TimePoint left, TimePoint right ) noexcept { return left._count == right._count; }
        friend constexpr bool      operator!=( TimePoint left, TimePoint right ) noexcept { return left._count != right._count; }
        friend constexpr bool      operator<( TimePoint left, TimePoint right ) noexcept { return left._count < right._count; }
        friend constexpr bool      operator<=( TimePoint left, TimePoint right ) noexcept { return left._count <= right._count; }
        friend constexpr bool      operator>( TimePoint left, TimePoint right ) noexcept { return left._count > right._count; }
        friend constexpr bool      operator>=( TimePoint left, TimePoint right ) noexcept { return left._count >= right._count; }
        friend constexpr TimePoint operator+( TimePoint time, int64 deltaMs ) noexcept { return TimePoint{ time._count + deltaMs }; }
        friend constexpr TimePoint operator-( TimePoint time, int64 deltaMs ) noexcept { return TimePoint{ time._count - deltaMs }; }
        /** @brief 길이 @p delta 뒤의 시각입니다. 틱 아래는 버린다. */
        friend constexpr TimePoint operator+( TimePoint time, Duration delta ) noexcept { return TimePoint{ time._count + delta.toNanoseconds() / kTickNanoseconds }; }
        friend constexpr TimePoint operator-( TimePoint time, Duration delta ) noexcept { return TimePoint{ time._count - delta.toNanoseconds() / kTickNanoseconds }; }
        constexpr TimePoint&       operator+=( int64 deltaMs ) noexcept
        {
            _count += deltaMs;
            return *this;
        }
        constexpr TimePoint& operator+=( Duration delta ) noexcept
        {
            _count += delta.toNanoseconds() / kTickNanoseconds;
            return *this;
        }
        /** @brief 두 시각 사이의 길이입니다. 틱 수로 돌려주면 단위가 이름에만 남아 밀리초 · 나노초를 섞어 빼는 결함이 컴파일된다. */
        friend constexpr Duration operator-( TimePoint left, TimePoint right ) noexcept { return Duration::fromNanoseconds( ( left._count - right._count ) * kTickNanoseconds ); }

    private:
        int64 _count{ 0 };
    };

    /** @brief 유닉스 시각(UTC, 밀리초)입니다. 서버 루프의 `nowMs` 와 `WallClock` 이 이 시각입니다. */
    using UnixMilliseconds = TimePoint<UnixClockTag, constant::time::kNanosecondsPerMillisecond>;
    /** @brief 단조 시각(밀리초)입니다. 기준점이 없어 두 시각의 차이나 같은 시계로 만든 만료 시각과의 비교로만 씁니다. */
    using MonotonicMilliseconds = TimePoint<MonotonicClockTag, constant::time::kNanosecondsPerMillisecond>;
    /** @brief 단조 시각(나노초)입니다. 시계 계약 `IClock::now` 가 돌려준다(`std::chrono::steady_clock::time_point` 자리). */
    using MonotonicNanoseconds = TimePoint<MonotonicClockTag, 1>;

    static_assert( std::is_convertible_v<UnixMilliseconds, MonotonicMilliseconds> == false && std::is_convertible_v<MonotonicMilliseconds, UnixMilliseconds> == false,
                   "유닉스 시각과 단조 시각은 서로 바뀌지 않는다" );
} // namespace sw
