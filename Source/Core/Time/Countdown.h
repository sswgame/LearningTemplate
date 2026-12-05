/**
 * @file Countdown.h
 * @brief 게임 시간 값 타입을 정의합니다.
 * @details 끝나면 알리는 남은 시간(`Countdown`)과, 초당 비율을 정수 발생으로 바꾸는 누적기(`RateAccumulator`)가 있다.
 *          남은 시간 누적은 게임 시간 float 초다(`TimeSeconds` 와 같은 까닭: 배율이 곱해지고 상태 바이트가 음수 늦음까지 그대로 적는다).
 *          거는 시한 길이(`start` · `restart` · `extendTo` · `updateRepeat` 의 간격)는 `Duration` 으로 받는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    /**
     * @struct Countdown
     * @brief 쿨다운, 지속 시간, 반복 간격 하나를 나타냅니다. `tick` 이 시간을 흘리고, 끝난 스텝에 true 를 반환합니다.
     * @details 끝난 스텝에는 0 을 지나친 시간(늦음)이 음수로 남고, 다음 `tick` 이 0 으로 지운다.
     *          연사, 스폰, 생각 간격처럼 반복하는 쪽은 끝난 스텝 안에서 `restart` 로 다시 시작해 그 늦음을 다음 간격에서 뺀다.
     *          그래야 발생 빈도가 프레임률과 고정 스텝 크기에 상관없이 설계값(1 / 간격)이 된다.
     *          다음 간격으로 넘기는 시간은 한 간격까지이다. 스텝이 간격보다 길면 스텝마다 한 번으로 떨어지고, 멈춘 프레임 뒤에 몰아서 내지 않는다.
     *          CS 는 한 틱 안의 늦음만 이어 주고, Lyra 도 발사는 프레임당 한 번이다.
     *          끝난 스텝에 다시 걸지 않으면(쉬는 중) 늦음은 사라진다. 쉰 시간을 다음 발로 이어 주지 않는다.
     *          상태 바이트는 `_remaining` 을 그대로 적는다. 음수 늦음까지 담아야 되감기와 재시뮬레이션이 같은 발생 시각을 낸다.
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
    struct Countdown
    {
        float32 _remaining{ 0.0f }; /**< 남은 시간(s). 음수는 이번 걸음에 끝난 뒤 지난 시간(늦음) — 다음 `tick` 이 0 으로 지운다 */

        constexpr Countdown() = default;
        constexpr explicit Countdown( Duration duration )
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
         * @brief 게임 시간 @p deltaTime 만큼 흘립니다. 남아 있던 시간이 이번에 0 이하가 됐으면 true 이며, 끝난 스텝에 한 번만 true 입니다.
         * @details 이미 끝나 있었으면 늦음을 지우고 false 를 반환한다. 0 이하면(일시정지, 0 스텝) 아무것도 하지 않는다.
         *          받는 시간은 게임 시간뿐이다(고정 스텝 하나는 게임 시간으로 넓어진다) — 실제 시간 · 맨 float 는 컴파일되지 않는다(결함 이력 모양 1).
         */
        constexpr bool update( GameSeconds deltaTime ) { return tickSeconds( deltaTime.count() ); }
        /**
         * @brief 반복 간격 하나를 한 스텝 돌립니다.
         * @details 흘린 뒤 @p bWant(누르고 있음, 사정거리 안)이고 끝나 있으면 `restart( interval )` 하고 true 를 반환한다. 이번 스텝에 한 번만 true 이다.
         *          손으로 `x -= dt; if ( want && x <= 0 ) x = interval;` 을 쓰면 지나친 시간을 버려서 빈도가 스텝 크기에 매인다.
         *          0.1 초 스텝에 0.25 초 간격이면 0.3 초마다 발생한다.
         */
        constexpr bool updateRepeat( GameSeconds deltaTime, Duration interval, bool bWant ) { return repeatSeconds( deltaTime.count(), toRemaining( interval ), bWant ); }
        /**
         * @brief 반복 간격 하나를 한 스텝 돌리고, 이번 스텝에 끝난 간격 수를 @p maxCount 까지 반환합니다. 밀린 횟수만큼 한 스텝에 몰아 냅니다.
         * @details `updateRepeat` 는 스텝마다 한 번까지다. 스폰 풀처럼 긴 스텝에서도 빈도(1 / 간격)를 지켜야 하는 쪽이 쓴다.
         *          언리얼 `FTimerManager` 의 반복 타이머도 밀린 호출 수만큼 부른다(`bMaxOncePerFrame` 을 켜면 한 번).
         *          @p maxCount 를 넘는 밀림은 버려서 멈춘 프레임 뒤에 쏟아지지 않는다. 끝난 뒤 남은 시간은 0 이상이며, 0 이면 다음 스텝에 바로 끝난다.
         *          쉬던 상태(0)에서 부르면 첫 스텝에 끝나므로, 첫 발생을 한 간격 뒤로 두려면 `start` 로 건다.
         */
        constexpr int32 updateRepeatCount( GameSeconds deltaTime, Duration interval, int32 maxCount )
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
        /** @brief 남은 시간(0 이상)입니다. 화면 표시와 비율 계산에 씁니다. */
        constexpr float32 getRemaining() const { return _remaining > 0.0f ? _remaining : 0.0f; }

    private:
        /** @brief 시한 길이를 남은 시간 칸의 float 초로 바꿉니다. */
        static constexpr float32 toRemaining( Duration duration ) { return duration.toSecondsFloat32(); }

        /** @brief `restart` 의 몸통입니다. */
        constexpr void restartSeconds( float32 startRemaining )
        {
            const float32 lateness = _remaining < 0.0f ? ( _remaining > -startRemaining ? _remaining : -startRemaining ) : 0.0f;
            _remaining             = startRemaining + lateness;
        }

        /** @brief `update` 의 몸통 — 시계를 가린 뒤의 초입니다. */
        constexpr bool tickSeconds( float32 deltaTime )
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
        constexpr bool repeatSeconds( float32 deltaTime, float32 startRemaining, bool bWant )
        {
            (void)tickSeconds( deltaTime ); // 끝난 걸음인지는 아래 isActive 로 본다. 원하지 않는 걸음에도 시간은 흐른다.
            if ( bWant == false || isActive() )
                return false;
            restartSeconds( startRemaining );
            return true;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct RealCountdown
     * @brief 실제 시간(`RealSeconds`)으로 흐르는 `Countdown` 입니다. 입력 장치 · UI 처럼 정지 · 배율과 상관없이 도는 반복 간격과 시한에 씁니다.
     * @details 동작은 `Countdown` 과 같고 받는 시계만 다르다. 그래서 한 칸에 게임 시간과 실제 시간을 섞어 흘릴 수 없다.
     *          템플릿으로 합치지 않은 까닭은 `Countdown` 이름이 상태 코덱(`StateIO::value`)과 반사 스키마에 박혀 있기 때문이다.
     *          화면 · 장치 쪽 값이라 상태 바이트에 싣지 않는다.
     */
    struct RealCountdown
    {
        constexpr void    start( Duration duration ) { _countdown.start( duration ); }
        constexpr void    clear() { _countdown.clear(); }
        constexpr bool    update( RealSeconds deltaTime ) { return _countdown.update( GameSeconds{ deltaTime.count() } ); }
        constexpr bool    updateRepeat( RealSeconds deltaTime, Duration interval, bool bWant ) { return _countdown.updateRepeat( GameSeconds{ deltaTime.count() }, interval, bWant ); }
        constexpr bool    isActive() const { return _countdown.isActive(); }
        constexpr float32 getRemaining() const { return _countdown.getRemaining(); }

    private:
        Countdown _countdown{};
    };
} // namespace sw

namespace sw
{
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
        float32 _fraction{ 0.0f }; /**< 아직 정수가 되지 않은 몫 */

        constexpr RateAccumulator() = default;

        /** @brief @p amount(비율 × 시간)를 쌓습니다. */
        constexpr void add( float32 amount ) { _fraction += amount; }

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
            const int32 whole = static_cast<int32>( _fraction );
            _fraction -= static_cast<float32>( whole );
            return whole;
        }

        constexpr void    reset() { _fraction = 0.0f; }
        constexpr float32 getFraction() const { return _fraction; }
    };
} // namespace sw
