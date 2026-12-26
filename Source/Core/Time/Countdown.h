/**
 * @file Countdown.h
 * @brief 시간 값 타입을 정의합니다.
 * @details 끝나면 알리는 남은 시간(`CountdownT<TClockTag>`, 별칭 `Countdown` · `RealCountdown`)과, 초당 비율을 정수 발생으로 바꾸는 누적기(`RateAccumulator`)가 있다.
 *          남은 시간 누적은 float 초다(`TimeSeconds` 와 같은 까닭: 배율이 곱해지고 상태 바이트가 음수 늦음까지 그대로 적는다).
 *          거는 시한 길이(`start` · `restart` · `extendTo` · `updateRepeat` 의 간격)는 `Duration` 으로 받는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    /**
     * @struct CountdownT
     * @brief 시계 @p TClockTag 로 흐르는 쿨다운, 지속 시간, 반복 간격 하나를 나타냅니다. `update` 가 시간을 흘리고, 끝난 스텝에 true 를 반환합니다.
     * @details 끝난 스텝에는 0 을 지나친 시간(늦음)이 음수로 남고, 다음 `update` 가 0 으로 지운다.
     *          연사, 스폰, 생각 간격처럼 반복하는 쪽은 끝난 스텝 안에서 `restart` 로 다시 시작해 그 늦음을 다음 간격에서 뺀다.
     *          그래야 발생 빈도가 프레임률과 고정 스텝 크기에 상관없이 설계값(1 / 간격)이 된다.
     *          다음 간격으로 넘기는 시간은 한 간격까지이다. 스텝이 간격보다 길면 스텝마다 한 번으로 떨어지고, 멈춘 프레임 뒤에 몰아서 내지 않는다.
     *          CS 는 한 틱 안의 늦음만 이어 주고, Lyra 도 발사는 프레임당 한 번이다.
     *          끝난 스텝에 다시 걸지 않으면(쉬는 중) 늦음은 사라진다. 쉰 시간을 다음 발로 이어 주지 않는다.
     *          받는 시계는 형식이 정한다. 한 칸에 게임 시간과 실제 시간을 섞어 흘릴 수 없다(언리얼 `FTimerManager` 는 월드 타이머와 실제 시간 타이머를 관리자로 가른다).
     *          상태 바이트는 게임 시간 판(`Countdown`)의 `_remaining` 을 그대로 적는다. 음수 늦음까지 담아야 되감기와 재시뮬레이션이 같은 발생 시각을 낸다.
     *          시한의 전체 길이는 들지 않는다. 길이는 정의(카탈로그 · 규칙)가 가진 사실이라 상태에 다시 적으면 두 곳이 어긋난다 — 비율은 `getProgress( total )` 로 낸다.
     * @code
     *     _fireCooldown.update( deltaTime );
     *     if ( _fireCooldown.isActive() == false && bTriggerHeld )
     *     {
     *         fire();
     *         _fireCooldown.restart( _fireInterval ); // 늦음을 다음 간격으로 넘긴다
     *     }
     *     if ( _stun.update( deltaTime ) )
     *         pushEvent( StunEnded );                  // 끝난 스텝에 한 번
     * @endcode
     */
    template <typename TClockTag>
    struct CountdownT
    {
        /** @brief 이 남은 시간이 받는 시간 길이입니다. 게임 시간 판은 고정 스텝 하나(`StepSeconds`)도 받는다(게임 시간으로 넓어진다). */
        using Seconds = TimeSeconds<TClockTag>;

        float32 _remaining{ 0.0f }; /**< 남은 시간(s). 음수는 이번 걸음에 끝난 뒤 지난 시간(늦음) — 다음 `update` 가 0 으로 지운다 */

        constexpr CountdownT() = default;
        constexpr explicit CountdownT( Duration duration )
            : _remaining{ toRemaining( duration ) }
        {
        }

        /** @brief 새로 겁니다. 늦음을 잇지 않으며, 맞은 뒤의 무적, 기절, 첫 발에 씁니다. */
        constexpr void start( Duration duration ) { _remaining = toRemaining( duration ); }

        /**
         * @brief 반복 간격으로 다시 시작합니다. 이번 스텝에 끝나며 지나친 시간을 @p interval 에서 빼며, 한 간격까지만 뺍니다. 아직 남아 있거나 쉬던 중이면 `start` 와 같습니다.
         * @details 결과는 늘 0 이상이라 한 번 걸면 한 번만 끝난다. 스텝이 간격보다 길어도 몰아서 내지 않는다.
         */
        constexpr void restart( Duration interval ) { restartSeconds( toRemaining( interval ) ); }

        /** @brief 남은 시간을 @p duration 까지 늘립니다. 이미 더 길게 남았으면 그대로이며, 무적이나 부스트가 겹칠 때 씁니다. */
        constexpr void extendTo( Duration duration )
        {
            const float32 seconds = toRemaining( duration );
            if ( _remaining < seconds )
                _remaining = seconds;
        }

        /** @brief 끕니다. 남은 시간과 늦음이 모두 0 이 됩니다. */
        constexpr void clear() { _remaining = 0.0f; }

        /**
         * @brief @p deltaTime 만큼 흘립니다. 남아 있던 시간이 이번에 0 이하가 됐으면 true 이며, 끝난 스텝에 한 번만 true 입니다.
         * @details 이미 끝나 있었으면 늦음을 지우고 false 를 반환한다. 0 이하면(일시정지, 0 스텝) 아무것도 하지 않는다.
         *          다른 시계의 길이와 맨 float 는 컴파일되지 않는다(결함 이력 모양 1).
         */
        constexpr bool update( Seconds deltaTime ) { return updateSeconds( deltaTime.count() ); }
        /**
         * @brief 반복 간격 하나를 한 스텝 돌립니다.
         * @details 흘린 뒤 @p bWant(누르고 있음, 사정거리 안)이고 끝나 있으면 `restart( interval )` 하고 true 를 반환한다. 이번 스텝에 한 번만 true 이다.
         *          손으로 `x -= dt; if ( want && x <= 0 ) x = interval;` 을 쓰면 지나친 시간을 버려서 빈도가 스텝 크기에 매인다.
         *          0.1 초 스텝에 0.25 초 간격이면 0.3 초마다 발생한다.
         */
        constexpr bool updateRepeat( Seconds deltaTime, Duration interval, bool bWant ) { return updateRepeatSeconds( deltaTime.count(), toRemaining( interval ), bWant ); }
        /**
         * @brief 반복 간격 하나를 한 스텝 돌리고, 이번 스텝에 끝난 간격 수를 @p maxCount 까지 반환합니다. 밀린 횟수만큼 한 스텝에 몰아 냅니다.
         * @details `updateRepeat` 는 스텝마다 한 번까지다. 스폰 풀처럼 긴 스텝에서도 빈도(1 / 간격)를 지켜야 하는 쪽이 쓴다.
         *          언리얼 `FTimerManager` 의 반복 타이머도 밀린 호출 수만큼 부른다(`bMaxOncePerFrame` 을 켜면 한 번).
         *          @p maxCount 를 넘는 밀림은 버려서 멈춘 프레임 뒤에 쏟아지지 않는다. 끝난 뒤 남은 시간은 0 이상이며, 0 이면 다음 스텝에 바로 끝난다.
         *          쉬던 상태(0)에서 부르면 첫 스텝에 끝나므로, 첫 발생을 한 간격 뒤로 두려면 `start` 로 건다.
         */
        constexpr int32 updateRepeatCount( Seconds deltaTime, Duration interval, int32 maxCount )
        {
            const float32 seconds = toRemaining( interval );
            if ( deltaTime.count() <= 0.0f || seconds <= 0.0f )
                return 0;
            _remaining  = ( _remaining > 0.0f ? _remaining : 0.0f ) - deltaTime.count();
            int32 count = 0;
            while ( count < maxCount && _remaining <= 0.0f )
            {
                _remaining += seconds;
                ++count;
            }
            if ( _remaining < 0.0f )
                _remaining = 0.0f;
            return count;
        }

        /** @brief 아직 남아 있으면(쿨다운 중이거나 지속 중이면) true 입니다. */
        constexpr bool isActive() const { return _remaining > 0.0f; }
        /** @brief 남은 시간(0 이상)입니다. 화면 표시에 씁니다. */
        constexpr float32 getRemaining() const { return _remaining > 0.0f ? _remaining : 0.0f; }
        /**
         * @brief 전체 길이 @p total 가운데 지난 비율(0..1)입니다. 막 걸었으면 0, 끝났으면 1 이고, `extendTo` 로 @p total 보다 길게 남으면 0 입니다(건설 · 생산 진행 막대).
         * @details 언리얼 `FTimerManager::GetTimerElapsed` / `GetTimerRate` 자리다. 0 이하 길이는 나눌 수 없어 멈춘다.
         */
        constexpr float32 getProgress( Duration total ) const
        {
            const float32 totalSeconds = toRemaining( total );
            if ( totalSeconds <= 0.0f )
                internal::TimeCheckUtil::reportOutOfRange( "Countdown", "getProgress needs a positive total duration" );
            const float32 progress = 1.0f - getRemaining() / totalSeconds;
            return progress > 0.0f ? progress : 0.0f;
        }

    private:
        /** @brief 시한 길이를 남은 시간 칸의 float 초로 바꿉니다. */
        static constexpr float32 toRemaining( Duration duration ) { return duration.toSecondsFloat32(); }

        /** @brief `restart` 의 몸통입니다. */
        constexpr void restartSeconds( float32 startRemaining )
        {
            const float32 lateness = _remaining < 0.0f ? ( _remaining > -startRemaining ? _remaining : -startRemaining ) : 0.0f;
            _remaining             = startRemaining + lateness;
        }

        /** @brief `update` 의 몸통입니다. */
        constexpr bool updateSeconds( float32 deltaTime )
        {
            if ( deltaTime <= 0.0f )
                return false;
            if ( _remaining > 0.0f )
            {
                _remaining -= deltaTime;
                return _remaining <= 0.0f;
            }
            _remaining = 0.0f;
            return false;
        }
        /** @brief `updateRepeat` 의 몸통입니다. */
        constexpr bool updateRepeatSeconds( float32 deltaTime, float32 startRemaining, bool bWant )
        {
            (void)updateSeconds( deltaTime ); // 끝난 걸음인지는 아래 isActive 로 본다. 원하지 않는 걸음에도 시간은 흐른다.
            if ( bWant == false || isActive() )
                return false;
            restartSeconds( startRemaining );
            return true;
        }
    };

    /** @brief 게임 시간(`GameSeconds`)으로 흐르는 남은 시간입니다. 상태 코덱(`StateIO::value`)과 반사 스키마가 이 이름을 씁니다. */
    using Countdown = CountdownT<GameClockTag>;
    /** @brief 실제 시간(`RealSeconds`)으로 흐르는 남은 시간입니다. 입력 장치 · UI 처럼 정지 · 배율과 상관없이 도는 간격에 쓰고, 화면 · 장치 쪽 값이라 상태 바이트에 싣지 않습니다. */
    using RealCountdown = CountdownT<RealClockTag>;

    // 복제 배치 생성기는 남은 시간 칸을 칸 자리의 float32 하나로 싣는다(`LayoutTypeAnalyzer::classifyLayoutType`). 멤버를 더하면 그 인코딩이 틀린다.
    static_assert( sizeof( Countdown ) == sizeof( float32 ) && std::is_standard_layout_v<Countdown>, "a countdown is one float at offset 0" );

    /**
     * @struct RateAccumulator
     * @brief 초당(또는 스텝당) 분수 비율을 쌓아 정수 발생으로 바꿉니다.
     * @details 손님 도착이나 분당 운영비처럼 한 스텝에 1 보다 작은 양이 쌓이는 곳에 쓴다. 거리 · 시간을 단위 길이로 나눠 쌓으면 걸음 수 · 생산 주기 수도 센다
     *          (`add( walked / stepLength )` — 단위 길이로 빼는 손 고리는 큰 세이브 값에서 끝나지 않는다).
     *          남은 분수는 다음 스텝으로 넘어가므로, 긴 시간 동안의 합은 프레임률과 스텝 크기에 상관없이 비율 × 시간과 같다.
     *          상태 코덱(`StateIO::value`)은 0 이상 1 미만이 아닌 값(NaN 포함)을 거절한다.
     * @code
     *     _arrival.add( arrivalPerSecond * deltaTime );
     *     while ( _arrival.takeOne() )
     *         admitGuest();
     * @endcode
     */
    struct RateAccumulator
    {
        /** @brief 쌓인 몫의 절댓값 상한(2^24)입니다. 이보다 크면 float32 에서 1 을 빼도 값이 바뀌지 않아 `while ( takeOne() )` 이 끝나지 않는다. */
        static constexpr float32 kMaxFraction = 16777216.0f;

        float32 _fraction{ 0.0f }; /**< 아직 정수가 되지 않은 몫 */

        constexpr RateAccumulator() = default;

        /**
         * @brief @p amount(비율 × 시간)를 쌓습니다. NaN · 무한이거나 합이 ±`kMaxFraction` 을 넘으면 멈춥니다.
         * @details NaN 은 쌓인 몫을 영영 NaN 으로 만들고, 상한 밖은 `takeOne` 이 값을 못 줄이며 유한한 두 값의 합이 무한이 될 수도 있다(`StepCount::advance` 와 같은 규칙).
         */
        constexpr void add( float32 amount )
        {
            if ( MathUtil::isFinite( amount ) == false )
                internal::TimeCheckUtil::reportOutOfRange( "Countdown", "RateAccumulator::add needs a finite amount" );
            const float32 sum = _fraction + amount;
            if ( ( -kMaxFraction <= sum && sum <= kMaxFraction ) == false )
                internal::TimeCheckUtil::reportOutOfRange( "Countdown", "RateAccumulator::add went past 2^24 - takeOne could no longer subtract one" );
            _fraction = sum;
        }

        /** @brief 쌓인 양이 1 이상이면 하나를 빼고 true 를 반환합니다. */
        constexpr bool takeOne()
        {
            if ( _fraction < 1.0f )
                return false;
            _fraction -= 1.0f;
            return true;
        }

        /** @brief 쌓인 양의 정수 부분을 모두 빼서 반환합니다. 음수는 0 쪽으로 자릅니다. */
        constexpr int32 takeWhole()
        {
            // 0 쪽 자르기가 계약이라 반올림하는 `roundToIntClamped` 를 쓰지 않는다. `add` 가 몫을 ±2^24 안에 두어 int32 변환이 정의된다.
            const int32 whole = static_cast<int32>( _fraction );
            _fraction -= static_cast<float32>( whole );
            return whole;
        }

        constexpr void    reset() { _fraction = 0.0f; }
        constexpr float32 getFraction() const { return _fraction; }
    };
} // namespace sw
