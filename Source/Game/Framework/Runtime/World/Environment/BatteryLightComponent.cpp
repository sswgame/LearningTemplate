/**
 * @file BatteryLightComponent.cpp
 * @brief 전지로 켜는 빛(손전등)입니다. 켜져 있는 동안 전지가 닳고, 다 닳으면 같은 오브젝트의 빛이 꺼집니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Duration.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BatteryLightComponent
     * @brief 같은 오브젝트의 `LightComponent` 를 전지 잔량으로 다룹니다.
     */
    REFLECT( Category = "Environment", DisplayName = "Battery Light", Tooltip = "Flashlight: the light on this object goes out when the battery is empty" )
    class BatteryLightComponent : public Component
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

    BatteryLightComponent::BatteryLightComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void BatteryLightComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &BatteryLightComponent::useStep );
    }

    void BatteryLightComponent::useStep()
    {
        if ( _usedTime >= _batteryTime )
            return;
        _usedTime += kTickInterval;
        if ( _usedTime < _batteryTime )
            return;
        ++_emptyCount;
        LightComponent* const pLight = getOwner().getComponent<LightComponent>();
        if ( pLight != nullptr )
            pLight->setIntensity( 0.0f );
    }
} // namespace sw

#include "BatteryLightComponent.cpp.gen.inl"
