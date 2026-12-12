/**
 * @file Duration.h
 * @brief 시간 길이 하나를 정수 나노초로 드는 값 형식(`Duration`)입니다. 인자 · 칸의 단위를 이름 접미(…Ms · …Ns · …Seconds)로 고르지 않고 형식이 든다.
 * @details 언리얼 `FTimespan`(int64 100 ns 틱)과 `std::chrono::nanoseconds`(int64 ns)를 따랐다. 크기는 int64 하나이고 모든 연산이 인라인 constexpr 이다.
 *          단위 생성(`fromNanoseconds` · `fromMicroseconds` · `fromMilliseconds` · `fromSeconds`)은 정수면 곱하기만 하고 실수면 가장 가까운 나노초로 반올림한다(0.5 ms 가 0 이 되지 않는다).
 *          단위 생성은 범위를 보지 않는다(코드 안 상수용). 바깥 데이터의 수는 범위를 보는 `fromKeyUnit` · `parseKeyUnit`(키 이름의 단위 접미)으로 바꾼다.
 *          시각(시계의 한 점)은 `TimePoint`(`IClock::now` 가 돌려준다)이고 이 형식은 둘의 차이 · 시한 길이다.
 *          스레드 잠들기(`ThreadUtil::sleep`, Concurrency 층)도 받으므로 시계 폴더(Core/Time)가 아니라 바닥 층에 둔다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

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

        /**
         * @brief Config JSON 같은 바깥 글의 숫자 @p value 를 키 이름 @p keyName 의 단위 접미로 읽습니다. 바깥 글에서 시간 길이를 읽는 경계는 이것 하나입니다.
         * @details 접미는 `Nanoseconds` · `Ns`, `Microseconds`, `Milliseconds` · `Ms`, `Seconds` 이고 철자 그대로 견준다. @p keyName 은 글의 철자가 아니라 칸의 정본 이름(리플렉션 칸 이름)을 넘긴다(JSON 키는 대소문자를 무시해 찾으므로 글의 철자는 다를 수 있다). 키 이름은 바꾸지 않는다.
         * @return 접미가 없거나 값이 유한하지 않거나 int64 나노초 범위를 넘으면 false(@p outDuration 은 그대로). 단위를 짐작해 채우지 않는다.
         */
        template <typename TNumber>
        [[nodiscard]] static constexpr bool parseKeyUnit( string_view keyName, TNumber value, Duration& outDuration ) noexcept
        {
            return fromKeyUnit( value, findKeyUnitNanoseconds( keyName ), outDuration );
        }

        /**
         * @brief 한 단위가 @p unitNanoseconds 나노초인 수 @p value 의 길이입니다. 바깥 데이터(설정 · 글 · 와이어 · 명령줄)의 수를 길이로 바꾸는 경계는 모두 이것을 쓴다.
         * @details `fromSeconds` 같은 단위 생성은 코드 안 상수용이라 값을 거절하지 않는다(정수 곱은 int64 를 넘으면 감기고, 실수는 끝값으로 묶인다). 정수는 나눗셈으로 정확히 보고, 실수는 곱을 견준다.
         *          칸의 단위(`PropertyInfo::getDurationKeyUnit`)로 읽는 길도 이것이다.
         * @return 단위가 0 이하이거나 값이 유한하지 않거나 int64 나노초 범위를 넘으면 false(@p outDuration 은 그대로). 부르는 쪽이 오류로 멈춘다.
         */
        template <typename TNumber>
        [[nodiscard]] static constexpr bool fromKeyUnit( TNumber value, int64 unitNanoseconds, Duration& outDuration ) noexcept
        {
            if ( unitNanoseconds <= 0 )
                return false;
            bool bInRange = false;
            if constexpr ( std::is_integral_v<TNumber> )
            {
                constexpr int64 kMaxNanoseconds = static_cast<int64>( ~uint64{ 0 } >> 1 );
                const int64     maxUnits        = kMaxNanoseconds / unitNanoseconds;
                if constexpr ( std::is_signed_v<TNumber> )
                    bInRange = static_cast<int64>( value ) <= maxUnits && static_cast<int64>( value ) >= -maxUnits;
                else
                    bInRange = static_cast<uint64>( value ) <= static_cast<uint64>( maxUnits );
            }
            else
            {
                const float64     nanoseconds = static_cast<float64>( value ) * static_cast<float64>( unitNanoseconds );
                constexpr float64 kLimit      = 9.2e18;                                        // int64 최댓값(약 9.22e18) 아래라 바꾸는 순간 넘치지 않는다
                bInRange                      = -kLimit < nanoseconds && nanoseconds < kLimit; // NaN 은 비교가 모두 거짓이라 여기서 걸러진다
            }
            if ( bInRange == false )
                return false;
            outDuration = fromUnits( value, unitNanoseconds );
            return true;
        }

        /** @brief 이 길이를 한 단위가 @p unitNanoseconds 나노초인 수로 셉니다. `fromKeyUnit` 의 짝이고 단위는 0 보다 커야 한다. */
        [[nodiscard]] constexpr float64 toKeyUnit( int64 unitNanoseconds ) const noexcept { return static_cast<float64>( _nanoseconds ) / static_cast<float64>( unitNanoseconds ); }

        /**
         * @brief 키 이름의 단위 접미가 뜻하는 나노초 수입니다. 모르는 접미는 0 입니다. 긴 철자를 먼저 본다(`Milliseconds` 가 `Seconds` 로 끝난다).
         * @details 접미는 `Nanoseconds` · `Ns`, `Microseconds`, `Milliseconds` · `Ms`, `Seconds` 이고 철자 그대로 견준다. 리플렉션 칸은 등록 때 한 번 부른다(`PropertyInfo`).
         */
        [[nodiscard]] static constexpr int64 findKeyUnitNanoseconds( string_view keyName ) noexcept
        {
            const auto endsWith = [keyName]( string_view suffix )
            { return keyName.size() > suffix.size() && keyName.substr( keyName.size() - suffix.size() ) == suffix; };
            if ( endsWith( "Nanoseconds" ) || endsWith( "Ns" ) )
                return 1;
            if ( endsWith( "Microseconds" ) )
                return constant::time::kNanosecondsPerMicrosecond;
            if ( endsWith( "Milliseconds" ) || endsWith( "Ms" ) )
                return constant::time::kNanosecondsPerMillisecond;
            if ( endsWith( "Seconds" ) )
                return constant::time::kNanosecondsPerSecond;
            return 0;
        }

        /** @brief 나노초입니다. */
        [[nodiscard]] constexpr int64 toNanoseconds() const noexcept { return _nanoseconds; }
        /** @brief 마이크로초입니다(0 쪽으로 버린다). */
        [[nodiscard]] constexpr int64 toMicroseconds() const noexcept { return _nanoseconds / constant::time::kNanosecondsPerMicrosecond; }
        /** @brief 밀리초입니다(0 쪽으로 버린다). */
        [[nodiscard]] constexpr int64 toMilliseconds() const noexcept { return _nanoseconds / constant::time::kNanosecondsPerMillisecond; }
        /** @brief 초(실수)입니다. 경과 · 지연을 초로 내는 곳(히스토그램 · 프로파일)이 씁니다. */
        [[nodiscard]] constexpr float64 toSeconds() const noexcept { return static_cast<float64>( _nanoseconds ) / static_cast<float64>( constant::time::kNanosecondsPerSecond ); }
        /** @brief 초를 float32 로 낸 값입니다. 매 프레임 float 계산과 견주는 자리용이고 긴 길이는 `toSeconds` 를 쓴다. */
        [[nodiscard]] constexpr float32 toSecondsFloat32() const noexcept { return static_cast<float32>( toSeconds() ); }

        /** @brief 실수 배율을 곱한 길이입니다(가장 가까운 나노초로 반올림). 정수 `operator*` 와 겹치지 않게 이름을 따로 둔다(`d * 2` 가 모호해진다). */
        [[nodiscard]] constexpr Duration scaledBy( float64 factor ) const noexcept { return fromUnits( static_cast<float64>( _nanoseconds ) * factor, 1 ); }

        friend constexpr Duration operator+( Duration left, Duration right ) noexcept { return Duration{ left._nanoseconds + right._nanoseconds }; }
        friend constexpr Duration operator-( Duration left, Duration right ) noexcept { return Duration{ left._nanoseconds - right._nanoseconds }; }
        friend constexpr Duration operator-( Duration value ) noexcept { return Duration{ -value._nanoseconds }; }
        friend constexpr Duration operator*( Duration value, int64 scale ) noexcept { return Duration{ value._nanoseconds * scale }; }
        friend constexpr Duration operator*( int64 scale, Duration value ) noexcept { return Duration{ value._nanoseconds * scale }; }
        friend constexpr Duration operator/( Duration value, int64 divisor ) noexcept { return Duration{ value._nanoseconds / divisor }; }
        constexpr Duration&       operator+=( Duration other ) noexcept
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
         * @brief @p value 단위(한 단위가 @p unitNanoseconds 나노초)의 길이입니다. 정수는 곱하기만 하고 실수는 반올림한다.
         * @details 버리면 0.3 초가 299999999 ns 가 되고(0.3 * 1e9 의 float64 값이 그 아래다) 0.5 ms 를 정수로 받으면 0 이 된다.
         *          범위 밖 실수는 int64 끝값 가까이로 묶고 NaN 은 0 이다. 그대로 바꾸면 미정의 변환인데, 콘솔 변수(`gv_uiTooltipDelay` …)를 이 길로 바꾸는 자리가 여럿이었다.
         *          값을 거절해야 하는 바깥 글은 `fromKeyUnit` · `parseKeyUnit` 을 쓴다.
         */
        template <typename TNumber>
        static constexpr Duration fromUnits( TNumber value, int64 unitNanoseconds ) noexcept
        {
            static_assert( std::is_arithmetic_v<TNumber> && std::is_same_v<TNumber, bool> == false, "a duration is made from a number" );
            if constexpr ( std::is_integral_v<TNumber> )
            {
                return Duration{ static_cast<int64>( value ) * unitNanoseconds };
            }
            else
            {
                constexpr float64 kLimit      = 9.2e18; // int64 최댓값(약 9.22e18) 아래라 바꾸는 순간 넘치지 않는다(`fromKeyUnit` 과 같은 끝)
                const float64     nanoseconds = static_cast<float64>( value ) * static_cast<float64>( unitNanoseconds );
                if ( ( -kLimit < nanoseconds && nanoseconds < kLimit ) == false ) // NaN 은 비교가 모두 거짓이라 여기로 온다
                    return Duration{ nanoseconds >= kLimit ? static_cast<int64>( kLimit ) : ( nanoseconds <= -kLimit ? -static_cast<int64>( kLimit ) : 0 ) };
                return Duration{ static_cast<int64>( nanoseconds >= 0.0 ? nanoseconds + 0.5 : nanoseconds - 0.5 ) };
            }
        }

    private:
        int64 _nanoseconds{ 0 };
    };

    static_assert( sizeof( Duration ) == sizeof( int64 ), "a duration is one int64" );
    static_assert( std::is_trivially_copyable_v<Duration>, "a duration passes in a register" );
} // namespace sw
