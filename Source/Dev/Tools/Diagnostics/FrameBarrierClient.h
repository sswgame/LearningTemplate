/**
 * @file FrameBarrierClient.h
 * @brief 프레임 장벽 조정자(`Scripts/network_sessions/process_session.py`, loopback TCP)에 붙는 참가자입니다. 프로토콜은 그 모듈의 머리말이 정본입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Base/Frame/IFrameBarrier.h"

namespace sw
{
    /**
     * @class FrameBarrierClient
     * @brief 프레임 끝마다 `done <이름> <ns>` 를 보내고 `go` 를 기다립니다. 조정자와 끊기면 시각을 맞출 수 없어 프로세스를 멈춥니다(폴백 없음).
     */
    class FrameBarrierClient final : public IFrameBarrier
    {
    public:
        FrameBarrierClient();
        ~FrameBarrierClient() override;

        /** @brief @p address(`주소:포트`)의 조정자에 @p name 으로 붙습니다. 못 붙으면 false 입니다. */
        [[nodiscard]] bool initialize( string_view address, string_view name );

        void reportFrame( Duration elapsed ) override;
        bool tryWaitForRelease( Duration maxWait ) override;

    private:
        string _name;
        uint64 _socket;
        int32  _receivedCount; ///< 지금 받는 `go\n` 가운데 받은 바이트 수
    };
} // namespace sw
