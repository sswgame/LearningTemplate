/**
 * @file UITreeUpdate.h
 * @brief 위젯 트리 하나의 프레임 갱신 순서(전환 · 스타일 · 레이아웃 · 그리기)를 한 곳에 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    struct UILayoutContext;
    struct UIPaintContext;

    class UICanvasOutput;
    class UIStyleResolver;
    class WidgetTree;

    /**
     * @struct UITreeUpdate
     * @brief 트리를 가진 쪽(화면 스택 · 오프스크린 화면 · World 위젯 · 개발 겹치기 화면 · 문서 다시 짓기)이 모두 부르는 갱신 순서입니다. 칸은 쪽마다 다른 단계 값이고, 기본값은 스타일 시트가 없는 트리(World 위젯)입니다.
     * @details 스타일이 여백과 글꼴을 정해야 레이아웃이 크기를 알고, 레이아웃이 기하를 정해야 그릴 수 있다. 쪽마다 순서를 따로 적으면 한 곳만 단계가 빠지거나 문맥 값이 어긋난다.
     *          트리 사이에는 순서가 없다 — 트리마다 끝까지 돌아도 된다. 게임 스레드에서만 쓴다.
     */
    struct SW_API UITreeUpdate
    {
        UIStyleResolver* _pStyleResolver{ nullptr };      ///< 스타일을 정하는 쪽입니다. nullptr 이면 전환 · 스타일 단계가 없습니다.
        RealSeconds      _transitionDeltaTime{ 0.0f };    ///< 이미 도는 스타일 전환을 진행할 시간입니다. 이번 스타일 단계가 시작하는 전환은 다음 갱신부터 진행합니다.
        uint8            _bNavigationMode{ SW_FALSE };    ///< 탐색 입력 방식인지입니다(`:focus-visible` 상태).
        uint8            _bFinishTransitions{ SW_FALSE }; ///< 방금 시작한 전환까지 끝 값으로 맞출지입니다. 전환을 시간으로 진행하지 않는 화면(미리보기)이 옛 값에 멈추지 않게 합니다.

        /** @brief 전환 · 스타일 · 레이아웃을 돌립니다. 이번에 다시 측정한 위젯 수를 반환합니다. */
        uint32 update( WidgetTree& tree, const UILayoutContext& context ) const;
        /** @brief `update` 뒤 @p targetSize 크기로 칠해 @p inoutOutput 에 냅니다. 바뀐 것이 없으면 지난 목록이 그대로다(`UICanvasOutput::paintTree`). */
        void updateAndPaint( WidgetTree& tree, const UIPaintContext& context, const float2& targetSize, UICanvasOutput& inoutOutput ) const;
    };
} // namespace sw
