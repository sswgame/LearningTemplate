/**
 * @file ParallelSwitchComponent.h
 * @brief 닿으면 대상 오브젝트를 끄는 스위치입니다. 인과의 원인을 없애는 자리에 둡니다(`ParallelCausalityComponent` 가 맞은편에 옮긴다).
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ParallelSwitchComponent
     * @brief 활성자가 들어오면 `_target` 을 끕니다. 서버가 판정합니다(세계 상태를 바꾼다).
     */
    REFLECT( Category = "Parallel", DisplayName = "Parallel Switch", Tooltip = "Turns the target object off when an activator enters" )
    class SW_KIT_API ParallelSwitchComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit ParallelSwitchComponent( GameObject& owner );
        ~ParallelSwitchComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Required, Category = "Parallel", DisplayName = "Target" )
        GameObjectHandle _target{};
    };
} // namespace sw
