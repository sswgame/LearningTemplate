/**
 * @file Priority.h
 * @brief 일의 차례를 정하는 우선순위 값 하나입니다. IO 큐(`AsyncFileIOSubsystem`) · 태스크 큐(`TaskSubsystem`) · 스트리밍 소스(셀 · 텍스처 밉)가 같은 값을 씁니다.
 * @details 값이 클수록 먼저다. 큐마다 줄 수는 다르고, 줄 수가 적은 큐는 받는 경계에서 값을 접는다(태스크는 세 줄 — `TaskHandle::setPriority`).
 *          언리얼은 `EAsyncIOPriorityAndFlags` · `ETaskPriority` · `EStreamingSourcePriority` 로 나눴지만 셋 다 차례 비교만 하므로 한 열거로 둔다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 우선순위입니다. 값이 클수록 먼저 처리한다. */
    enum class Priority : uint8
    {
        Lowest, ///< 미리 읽기 · 멀리 있는 스트리밍 소스
        Low,    ///< 백그라운드 I/O · 에셋 파싱 · 통계
        Normal, ///< 보통 에셋 로드 · 일반 게임플레이 계산(기본값)
        High,   ///< 화면에 곧 보일 것 · 프레임에 걸린 렌더링 · 물리
        Highest ///< 프레임이 기다리는 것 · 가장 급한 스트리밍 소스
    };

    /** @brief `Priority` 의 단계 수 · 이름입니다. Core 열거라 리플렉션(`getEnumName`)이 닿지 않아 이름을 여기서 낸다. */
    struct PriorityInfo
    {
        static constexpr uint32 kCount = 5; ///< 단계 수(IO 큐 줄 수)

        /** @brief 열거자 이름입니다. 범위 밖이면 "Unknown" 입니다. */
        static constexpr const utf8* getName( Priority priority )
        {
            constexpr const utf8* kArrName[kCount] = { "Lowest", "Low", "Normal", "High", "Highest" };
            const uint32          index            = static_cast<uint32>( priority );
            return index < kCount ? kArrName[index] : "Unknown";
        }
    };
} // namespace sw
