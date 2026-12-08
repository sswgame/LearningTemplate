/**
 * @file FrameProfilerEnableRequest.h
 * @brief 프레임 프로파일러 계측을 켜 둘 요청 하나를 쥐는 칸입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class FrameProfilerSubsystem;

    /**
     * @class FrameProfilerEnableRequest
     * @brief 계측을 켜 둘 요청 하나를 쥐는 칸입니다. 계측이 필요한 쪽(HUD · 콘솔 명령 · 프로파일 세션 · 트레이스 · Profiler 창)이 저마다 하나 든다.
     * @details 프로파일러는 요청이 하나라도 남으면 켜져 있다(언리얼 stats 의 구독 수와 같은 꼴). 한 칸을 여럿이 켜고 끄면 한 쪽이 그만둘 때 다른 쪽의 계측까지 꺼진다.
     *          `set` 은 바뀔 때만 요청을 걸고 놓으므로 프레임마다 불러도 요청은 하나다. 쥔 채로 사라지면 요청이 남으니 그만둘 때 `set( false )` 를 부른다.
     */
    class SW_API FrameProfilerEnableRequest
    {
    public:
        /** @brief @p bHeld 이면 요청을 걸고, 아니면 놓습니다. 이미 그 상태면 아무것도 하지 않습니다. */
        void set( FrameProfilerSubsystem& profiler, bool bHeld );
        /** @brief 요청을 쥐고 있으면 true 입니다. */
        bool isHeld() const { return _bHeld != SW_FALSE; }

    private:
        uint8 _bHeld{ SW_FALSE };
    };
} // namespace sw
