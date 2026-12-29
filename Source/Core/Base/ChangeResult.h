/**
 * @file ChangeResult.h
 * @brief 대상 하나를 고친 결과입니다(쿠킹의 오브젝트 고치기 · 묶음 리로드의 항목 · 카탈로그 표 편집 · 셀에 놓기).
 * @details "바뀐 것이 없다" 와 "바꾸지 못했다" 를 bool 하나로 내면 부르는 쪽이 거절을 못 본다. Core 에는 리플렉션이 없어 평범한 enum 이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 고친 결과입니다. 읽은 결과는 `ReadResult`, 동작의 결과는 `ActionResult` 다. */
    enum class [[nodiscard]] ChangeResult : uint8
    {
        Unchanged = 0, ///< 바꿀 것이 없었다(이미 그 값이다)
        Changed,       ///< 바꿨다
        Failed,        ///< 바꾸지 못했다(거절 포함). 대상은 그대로이고 까닭은 고치는 쪽이 남긴다
    };
} // namespace sw
