/**
 * @file IFrameBarrier.h
 * @brief 여러 프로세스가 고정 프레임 시간을 맞춰 돌 때 프레임 경계에서 묻는 계약입니다. 구현(`Dev/Tools/Diagnostics/FrameBarrierClient`)은 개발 도구이고, 배포본에는 없습니다.
 */
#pragma once
#include "Core/Base/Macros.h"

namespace sw
{
    class Duration;

    /**
     * @class IFrameBarrier
     * @brief 프레임 장벽에 참가하는 쪽입니다. `DeterministicRunSubsystem::advanceFrameClock` 만 부릅니다.
     * @details 언리얼 nDisplay 의 프레임 장벽(swap barrier)처럼 모두가 그 시뮬레이션 시각을 끝낸 뒤에만 다음 프레임이 돈다. 남을 기다리는 시한은 조정자가 벽시계로 잰다.
     */
    class IFrameBarrier
    {
    public:
        IFrameBarrier()          = default;
        virtual ~IFrameBarrier() = default;

        IFrameBarrier( const IFrameBarrier& )            = delete;
        IFrameBarrier& operator=( const IFrameBarrier& ) = delete;

        /** @brief 프레임을 끝냈다고 알립니다. @p elapsed 는 지난 보고 뒤 흘린 시뮬레이션 시간입니다(첫 보고는 0 — 참가). */
        virtual void reportFrame( Duration elapsed ) = 0;
        /** @brief 다음 프레임을 돌아도 되면 true 입니다. 아직이면 @p maxWait 까지 잠든 뒤 false 입니다. */
        [[nodiscard]] virtual bool tryWaitForRelease( Duration maxWait ) = 0;
    };
} // namespace sw
