/**
 * @file TickableGameInstanceSubsystem.h
 * @brief 게임 인스턴스가 프레임마다 부르고 상태 스냅숏의 앞뒤를 알리는 서브시스템의 바탕과, 게임 하나의 클라이언트 전용 · 개발 전용 부분(`IGameClientSubsystem` · `IGameDevSubsystem`)입니다.
 * @details 게임의 `Client/` · `Dev/` 소스가 .cpp 한 줄로 등록한다: `SW_MODULE_SUBSYSTEM( GameInstance, HubClientSubsystem, IGameClientSubsystem );`. 게임 인스턴스가 게임 기능을 켠 뒤
 *          첫 씬을 열기 전에 세우고 파생의 `onShutdown` 앞에 내린다(`GameInstance::startInstance` · `shutdown`). 공유 게임 코드는 그 형식을 모르고, 그 소스를 짓지 않는 구성
 *          (전용 서버 · 배포)에는 등록 줄이 없어 게임은 그 부분 없이 선다. 언리얼 게임 모듈의 `ClientOnly` · `DeveloperTool` 서브모듈이 `UGameInstanceSubsystem` 을 더하는 것과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    /** @class TickableGameInstanceSubsystem @brief 게임 인스턴스의 프레임 · 상태 스냅숏 알림을 받는 서브시스템의 바탕입니다. 게임 스레드에서 부릅니다. */
    class TickableGameInstanceSubsystem : public GameInstanceSubsystem
    {
    public:
        static constexpr bool kPublishedByMany = true; ///< 같은 인터페이스로 여럿이 등록해도 모두 불린다(`SubsystemCollection::visitMounted`)

        /** @brief 게임 갱신(`GameInstance::update`)마다 파생의 `onUpdate` 뒤에 부릅니다. */
        virtual void update( GameSeconds deltaTime ) = 0;
        /** @brief 상태 스냅숏을 만들기 직전입니다(절차로 만든 오브젝트를 걷는다). */
        virtual void onBeforeStateSerialize() {}
        /** @brief 상태 복원이 씬을 바꾼 뒤입니다(걷은 것을 다시 만든다). */
        virtual void onAfterStateDeserialize() {}
    };

    /** @class IGameClientSubsystem @brief 게임 하나의 클라이언트 전용 부분(그리는 벤치 · 렌더 확장 시연)입니다. 프레임마다 개발 전용 부분보다 먼저 불립니다. */
    class IGameClientSubsystem : public TickableGameInstanceSubsystem
    {
    public:
        /** @brief 초기화에서 첫 씬 대신 자기 장면을 띄웠으면 true 입니다. 게임 인스턴스가 첫 씬을 요청하지 않습니다. */
        [[nodiscard]] virtual bool hasOwnFirstScene() const = 0;
    };

    /** @class IGameDevSubsystem @brief 게임 하나의 개발 전용 부분(움직임 기록 · 자동 플레이 조종)입니다. 런타임 파일이 테스트용 전역 변수를 직접 읽지 않게 이 부분이 읽습니다. */
    class IGameDevSubsystem : public TickableGameInstanceSubsystem
    {
    };
} // namespace sw
