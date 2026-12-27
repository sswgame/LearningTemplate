/**
 * @file HeistHireComponent.h
 * @brief 강도 동료를 고용하는 볼륨입니다. 비용 · 역할 · 몫은 목표(`HeistTargetComponent`)의 동료 목록이 듭니다.
 */
#pragma once
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HeistHireComponent
     * @brief 활성자가 들어오면 `_target` 목표의 `_member` 동료를 고용합니다. 고용했을 때만 진입 동작(`_onEnter`)이 돕니다.
     * @details 거절(이미 고용 · 같은 역할 · 몫 상한 · 돈 부족 · 이미 턴 목표)은 아무것도 바꾸지 않습니다. 다시 시도할 수 있게 `_bOnce` 를 끄고 둡니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Heist Hire", Tooltip = "Hires one crew member of a heist target for money" )
    class SW_GAME_API HeistHireComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit HeistHireComponent( GameObject& owner );
        ~HeistHireComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Category = "Heist", DisplayName = "Target", Tooltip = "Object with the HeistTargetComponent that lists the crew" )
        GameObjectHandle _target{};
        PROPERTY( Category = "Heist", DisplayName = "Member", Tooltip = "Flag of the crew member to hire" )
        FlagName _member{};
    };
} // namespace sw
