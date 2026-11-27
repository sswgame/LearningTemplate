/**
 * @file ModuleManager/Host/IServerDebugControl.h
 * @brief 전용 서버의 개발 조종 — 개발 콘솔(표준 입력의 개발 명령 · gv_*), 디버그 채널(루프백 · 토큰, 개발 명령 원격 실행 S3), 일시정지 · 한 걸음(`pause` · `resume` · `step [N]`), 틱 상한 종료.
 * @details `ServerApp` 이 호스트 서브시스템 `DevConsole` · `DebugChannel` 로 세우고 내리는 협력 객체다(관리 채널 `ServerAdminChannel` 과 같은 자리 — 언리얼 전용 서버의
 *          `-pause` · 원격 콘솔과 같은 쓰임). 지금 틱 번호는 세울 때 받은 델리게이트로 묻는다 — 서버 루프를 모른다.
 *          호스트 개발 계층(`IHostDevLayer.h`)과 같은 모양이다: 창구와 만드는 함수는 배포도 보는 여기에, 구현(`DevTools/Host/ServerDebugControl.cpp` — 개발 콘솔을 쓴다)은 DevTools.dll 에만 있다.
 *          `ServerApp` 은 `if constexpr ( build::kShipping == false )` 한 곳에서 만들고, 배포에서는 버려지는 갈래라 정의가 없어도 링크된다(명령을 받지 않고 틱을 붙잡지 않는다).
 *          예전에는 창구가 DevTools 헤더에 있어 배포 서버가 include 부터 막혔다(`DevToolsAPI.h`). 빈 구현 파일을 두지 않는다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "ModuleManager/ModuleManagerAPI.h"

namespace sw
{
    using ServerTickCountDelegate = Delegate<uint64()>;

    /**
     * @class IServerDebugControl
     * @brief 전용 서버의 개발 조종 창구입니다. 개발 구성의 `ServerDebugControl` 이 구현하고, 배포 서버에는 객체가 없다.
     */
    class IServerDebugControl
    {
    public:
        virtual ~IServerDebugControl() = default;

        /** @brief 표준 입력 `help` 에 덧붙일 글입니다(루프 명령 · 개발 명령). */
        virtual const utf8* getHelpSuffix() const = 0;
        /** @brief 개발 콘솔을 세웁니다(호스트 서브시스템 `DevConsole`). `-gv_serverStartPaused` 면 첫 틱 전에 멈춥니다. */
        virtual void startConsole() = 0;
        /** @brief 개발 콘솔을 지웁니다. 채널을 먼저 닫는다(채널이 콘솔을 부른다). */
        virtual void stopConsole() = 0;
        /** @brief 디버그 채널을 엽니다(`-gv_debugChannelPort` 가 0 이면 아무 일도 하지 않는다). 개발 콘솔 뒤에 연다. 열려고 했는데 못 열면 false 입니다(기동 실패). */
        [[nodiscard]] virtual bool startChannel() = 0;
        /** @brief 채널을 닫습니다. 열지 않았어도 됩니다. */
        virtual void stopChannel() = 0;
        /** @brief 받은 채널 줄을 이 스레드(게임 스레드)에서 실행합니다. 일시정지 중에도 부른다 — 멈춘 상태의 값을 읽는 것이 쓰임이다. */
        virtual void poll() = 0;
        /** @brief 표준 입력 한 줄(일시정지 명령 · 개발 명령)을 처리했으면 true 입니다. 응답과 실패는 로그에 남긴다. */
        [[nodiscard]] virtual bool executeCommand( string_view command ) = 0;
        /** @brief 게임 틱을 돌지 않고 기다려야 하면 true 입니다(멈췄고 남은 `step` 이 없다). */
        virtual bool isHoldingTick() const = 0;
        virtual bool isPaused() const      = 0;
        /** @brief 틱 하나를 끝냈습니다. 멈춘 채 `step` 으로 돈 틱이면 남은 수를 줄이고, 다 돌았으면 알립니다. 틱 상한(`-gv_serverExitAfterTicks`)에 닿았으면 종료를 요청합니다. */
        virtual void onTickFinished() = 0;
    };

    /** @brief 개발 조종을 만듭니다. 정의는 DevTools.dll 에만 있다(`DevTools/Host/ServerDebugControl.cpp`) — `build::kShipping` 이 아닌 갈래에서만 부른다. */
    [[nodiscard]] SW_HOST_DEV_API unique_ptr<IServerDebugControl> makeServerDebugControl( const ServerTickCountDelegate& tickCount );
} // namespace sw
