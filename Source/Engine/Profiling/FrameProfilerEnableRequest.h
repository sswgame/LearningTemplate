/**
 * @file FrameProfilerEnableRequest.h
 * @brief 프레임 프로파일러 계측을 켜 둘 요청 하나를 쥐는 칸입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"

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

    /**
     * @class FrameProfilerToolEnableRequest
     * @brief 상태가 없는 도구(콘솔 명령)가 쥐는 켜기 요청입니다. 도구 상태 칸이라 자동화 단계 사이의 되돌리기(`Subsystem::resetToolState`)가 놓는다.
     * @details 앞 단계 명령이 켠 계측이 뒤 단계에 남으면 체인에서만 지는 결함이 된다. 옛 켜기 칸(`ToolState<bool>`)이 되돌리던 몫을 요청으로 옮기면서 되돌리기도 함께 걸었다.
     *          창 · 세션처럼 제 수명이 있는 쪽은 `FrameProfilerEnableRequest` 를 쥐고 그만둘 때 놓는다.
     *          주인(@p owner)과 프로파일러는 같은 객체다. 이 머리에서는 프로파일러 형식이 덜 정의돼 바탕 형식으로 바꿀 수 없어 둘을 따로 받는다.
     */
    class FrameProfilerToolEnableRequest final : public ToolStateSlot
    {
    public:
        FrameProfilerToolEnableRequest( Subsystem& owner, FrameProfilerSubsystem& profiler )
            : _profiler{ profiler }
        {
            registerOwner( owner );
        }
        ~FrameProfilerToolEnableRequest() override = default;

        /** @brief @p bHeld 이면 요청을 걸고, 아니면 놓습니다. */
        void set( bool bHeld ) { _request.set( _profiler, bHeld ); }
        /** @brief 요청을 쥐고 있으면 true 입니다. */
        bool isHeld() const { return _request.isHeld(); }

    private:
        void resetToStart() override { _request.set( _profiler, false ); }

    private:
        FrameProfilerSubsystem&    _profiler;
        FrameProfilerEnableRequest _request;
    };
} // namespace sw
