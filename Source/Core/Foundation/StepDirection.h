/**
 * @file StepDirection.h
 * @brief 차례가 있는 목록(형제 순서 · 목록 행 · 자식 원소)에서 한 칸 움직일 쪽입니다.
 * @details 앞 · 뒤, 위 · 아래, 이른 · 늦은 쪽을 bool 로 고르면 호출부가 `bUp` 과 `bDown` 처럼 반대 뜻을 섞어도 컴파일된다. 그래서 열거 하나로 쓴다.
 *          언리얼 `EUINavigation::Previous/Next` 와 같은 자리다. Core 에는 리플렉션(`ENUM()`)이 없어 평범한 enum 이다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 목록 차례에서 움직일 쪽입니다. 화면에서 Previous 는 위, Next 는 아래입니다. */
    enum class StepDirection : uint8
    {
        Previous = 0, ///< 앞(위 · 이른 쪽)
        Next,         ///< 뒤(아래 · 늦은 쪽)
    };
} // namespace sw
