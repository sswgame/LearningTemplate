/**
 * @file ServerDebugControl.h
 * @brief 전용 서버의 개발 조종(`IServerDebugControl`)의 구현입니다. 개발 구성에만 있습니다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Console/DevConsole.h"

#include "Engine/Base/Module/IServerDebugControl.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DebugChannel;
    class IStreamTransport;

    /**
     * @class ServerDebugControl
     * @brief `IServerDebugControl` 의 개발 구성 구현입니다. DevTools 밖으로 내보내지 않는다 — 호스트는 `IDevToolsModule::createServerDebugControl` 로 만든다.
     */
    class ServerDebugControl final : public IServerDebugControl
    {
    private:
        /** @brief Dev 서버 루프의 명령(`executePauseCommand`)입니다. 표준 입력 `help` 와 디버그 채널 `help` 가 같은 줄을 보입니다. */
        static constexpr const utf8* kLoopCommandHelp = "pause | resume | step [N]";

    public:
        explicit ServerDebugControl( ServerTickCountDelegate tickCount );
        ~ServerDebugControl() override;
        ServerDebugControl( const ServerDebugControl& )            = delete;
        ServerDebugControl& operator=( const ServerDebugControl& ) = delete;

        const utf8*        getHelpSuffix() const override;
        void               startConsole() override;
        void               stopConsole() override;
        [[nodiscard]] bool startChannel() override;
        void               stopChannel() override;
        void               poll() override;
        [[nodiscard]] bool executeCommand( string_view command ) override;
        bool               isHoldingTick() const override { return _bPaused && _pendingStepCount == 0; }
        bool               isPaused() const override { return _bPaused; }
        void               onTickFinished() override;

    private:
        /** @brief `executePauseCommand` 의 결과입니다. 틀린 인자를 처리한 것으로 답하지 않게 셋으로 가른다. */
        ENUM()
        enum class LoopCommandResult : uint8
        {
            NotLoopCommand, ///< 서버 루프 명령이 아니다(개발 콘솔로 넘긴다)
            Applied,        ///< 처리했다
            Rejected,       ///< 서버 루프 명령이지만 인자가 틀렸다(경고를 남겼다)
        };
        /** @brief 일시정지 명령(`pause` · `resume` · `step [N]`)이면 처리합니다. */
        [[nodiscard]] LoopCommandResult executePauseCommand( string_view command );
        /** @brief 토큰(`gv_debugChannelToken`)이 있을 때 디버그 채널을 엽니다. 열지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool openChannel();

    private:
        ServerTickCountDelegate      _tickCount;
        optional<DevConsole>         _console;               ///< 개발 콘솔(`startConsole` 이 세우고 `stopConsole` 이 지운다)
        unique_ptr<IStreamTransport> _transport;             ///< 디버그 채널의 스트림 전송(채널을 종료한 뒤 지운다)
        unique_ptr<DebugChannel>     _channel;               ///< 읽기 중심의 원격 개발 명령 채널(`gv_debugChannelPort` 가 0 이 아닐 때만)
        uint32                       _pendingStepCount{ 0 }; ///< 일시정지 중 더 돌 틱 수(`step N`)
        uint8                        _bPaused         : 1;   ///< 게임 틱을 멈춘다(콘솔, 종료 신호, 네트워크 스레드는 돈다)
        uint8                        _bChannelPending : 1;   ///< 포트는 받았고 토큰을 표준 입력에서 기다린다(`poll` 이 연다)
    };
} // namespace sw
