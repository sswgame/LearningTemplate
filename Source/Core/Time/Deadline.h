/**
 * @file Deadline.h
 * @brief 기다림을 묶는 기한입니다.
 */
#pragma once
#include "Core/Time/Duration.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class Deadline
     * @brief "이 시각까지" 기다리는 루프의 기한입니다. 기다림은 횟수가 아니라 시간으로 묶는다(느린 머신에서 횟수 상한은 정상을 실패로 만든다).
     * @details 만들 때 받은 시계로 잰다. 실제 스레드 · 장치를 기다리면 `ClockReference::realTime()`, 게임 시한은 엔진 시계(`DeterministicRunSubsystem::getClock`)나 주입받은 시계를 준다.
     *          시계는 빌려 쓰므로 기한보다 오래 살아야 한다. 언리얼이 `FPlatformTime::Seconds() + Timeout` 을 호출부마다 비교하는 자리를 형식 하나로 묶었다.
     */
    class Deadline
    {
    public:
        /** @brief @p clock 의 지금부터 @p duration 뒤가 기한입니다. */
        static Deadline after( ClockReference clock, Duration duration ) noexcept { return Deadline{ clock, clock.now() + duration }; }

        /** @brief 기한이 지났으면 true 입니다. */
        bool isExpired() const noexcept { return _clock.now() >= _deadline; }
        /** @brief 기한까지 남은 시간(지났으면 0)입니다. */
        Duration getRemaining() const noexcept
        {
            const Duration remaining = _deadline - _clock.now();
            return remaining > Duration::zero() ? remaining : Duration::zero();
        }

    private:
        Deadline( ClockReference clock, MonotonicNanoseconds deadline ) noexcept
            : _clock{ clock }
            , _deadline{ deadline }
        {
        }

    private:
        ClockReference       _clock; ///< 기한을 재는 시계
        MonotonicNanoseconds _deadline;
    };
} // namespace sw
