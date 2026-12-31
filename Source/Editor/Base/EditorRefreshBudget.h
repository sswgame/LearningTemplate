/**
 * @file EditorRefreshBudget.h
 * @brief 한 박자 늦어도 되는 에디터 갱신 하나(계층 창 행 다시 짓기 · 정적 시각화 다시 모으기 · 급하지 않은 패널 다시 그리기)의 창 예산입니다.
 * @details 창 길이와 예산은 전역 변수(`gv_editorRefreshWindowMilliseconds` · `gv_editorRefreshBudgetMicroseconds`)가 정하고 읽는 곳은 여기 하나다.
 *          급하지 않은 에디터 값은 프레임보다 느리게 갱신해도 된다(유니티 `EditorWindow.OnInspectorUpdate` 는 초당 10 번, 언리얼 아웃라이너는 밀린 갱신을 틱마다 묶어 한다).
 *          예산 안의 가벼운 갱신은 지금처럼 매 프레임 돌고, 큰 씬의 무거운 갱신만 창마다 한 번으로 준다. 결정적 실행은 `FrameTimeBudget` 이 무제한이라 매 프레임 모두 한다.
 */
#pragma once
#include "Engine/Base/Frame/FrameTimeBudget.h"

namespace sw::editor
{
    /**
     * @class EditorRefreshBudget
     * @brief 갱신 하나가 드는 창 예산입니다(`WindowedTimeBudget` 에 에디터 설정 값을 묶었다). UI 스레드에서만 쓴다.
     */
    class SW_EDITOR_API EditorRefreshBudget
    {
    public:
        explicit EditorRefreshBudget( ClockReference clock = ClockReference::realTime() ) noexcept
            : _windowed{ clock }
        {
        }

        /** @brief 지금 창의 예산입니다(창이 지났으면 다시 채운다). 다 찼으면 이번 갱신을 미루고, 아니면 `start` · `stop` 사이에 갱신합니다. */
        FrameTimeBudget& refill() noexcept;
        /**
         * @brief `refill` 과 같되 예산이 한 번뿐입니다. 한 번 `start` · `stop` 하면 걸린 시간과 무관하게 다음 창까지 다 찹니다.
         * @details 갱신 하나는 가벼워도 여럿(열린 패널마다 0.1 ms)이 매 프레임 겹쳐 쌓이는 일에 쓴다. 미루지 않는 설정(`gv_editorRefreshBudgetMicroseconds` 0)과 결정적 실행은 여기서도 매 프레임이다.
         */
        FrameTimeBudget& refillOnce() noexcept;
        /** @brief 지금 창의 예산입니다(다시 채우지 않는다). `refill` 로 받아 시작한 재기를 다른 자리에서 멈출 때 씁니다. */
        [[nodiscard]] FrameTimeBudget& getBudget() noexcept { return _windowed.getBudget(); }

    private:
        WindowedTimeBudget _windowed;
    };
} // namespace sw::editor
