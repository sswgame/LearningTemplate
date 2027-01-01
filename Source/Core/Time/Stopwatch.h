/**
 * @file Stopwatch.h
 * @brief 시작부터 지난 실제 시간을 재는 스톱워치입니다(유니티 · .NET `Stopwatch`, 언리얼 `FPlatformTime::Seconds` 두 번의 차).
 * @details 늘 OS 단조 시계로 잰다. 그래서 OS 시계 헤더를 include 하고, 게임 코드(GameFramework · 키트 · 게임)는 이 헤더도 볼 수 없다(TargetLayers.toml 가드는 전이 include 까지 본다).
 *          받은 시계로 재는 경과는 `ClockReference::now()` 두 번의 차이고, 끝나는 시각이 있으면 `Deadline` 이다.
 */
#pragma once
#include "Core/Time/Duration.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class Stopwatch
     * @brief 만들 때(또는 `restart` · `lap` 때)부터 지난 시간을 잽니다. 구간 하나 · 구간마다의 길이(랩)를 잰다 — 프레임 시간 정책은 `FrameTimestep` 이다.
     */
    class Stopwatch
    {
    public:
        /** @brief 지금부터 측정합니다. */
        Stopwatch() noexcept
            : _start{ MonotonicClock::now() }
        {
        }

        /** @brief 기준을 지금으로 옮깁니다. */
        void restart() noexcept { _start = MonotonicClock::now(); }

        /** @brief 지난 시간입니다. 읽기만 하므로 몇 번 불러도 기준은 그대로다. 단위는 부르는 쪽이 `Duration::to…` 로 고른다. */
        [[nodiscard]] Duration getElapsed() const noexcept { return MonotonicClock::now() - _start; }
        /** @brief 지난 시간을 돌려주고 기준을 지금으로 옮깁니다. 단계마다 · 프레임마다의 길이(랩)를 잰다. 음수는 없다. */
        Duration lap() noexcept
        {
            const MonotonicNanoseconds now     = MonotonicClock::now();
            const Duration             elapsed = now - _start;
            _start                             = now;
            return elapsed > Duration::zero() ? elapsed : Duration::zero();
        }

    private:
        MonotonicNanoseconds _start;
    };
} // namespace sw
