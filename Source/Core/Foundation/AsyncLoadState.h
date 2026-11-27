/**
 * @file AsyncLoadState.h
 * @brief 비동기로 받아 오는 것(에셋 · 팩 청크 · 머티리얼 · 텍스처 올리기 · RHI 전송 · 스트리밍 읽기 · 내비 타일 · 메시 · 이름 해석 · 온라인 목록) 하나의 단계입니다.
 * @details 층마다 따로 두던 로드 · 읽기 · 올리기 상태(Loading · Reading · Pending / Ready · Loaded · Read · Complete · Resolved / Failed)를 이 하나로 쓴다.
 *          아직 요청하지 않은 상태가 없는 자리는 `Pending` 에서 시작한다. Core 에는 리플렉션(`ENUM()`)이 없어 평범한 enum 이다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 비동기 로드 하나의 단계입니다. */
    enum class AsyncLoadState : uint8
    {
        Idle = 0, ///< 아직 요청하지 않았다(내리거나 묻기 전)
        Pending,  ///< 요청했고 끝나지 않았다
        Ready,    ///< 받았다. 쓸 수 있다
        Failed,   ///< 받지 못했다(까닭은 받는 쪽이 남겼다)
    };
} // namespace sw
