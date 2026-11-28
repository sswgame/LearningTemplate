/**
 * @file Engine/Foundation/FrameTimeBudget.h
 * @brief "이번 프레임에 N 까지" 나눠 하는 일의 시간 예산(`FrameTimeBudget`) · 개수 상한(`FrameCountLimit`)과, 걸린 일을 프레임 경계에서 기다릴지(`FrameJobCompletion`)입니다.
 *        결정적 실행이면 예산 · 상한은 스스로 무제한이 되고 걸린 일은 기다려 끝낸다.
 * @details 셀 짓기 · 글리프 래스터 · PSO 만들기 · 파편 셰이프 미리 짓기처럼 벽시계로 일을 끊으면 끊긴 자리가 실행마다 갈린다.
 *          그래서 예산은 만들 때 결정적 실행 정책(`FrameJobCompletion::current`)을 스스로 읽고, 예산을 쓰는 코드는 깃발을 모른다
 *          (언리얼 `FTimeLimit` 에 자동화의 `FlushAsyncLoading` 을 묶은 자리). 엔진 서비스가 묶이지 않은 테스트 · 도구에서는 정책이 없으니 적은 예산 그대로다.
 *          쓴 시간은 `start` 와 `stop` 사이만 센다. 구간 하나(만든 뒤 바로 시작)와 한 프레임에 여러 번 나눈 구간(글리프 · PSO)이 같은 형식을 쓴다.
 *          게임 스레드 · 렌더 스레드 어느 쪽이든 예산 하나는 한 스레드가 쓴다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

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
         * @brief 예산 @p budgetNanoseconds 를 정합니다. 0 이하이거나 결정적 실행이면 무제한입니다.
         * @details 재기는 시작하지 않는다. 일을 할 때 `start` 를 부른다.
         */
        [[nodiscard]] static FrameTimeBudget fromNanoseconds( int64 budgetNanoseconds ) noexcept;
        /** @brief `fromNanoseconds` 의 마이크로초 판입니다(설정 값이 µs 인 곳). */
        [[nodiscard]] static FrameTimeBudget fromMicroseconds( int64 budgetMicroseconds ) noexcept;

        /** @brief 예산이 없으면(0 이하 · 결정적 실행) true 입니다. */
        [[nodiscard]] bool isUnlimited() const noexcept { return _budgetNanoseconds <= 0; }
        /** @brief 쓴 시간(재는 중인 구간 포함)이 예산에 닿았으면 true 입니다. 무제한이면 늘 false 입니다. */
        [[nodiscard]] bool isExhausted() const noexcept;

        /** @brief 지금부터 쓴 시간을 잽니다. 이미 재는 중이면 그대로입니다. */
        void start() noexcept;
        /** @brief 재던 구간을 쓴 시간에 더합니다. 시계 해상도보다 짧아도 1 ns 로 센다(예산이 프레임 안에서 늘 닳게). */
        void stop() noexcept;

    private:
        explicit FrameTimeBudget( int64 budgetNanoseconds ) noexcept;

    private:
        int64 _budgetNanoseconds;   ///< 0 이하면 무제한
        int64 _usedNanoseconds;     ///< 끝난 구간의 합
        int64 _runStartNanoseconds; ///< 재는 구간의 시작(`MonotonicClock`). `_bRunning` 일 때만 뜻이 있다
        uint8 _bRunning : 1;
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

    struct DeterministicRunPolicy;

    /**
     * @class FrameJobCompletion
     * @brief 걸린 비동기 일(에셋 로드 · IO · 업로드 · 셀 읽기 · 굽기 · PSO)을 이번 프레임 경계에서 기다려 끝낼지입니다. 결정적 실행이면 끝냅니다.
     * @details 예산 · 상한 · 기다림이 모두 이 형식으로 정책 한 칸을 읽는다. 정책 칸은 private 이고 이 형식만 friend 라 쓰는 곳이 깃발 사본을 만들 수 없다.
     *          언리얼 자동화가 프레임마다 `FlushAsyncLoading` 을 부르는 자리에 해당한다. 엔진 서비스가 묶이지 않은 테스트 · 도구는 정책이 없어 기다리지 않는다.
     */
    class SW_API FrameJobCompletion
    {
    public:
        /** @brief 기다리지 않습니다(배포본 · 평소 실행). */
        constexpr FrameJobCompletion() noexcept
            : _bFinishThisFrame{ SW_FALSE }
        {
        }

        /** @brief 지금 엔진의 결정적 실행 정책을 읽습니다. 엔진 서비스가 묶이지 않았으면 기다리지 않습니다. */
        [[nodiscard]] static FrameJobCompletion current() noexcept;
        /** @brief @p policy 사본을 읽습니다(정책을 해시하는 진단). */
        [[nodiscard]] static FrameJobCompletion fromPolicy( const DeterministicRunPolicy& policy ) noexcept;

        /** @brief 걸린 일을 이번 프레임에 기다려 끝내야 하면 true 입니다. */
        [[nodiscard]] bool shouldFinishThisFrame() const noexcept { return _bFinishThisFrame == SW_TRUE; }

    private:
        uint8 _bFinishThisFrame : 1;
    };
} // namespace sw
