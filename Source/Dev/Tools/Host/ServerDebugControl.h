/**
 * @file ServerDebugControl.h
 * @brief 전용 서버의 개발 조종(`IServerDebugControl`)의 구현입니다. 개발 구성에만 있습니다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Console/DevConsole.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/IServerDebugControl.h"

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
        /** @brief 서버 루프 명령(`pause` · `resume` · `step`)을 이 조종의 명령 등록부에 올립니다. 콘솔 · 원격 채널의 `help` · 자동완성에 다른 명령처럼 보인다. */
        void                    registerLoopCommands();
        static DevCommandResult runPause( const DevCommandRegistration& command, const vector<string>& listArgument );
        static DevCommandResult runResume( const DevCommandRegistration& command, const vector<string>& listArgument );
        static DevCommandResult runStep( const DevCommandRegistration& command, const vector<string>& listArgument );
        /** @brief 루프 명령 줄의 문맥(`_pContext`)에 든 조종입니다. */
        static ServerDebugControl& getControl( const DevCommandRegistration& command );
        /** @brief 지금 멈췄는지와 틱 번호를 알리는 답입니다. */
        DevCommandReply makeStateReply() const;
        /** @brief 토큰(`gv_debugChannelToken`)이 있을 때 디버그 채널을 엽니다. 열지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool openChannel();

    private:
        ServerTickCountDelegate        _tickCount;
        DevCommandRegistrySubsystem    _loopRegistry;          ///< 서버 루프 명령(이 서버의 콘솔에만 있다 — 에디터의 `pause` · `step` 과 이름이 같아 엔진 등록부에 올리지 않는다)
        vector<DevCommandRegistration> _listLoopRegistration;  ///< 루프 명령 줄(올린 뒤에는 바꾸지 않는다)
        vector<Subscription>           _listLoopSubscription;  ///< 위 줄의 등록(등록부보다 먼저 풀린다)
        string                         _helpSuffix;            ///< `getHelpSuffix` 의 글
        optional<DevConsole>           _console;               ///< 개발 콘솔(`startConsole` 이 세우고 `stopConsole` 이 지운다)
        unique_ptr<IStreamTransport>   _transport;             ///< 디버그 채널의 스트림 전송(채널을 종료한 뒤 지운다)
        unique_ptr<DebugChannel>       _channel;               ///< 읽기 중심의 원격 개발 명령 채널(`gv_debugChannelPort` 가 0 이 아닐 때만)
        uint32                         _pendingStepCount{ 0 }; ///< 일시정지 중 더 돌 틱 수(`step N`)
        uint8                          _bPaused         : 1;   ///< 게임 틱을 멈춘다(콘솔, 종료 신호, 네트워크 스레드는 돈다)
        uint8                          _bChannelPending : 1;   ///< 포트는 받았고 토큰을 표준 입력에서 기다린다(`poll` 이 연다)
    };
} // namespace sw
