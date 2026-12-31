/**
 * @file FrameTimeBudget.h
 * @brief "이번 프레임에 N 까지" 나눠 하는 일의 시간 예산(`FrameTimeBudget`) · 개수 상한(`FrameCountLimit`)과 창마다 다시 차는 예산(`WindowedTimeBudget`)입니다. 결정적 실행이면 스스로 무제한이 된다.
 * @details 셀 짓기 · 글리프 래스터 · PSO 만들기 · 파편 셰이프 미리 짓기처럼 벽시계로 일을 끊으면 끊긴 자리가 실행마다 갈린다.
 *          그래서 예산은 만들 때 결정적 실행 정책(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)을 스스로 읽고, 예산을 쓰는 코드는 깃발을 모른다
 *          (언리얼 `FTimeLimit` 에 자동화의 `FlushAsyncLoading` 을 묶은 자리). 엔진 서비스가 묶이지 않은 테스트 · 도구에서는 정책이 없으니 적은 예산 그대로다.
 *          쓴 시간은 `start` 와 `stop` 사이만 센다. 구간 하나(만든 뒤 바로 시작)와 한 프레임에 여러 번 나눈 구간(글리프 · PSO)이 같은 형식을 쓴다.
 *          게임 스레드 · 렌더 스레드 어느 쪽이든 예산 하나는 한 스레드가 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CoreFwd.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class FrameTimeBudget
     * @brief 프레임 시간 예산입니다. 무제한이면 시계를 읽지 않습니다.
     */
    class SW_API FrameTimeBudget
    {
    public:
        /** @brief 무제한 예산입니다. 아직 프레임 예산을 정하지 않은 멤버의 처음 값입니다. */
        FrameTimeBudget() noexcept;

        /**
         * @brief 예산 @p budget 을 정합니다. 0 이하이거나 결정적 실행이면 무제한입니다.
         * @details 재기는 시작하지 않는다. 일을 할 때 `start` 를 부른다. @p clock 은 쓴 시간을 재는 시계다(테스트는 `ManualClock`).
         */
        [[nodiscard]] static FrameTimeBudget fromDuration( Duration budget, ClockReference clock = ClockReference::realTime() ) noexcept;
        /** @brief 마이크로초 정수로 든 설정 · 전역 변수(`_addToWorldBudgetMicroseconds` · `gv_*Microseconds`)의 예산입니다. 나머지는 `fromDuration` 과 같습니다. */
        [[nodiscard]] static FrameTimeBudget fromMicroseconds( int64 microseconds, ClockReference clock = ClockReference::realTime() ) noexcept;

        /** @brief 예산이 없으면(0 이하 · 결정적 실행) true 입니다. */
        [[nodiscard]] bool isUnlimited() const noexcept { return _budgetNanoseconds <= 0; }
        /** @brief 쓴 시간(재는 중인 구간 포함)이 예산에 닿았으면 true 입니다. 무제한이면 늘 false 입니다. */
        [[nodiscard]] bool isExhausted() const noexcept;

        /** @brief 지금부터 쓴 시간을 잽니다. 이미 재는 중이면 그대로입니다. */
        void start() noexcept;
        /** @brief 재던 구간을 쓴 시간에 더합니다. 시계 해상도보다 짧아도 1 ns 로 센다(예산이 프레임 안에서 늘 닳게). */
        void stop() noexcept;

    private:
        FrameTimeBudget( int64 budgetNanoseconds, ClockReference clock ) noexcept;

    private:
        ClockReference       _clock;
        int64                _budgetNanoseconds; ///< 0 이하면 무제한
        int64                _usedNanoseconds;   ///< 끝난 구간의 합
        MonotonicNanoseconds _runStart;          ///< 재는 구간의 시작(`_clock`). `_bRunning` 일 때만 뜻이 있다
        uint8                _bRunning : 1;
    };

    /**
     * @class FrameCountLimit
     * @brief "이번 프레임에 N 개까지" 의 개수 상한입니다. `FrameTimeBudget` 처럼 만들 때 결정적 실행 정책을 읽어 무제한이 됩니다.
     * @details 상한 안에 무엇이 드느냐가 워커 도착 순서에 달리므로 결정적 실행은 모두 한다. 쓰는 곳마다 시간과 개수 중 하나만 써서 형식을 나눴다
     *          (언리얼도 `FTimeLimit` 과 `r.Streaming.MaxNumTexturesToStreamPerFrame` 같은 개수 상한이 따로다). 0 은 이번 프레임에 새로 하지 않는다는 뜻이다.
     */
    class SW_API FrameCountLimit
    {
    public:
        /** @brief 무제한 상한입니다. 도구 · 굽기 · 테스트 펌프처럼 상한 없이 부르는 곳이 씁니다. */
        constexpr FrameCountLimit() noexcept
            : _maxCount{ UINT32_MAX }
        {
        }

        /** @brief 상한 @p maxCount 를 정합니다. 결정적 실행이면 무제한입니다. */
        [[nodiscard]] static FrameCountLimit fromCount( uint32 maxCount ) noexcept;

        /** @brief 상한이 없으면 true 입니다. */
        [[nodiscard]] bool isUnlimited() const noexcept { return _maxCount == UINT32_MAX; }
        /** @brief 이번 프레임에 할 수 있는 개수입니다. 무제한이면 `UINT32_MAX` 입니다. */
        [[nodiscard]] uint32 getMaxCount() const noexcept { return _maxCount; }

    private:
        explicit constexpr FrameCountLimit( uint32 maxCount ) noexcept
            : _maxCount{ maxCount }
        {
        }

    private:
        uint32 _maxCount;
    };

    /**
     * @class WindowedTimeBudget
     * @brief 창(주기)마다 다시 차는 시간 예산입니다. 나눌 수 없는 일(목록 다시 짓기 · 도형 다시 모으기)을 "창마다 예산까지" 만 하게 합니다.
     * @details 창이 바뀐 뒤의 첫 일은 예산이 새로 차 있어 늘 하고, 그 뒤는 쓴 시간이 예산에 닿을 때까지만 한다. 그래서 가벼운 일은 창 안에서 매번 돌고,
     *          예산보다 긴 일도 창마다 한 번은 돌아 결과가 창 길이보다 오래 낡지 않는다(언리얼 `FTimerManager` 의 주기에 `FTimeLimit` 을 묶은 자리).
     *          창을 넘기는 때만 시계(`ClockReference`)를 본다. 결정적 실행이면 `FrameTimeBudget` 이 무제한이라 창과 무관하게 매번 한다.
     */
    class SW_API WindowedTimeBudget
    {
    public:
        explicit WindowedTimeBudget( ClockReference clock = ClockReference::realTime() ) noexcept;

        /**
         * @brief 창 @p window 가 지났거나 처음이면 예산 @p budget 을 다시 채우고, 지금 창의 예산을 돌려줍니다. 다 찼으면(`isExhausted`) 일을 미루고, 아니면 `start` · `stop` 사이에 합니다.
         * @details 예산이 무제한인지(결정적 실행 정책 · 0 이하 예산)가 바뀌어도 다시 채운다 — 정책을 켠 뒤에 앞 창의 찬 예산이 남아 일을 미루지 않는다.
         */
        FrameTimeBudget& refill( Duration window, Duration budget ) noexcept;
        /** @brief 지금 창의 예산입니다(다시 채우지 않는다). `refill` 전에는 무제한입니다. */
        [[nodiscard]] FrameTimeBudget& getBudget() noexcept { return _budget; }

    private:
        ClockReference       _clock;
        FrameTimeBudget      _budget;
        MonotonicNanoseconds _windowStart; ///< 지금 창이 열린 시각. `_bOpened` 일 때만 뜻이 있다
        uint8                _bOpened : 1; ///< 한 번이라도 채웠다
    };
} // namespace sw
