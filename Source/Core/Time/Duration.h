/**
 * @file Duration.h
 * @brief 시간 길이 하나를 정수 나노초로 드는 값 형식(`Duration`)입니다. 인자 · 칸의 단위를 이름 접미(…Ms · …Ns · …Seconds)로 고르지 않고 형식이 든다.
 * @details 언리얼 `FTimespan`(int64 100 ns 틱)과 `std::chrono::nanoseconds`(int64 ns)를 따랐다. 크기는 int64 하나이고 모든 연산이 인라인 constexpr 이다.
 *          단위 생성(`fromNanoseconds` · `fromMicroseconds` · `fromMilliseconds` · `fromSeconds` · `fromHours` · `fromDays`)은 정수면 곱하기만 하고 실수면 가장 가까운 나노초로 반올림한다(0.5 ms 가 0 이 되지 않는다).
 *          단위 생성은 범위를 보지 않는다(코드 안 상수용). 바깥 데이터의 수는 범위를 보는 `fromKeyUnit`(단위는 부르는 쪽이 적는다)으로 바꾼다.
 *          시각(시계의 한 점)은 `TimePoint`(`IClock::now` 가 돌려준다)이고 이 형식은 둘의 차이 · 시한 길이다.
 *          조건 변수(Concurrency 층)도 길이를 받으므로 이 파일만 바닥 층이다(`Config/Build/Layers/CoreLayers.toml` 의 `[sublayer]`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include <chrono>
#include <type_traits>

namespace sw
{
    /**
     * @class Duration
     * @brief 부호 있는 시간 길이(정수 나노초)입니다. 같은 형식끼리 더하고 빼고 견주며, 정수 배를 곱하고 나눌 수 있습니다.
     */
    class SW_API Duration
    {
    public:
        constexpr Duration() noexcept = default;

        /** @brief 0 길이입니다. */
        static constexpr Duration zero() noexcept { return Duration{}; }

        /** @brief 나노초 @p nanoseconds 입니다. 실수는 가장 가까운 나노초로 반올림합니다(아래 단위 생성 모두 같다). */
        template <typename TNumber>
        static constexpr Duration fromNanoseconds( TNumber nanoseconds ) noexcept
        {
            return fromUnits( nanoseconds, 1 );
        }
        /** @brief 마이크로초 @p microseconds 입니다. */
        template <typename TNumber>
        static constexpr Duration fromMicroseconds( TNumber microseconds ) noexcept
        {
            return fromUnits( microseconds, constant::time::kNanosecondsPerMicrosecond );
        }
        /** @brief 밀리초 @p milliseconds 입니다. */
        template <typename TNumber>
        static constexpr Duration fromMilliseconds( TNumber milliseconds ) noexcept
        {
            return fromUnits( milliseconds, constant::time::kNanosecondsPerMillisecond );
        }
        /** @brief 초 @p seconds 입니다. 정수는 그대로 곱하고, 실수는 약 104 일(2^53 ns)까지 나노초 하나 안으로 맞습니다. */
        template <typename TNumber>
        static constexpr Duration fromSeconds( TNumber seconds ) noexcept
        {
            return fromUnits( seconds, constant::time::kNanosecondsPerSecond );
        }
        /** @brief 시간 @p hours 입니다(언리얼 `FTimespan::FromHours`). */
        template <typename TNumber>
        static constexpr Duration fromHours( TNumber hours ) noexcept
        {
            return fromUnits( hours, constant::time::kNanosecondsPerSecond * constant::time::kSecondsPerHour );
        }
        /** @brief 일 @p days 입니다(언리얼 `FTimespan::FromDays`). 하루는 86400 초로 센다(윤초 · 일광 절약 시간을 보지 않는다). */
        template <typename TNumber>
        static constexpr Duration fromDays( TNumber days ) noexcept
        {
            return fromUnits( days, constant::time::kNanosecondsPerSecond * constant::time::kSecondsPerDay );
        }

        /**
         * @brief 한 단위가 @p nanosecondsPerUnit 나노초인 수 @p value 의 길이입니다. 바깥 데이터(설정 · 글 · 와이어 · 명령줄)의 수를 길이로 바꾸는 경계는 모두 이것을 쓴다.
         * @details `fromSeconds` 같은 단위 생성은 코드 안 상수용이라 값을 거절하지 않는다(정수 곱은 int64 를 넘으면 감기고, 실수는 끝값으로 묶인다). 정수는 나눗셈으로 정확히 보고, 실수는 곱을 견준다.
         *          단위는 부르는 쪽이 적는다. 리플렉션 칸은 `PROPERTY( Units = … )` 로 선언한 단위다(`PropertyInfo::getDurationKeyUnit`). 키 이름에서 단위를 짐작하지 않는다.
         * @return 단위가 0 이하이거나 값이 유한하지 않거나 int64 나노초 범위를 넘으면 false(@p outDuration 은 그대로). 부르는 쪽이 오류로 멈춘다.
         */
        template <typename TNumber>
        [[nodiscard]] static constexpr bool fromKeyUnit( TNumber value, int64 nanosecondsPerUnit, Duration& outDuration ) noexcept
        {
            if ( nanosecondsPerUnit <= 0 )
                return false;
            bool bInRange = false;
            if constexpr ( std::is_integral_v<TNumber> )
            {
                constexpr int64 kMaxNanoseconds = static_cast<int64>( ~uint64{ 0 } >> 1 );
                const int64     maxUnits        = kMaxNanoseconds / nanosecondsPerUnit;
                if constexpr ( std::is_signed_v<TNumber> )
                    bInRange = static_cast<int64>( value ) <= maxUnits && static_cast<int64>( value ) >= -maxUnits;
                else
                    bInRange = static_cast<uint64>( value ) <= static_cast<uint64>( maxUnits );
            }
            else
            {
                bInRange = isFloatNanosecondsInRange( static_cast<float64>( value ) * static_cast<float64>( nanosecondsPerUnit ) );
            }
            if ( bInRange == false )
                return false;
            outDuration = fromUnits( value, nanosecondsPerUnit );
            return true;
        }

        /** @brief 이 길이를 한 단위가 @p nanosecondsPerUnit 나노초인 수로 셉니다. `fromKeyUnit` 의 짝이고 단위는 0 보다 커야 한다. */
        [[nodiscard]] constexpr float64 toKeyUnit( int64 nanosecondsPerUnit ) const noexcept { return static_cast<float64>( _nanoseconds ) / static_cast<float64>( nanosecondsPerUnit ); }

        /** @brief 나노초입니다. */
        [[nodiscard]] constexpr int64 toNanoseconds() const noexcept { return _nanoseconds; }
        /** @brief 마이크로초입니다(0 쪽으로 버린다). */
        [[nodiscard]] constexpr int64 toMicroseconds() const noexcept { return _nanoseconds / constant::time::kNanosecondsPerMicrosecond; }
        /** @brief 밀리초입니다(0 쪽으로 버린다). */
        [[nodiscard]] constexpr int64 toMilliseconds() const noexcept { return _nanoseconds / constant::time::kNanosecondsPerMillisecond; }
        /**
         * @brief OS 대기(poll · futex · 이벤트)의 밀리초 칸에 넘길 값입니다. 1 ms 아래 나머지는 올림하고 [0, 2^31-1] 로 자른다.
         * @details 버리면 기한 전에 깨어 한 번 더 돌고, int32 로 그냥 바꾸면 2^31 ms 위가 음수(poll 의 "시한 없음")가 된다. 0 이하 길이는 0 이다.
         */
        [[nodiscard]] constexpr int32 toWaitMilliseconds() const noexcept
        {
            constexpr int64 kMaxWaitMilliseconds = 0x7fffffff;
            if ( _nanoseconds <= 0 )
                return 0;
            const int64 milliseconds = ( _nanoseconds - 1 ) / constant::time::kNanosecondsPerMillisecond + 1;
            return static_cast<int32>( milliseconds < kMaxWaitMilliseconds ? milliseconds : kMaxWaitMilliseconds );
        }
        /** @brief `condition_variable::wait_for` 에 넘길 std 길이입니다(`toWaitMilliseconds` 와 같이 올림하고 자른다 — 0 이하는 0). */
        [[nodiscard]] constexpr std::chrono::milliseconds toWaitChrono() const noexcept { return std::chrono::milliseconds{ toWaitMilliseconds() }; }
        /** @brief 초(실수)입니다. 경과 · 지연을 초로 내는 곳(히스토그램 · 프로파일)이 씁니다. */
        [[nodiscard]] constexpr float64 toSeconds() const noexcept { return static_cast<float64>( _nanoseconds ) / static_cast<float64>( constant::time::kNanosecondsPerSecond ); }
        /** @brief 초를 float32 로 낸 값입니다. 매 프레임 float 계산과 견주는 자리용이고 긴 길이는 `toSeconds` 를 쓴다. */
        [[nodiscard]] constexpr float32 toSecondsFloat32() const noexcept { return static_cast<float32>( toSeconds() ); }

        /** @brief 실수 배율을 곱한 길이입니다(가장 가까운 나노초로 반올림). 정수 `operator*` 와 겹치지 않게 이름을 따로 둔다(`d * 2` 가 모호해진다). */
        [[nodiscard]] constexpr Duration scaledBy( float64 factor ) const noexcept { return fromUnits( static_cast<float64>( _nanoseconds ) * factor, 1 ); }

        /**
         * @brief 이 길이(누적 시간)를 @p period 주기로 접은 [0, 주기) 길이입니다. 셰이더 상수처럼 float 칸으로 보내는 시간의 정밀도 손실(감사 C-12)을 막는다.
         * @details float32 초는 10 시간에 한 눈금이 3.9 ms 라 시간으로 도는 애니메이션이 끊긴다. 주기 안의 값만 보내면 눈금은 주기가 정한다(3600 초면 0.24 ms).
         *          대가는 주기마다 한 번 시간이 0 으로 돌아가는 것이다. Godot 의 `rendering/limits/time/time_rollover_secs`(기본 3600)와 같은 자리이고,
         *          언리얼 · 유니티는 접지 않고 float 을 그대로 보낸다(긴 실행에서 같은 손실이 난다). 나머지는 정수 나노초로 셈해 바닥 층에서 `fmod` 없이 낸다.
         *          @p period 는 0 보다 커야 한다. 주기 설정(`EngineConfig::_shaderTimeRollover`)의 `Min` 이 로드에서 막는다. 셰이더 칸에는 결과의 `toSecondsFloat32` 를 싣는다.
         */
        [[nodiscard]] constexpr Duration wrap( Duration period ) const noexcept
        {
            SW_ASSERT( period._nanoseconds > 0 );
            const int64 remainder = _nanoseconds % period._nanoseconds;
            return Duration{ remainder < 0 ? remainder + period._nanoseconds : remainder };
        }

        // 합 · 차 · 곱은 범위를 보지 않는다(int64 나노초는 약 292 년, 넘으면 부호 있는 넘침이다). 코드 안 상수와 시계 경과에만 쓰고, 바깥 데이터의 수는 범위를 보는
        // `fromKeyUnit` 으로 받는다. 핫 경로(프레임 시간 · 시한 계산)라 포화 검사를 넣지 않는다.
        friend constexpr Duration operator+( Duration left, Duration right ) noexcept { return Duration{ left._nanoseconds + right._nanoseconds }; }
        friend constexpr Duration operator-( Duration left, Duration right ) noexcept { return Duration{ left._nanoseconds - right._nanoseconds }; }
        friend constexpr Duration operator-( Duration value ) noexcept { return Duration{ -value._nanoseconds }; }
        friend constexpr Duration operator*( Duration value, int64 scale ) noexcept { return Duration{ value._nanoseconds * scale }; }
        friend constexpr Duration operator*( int64 scale, Duration value ) noexcept { return Duration{ value._nanoseconds * scale }; }
        friend constexpr Duration operator/( Duration value, int64 divisor ) noexcept
        {
            SW_ASSERT( divisor != 0 );
            return Duration{ value._nanoseconds / divisor };
        }
        constexpr Duration& operator+=( Duration other ) noexcept
        {
            _nanoseconds += other._nanoseconds;
            return *this;
        }
        constexpr Duration& operator-=( Duration other ) noexcept
        {
            _nanoseconds -= other._nanoseconds;
            return *this;
        }
        friend constexpr bool operator==( Duration left, Duration right ) noexcept { return left._nanoseconds == right._nanoseconds; }
        friend constexpr bool operator!=( Duration left, Duration right ) noexcept { return left._nanoseconds != right._nanoseconds; }
        friend constexpr bool operator<( Duration left, Duration right ) noexcept { return left._nanoseconds < right._nanoseconds; }
        friend constexpr bool operator<=( Duration left, Duration right ) noexcept { return left._nanoseconds <= right._nanoseconds; }
        friend constexpr bool operator>( Duration left, Duration right ) noexcept { return left._nanoseconds > right._nanoseconds; }
        friend constexpr bool operator>=( Duration left, Duration right ) noexcept { return left._nanoseconds >= right._nanoseconds; }

    private:
        constexpr explicit Duration( int64 nanoseconds ) noexcept
            : _nanoseconds{ nanoseconds }
        {
        }

        /**
         * @brief @p value 단위(한 단위가 @p nanosecondsPerUnit 나노초)의 길이입니다. 정수는 곱하기만 하고 실수는 반올림한다.
         * @details 버리면 0.3 초가 299999999 ns 가 되고(0.3 * 1e9 의 float64 값이 그 아래다) 0.5 ms 를 정수로 받으면 0 이 된다.
         *          범위 밖 실수는 int64 끝값 가까이로 묶고 NaN 은 0 이다. 그대로 바꾸면 미정의 변환인데, 콘솔 변수(`gv_uiTooltipDelay` …)를 이 길로 바꾸는 자리가 여럿이었다.
         *          값을 거절해야 하는 바깥 글은 `fromKeyUnit` 을 쓴다.
         */
        template <typename TNumber>
        static constexpr Duration fromUnits( TNumber value, int64 nanosecondsPerUnit ) noexcept
        {
            static_assert( std::is_arithmetic_v<TNumber> && std::is_same_v<TNumber, bool> == false, "a duration is made from a number" );
            if constexpr ( std::is_integral_v<TNumber> )
            {
                return Duration{ static_cast<int64>( value ) * nanosecondsPerUnit };
            }
            else
            {
                constexpr int64 kLimit      = static_cast<int64>( kFloatNanosecondLimit );
                const float64   nanoseconds = static_cast<float64>( value ) * static_cast<float64>( nanosecondsPerUnit );
                if ( isFloatNanosecondsInRange( nanoseconds ) == false ) // NaN 은 0 이다
                    return Duration{ nanoseconds >= kFloatNanosecondLimit ? kLimit : ( nanoseconds <= -kFloatNanosecondLimit ? -kLimit : 0 ) };
                return Duration{ static_cast<int64>( nanoseconds >= 0.0 ? nanoseconds + 0.5 : nanoseconds - 0.5 ) };
            }
        }

    private:
        /** @brief 실수 나노초의 끝입니다. int64 최댓값(약 9.22e18) 아래라 바꾸는 순간 넘치지 않는다. */
        static constexpr float64 kFloatNanosecondLimit = 9.2e18;

        /** @brief 실수 나노초가 int64 로 바꿀 수 있는 범위 안인가입니다. NaN 은 비교가 모두 거짓이라 false 다. */
        [[nodiscard]] static constexpr bool isFloatNanosecondsInRange( const float64 count ) noexcept { return -kFloatNanosecondLimit < count && count < kFloatNanosecondLimit; }

        int64 _nanoseconds{ 0 };
    };

    static_assert( sizeof( Duration ) == sizeof( int64 ), "a duration is one int64" );
    static_assert( std::is_trivially_copyable_v<Duration>, "a duration passes in a register" );
} // namespace sw
