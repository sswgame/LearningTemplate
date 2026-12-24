/**
 * @file BatteryLightComponent.h
 * @brief 전지로 켜는 빛(손전등)입니다. 켜져 있는 동안 전지가 닳고, 다 닳으면 같은 오브젝트의 빛이 꺼집니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BatteryLightComponent
     * @brief 같은 오브젝트의 `LightComponent` 를 전지 잔량으로 다룹니다.
     */
    REFLECT( Category = "Environment", DisplayName = "Battery Light", Tooltip = "Flashlight: the light on this object goes out when the battery is empty" )
    class SW_GAME_API BatteryLightComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit BatteryLightComponent( GameObject& owner );
        ~BatteryLightComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        void useStep();

    private:
        PROPERTY( Category = "Battery Light", DisplayName = "Battery Time", Min = 0.01, Units = s, Tooltip = "How long a full battery lasts" )
        Duration _batteryTime{ Duration::fromSeconds( 120 ) };

        PROPERTY( RuntimeState, Category = "Battery Light", DisplayName = "Used Time", Tooltip = "Runtime", Units = s )
        Duration _usedTime{};
        PROPERTY( RuntimeState, Category = "Battery Light", DisplayName = "Empty Count", Tooltip = "Runtime, times the battery ran out" )
        int32 _emptyCount{ 0 };
    };
} // namespace sw
