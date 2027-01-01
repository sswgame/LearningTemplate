/**
 * @file MonotonicClock.h
 * @brief 엔진의 단조 시계 하나입니다. OS 시계를 읽는 구현은 이것뿐이고 `ClockReference::realTime()` 도 이것을 부릅니다. 경과는 `Stopwatch`(Stopwatch.h)로 잽니다.
 * @details OS 카운터(Windows QPC · Linux `CLOCK_MONOTONIC`)를 읽습니다(언리얼 `FPlatformTime::Seconds` · 유니티 `Time.realtimeSinceStartupAsDouble` 의 자리).
 *          엔진 코드에서 `std::chrono::steady_clock::now()` 를 직접 읽지 말고 이것을 씁니다. 시계가 하나여야 프로파일러 · 로그 ·
 *          기한이 같은 시각을 봅니다. 로거를 include 하지 않는 가벼운 헤더라 동시성 · 컨테이너 헤더에서도 씁니다.
 *          게임 코드(GameFramework · 키트 · 게임)는 이 헤더를 볼 수 없다(TargetLayers.toml 가드) — 게임 시한은 엔진 시계(`DeterministicRunSubsystem::getClock`)나
 *          주입받은 시계(`ClockReference`)로 읽어 테스트 · 결정적 실행이 시각을 고정한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @struct MonotonicClock
     * @brief 단조 시계의 지금 시각입니다. 기준점(0)은 정해져 있지 않으므로 두 시각의 차이로만 씁니다.
     */
    struct SW_API MonotonicClock
    {
        /** @brief 카운터가 1 초에 몇 번 오르는지입니다(프로세스에서 한 번 읽어 둡니다). */
        static int64 getCountsPerSecond() noexcept;

        /** @brief 지금 시각입니다. 두 시각의 차이는 `Duration` 이다(정수 나노초를 돌려주면 단위가 이름에만 남아 밀리초와 섞어 빼도 컴파일된다). */
        static MonotonicNanoseconds now() noexcept;
        /**
         * @brief 이 스레드를 지금부터 @p duration 만큼 재웁니다(언리얼 `FPlatformProcess::Sleep`). `std::this_thread::sleep_for` 는 Windows 에서 타이머 해상도(15.6 ms)에 걸려 1 ms 폴링이 느려진다.
         * @details 기다림은 되도록 이벤트(퓨텍스 · 조건 변수 · 태스크 그룹)로 한다 — 이것은 폴링이 맞는 자리(장치 · 소켓 대기, 회선 흉내 지연, 스핀 뒤 물러나기)만 쓴다.
         */
        static void sleep( Duration duration ) noexcept;
        /**
         * @brief @p deadline 까지 이 스레드를 재웁니다(이미 지났으면 바로 돌아온다). 고정 틱 루프의 잠자기입니다.
         * @details Windows 는 고해상도 대기 타이머(`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` — 없으면 `Sleep` 밀리초)로 1 ms 해상도 한계를 피하고,
         *          리눅스는 `clock_nanosleep` 상대 대기입니다. 일찍 깨거나 신호에 깨면 남은 시간을 다시 측정해서 마감까지 다시 잡니다.
         */
        static void sleepUntil( MonotonicNanoseconds deadline ) noexcept;

    private:
        friend struct MonotonicClockTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 카운터 값을 나노초로 바꿉니다. `counts * 1e9` 를 그대로 곱하면 며칠 가동 만에 int64 를 넘으므로 초와 나머지로 나눠 곱합니다.
         */
        static constexpr int64 countsToNanoseconds( int64 counts, int64 countsPerSecond ) noexcept
        {
            if ( countsPerSecond == constant::time::kNanosecondsPerSecond )
                return counts;
            return ( counts / countsPerSecond ) * constant::time::kNanosecondsPerSecond + ( counts % countsPerSecond ) * constant::time::kNanosecondsPerSecond / countsPerSecond;
        }
    };
} // namespace sw
