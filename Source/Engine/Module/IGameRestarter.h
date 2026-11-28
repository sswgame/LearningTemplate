/**
 * @file Engine/Module/IGameRestarter.h
 * @brief 호스트(App · Server)가 엔진에 내주는 게임 재시작 창구 `IGameRestarter` 입니다.
 * @details 호스트는 엔진 범위의 부모인 호스트 범위에 이 인터페이스를 구현한 모듈 관리자(`GameModuleManager`)를 건다(`HostLaunch::addGameHostSubsystem`).
 *          엔진은 게임 인스턴스를 어떻게 만들고 내리는지 모르고, 호스트가 있으면 부르고 없으면(테스트 하네스) 건너뜁니다.
 *          구현이 엔진이 보지 않는 ModuleManager 에 있어 창구로 둔다.
 */
#pragma once
#include "Core/Delegate/Delegate.h"

namespace sw
{
    /**
     * @class IGameRestarter
     * @brief 게임 인스턴스를 상태 복원 없이 내리고, 활성 씬을 닫은 뒤 새로 만듭니다(프로세스 기동과 같은 빈 자리).
     * @details 시나리오 체인이 단계마다 게임의 기동 흐름을 처음부터 다시 돌게 합니다.
     *          언리얼 PIE 가 플레이마다 새 GameInstance 를 만드는 것과 같다 — 앞 단계의 게임 상태가 다음 단계로 새지 않는다.
     */
    class IGameRestarter
    {
    public:
        virtual ~IGameRestarter() = default;

        /** @brief 앞 인스턴스 · 씬 · 인스턴스 수명 상태가 모두 사라지고 새 인스턴스가 서기 전에 불립니다. */
        using GameInstanceEndedDelegate = Delegate<void()>;

        /**
         * @brief 게임을 처음부터 다시 시작합니다. 새 인스턴스의 초기화가 기동 때처럼 첫 씬을 요청하고 · 벤치를 세운다. 게임 스레드에서만 부릅니다.
         * @return 게임 인스턴스가 없었거나 새로 만들지 못했으면 false 입니다(그러면 게임이 없다).
         */
        [[nodiscard]] virtual bool restartGame( const GameInstanceEndedDelegate& onInstanceEnded ) = 0;
    };
} // namespace sw
