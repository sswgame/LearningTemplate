#include "pch.h"

#include "Editor/Common/EditorRefreshBudget.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    namespace
    {
        struct EditorRefreshBudgetInternal
        {
            static constexpr int32 kWindowMillisecondsBase = 100;  ///< 초당 10 번 — 유니티 `OnInspectorUpdate` 의 박자
            static constexpr int32 kBudgetMicrosecondsBase = 1000; ///< 창의 1 %. 이보다 가벼운 갱신은 60 Hz 에서 매 프레임 돈다(프레임당 166 us 까지)
        };
    } // namespace

    // 기계 · 씬 크기에 따라 맞출 값이라 코드 상수가 아니라 전역 변수다(에디터 전역 변수 창 · `-gv_…` 인자로 바꾼다).
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_editorRefreshWindowMilliseconds, EditorRefreshBudgetInternal::kWindowMillisecondsBase,
                              "한 박자 늦어도 되는 에디터 갱신(계층 창 행 다시 짓기 · 내비메시 시각화 다시 모으기)의 예산을 다시 채우는 창 (ms)", 0, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_editorRefreshBudgetMicroseconds, EditorRefreshBudgetInternal::kBudgetMicrosecondsBase,
                              "한 박자 늦어도 되는 에디터 갱신 하나가 창마다 쓰는 시간 (us, 0 = 미루지 않고 매 프레임)", 0, MathUtil::kMaxInt32 );

    FrameTimeBudget& EditorRefreshBudget::refill() noexcept
    {
        const int32 windowMilliseconds = gv_editorRefreshWindowMilliseconds;
        const int32 budgetMicroseconds = gv_editorRefreshBudgetMicroseconds;
        return _windowed.refill( Duration::fromMilliseconds( windowMilliseconds ), Duration::fromMicroseconds( budgetMicroseconds ) );
    }
} // namespace sw::editor
