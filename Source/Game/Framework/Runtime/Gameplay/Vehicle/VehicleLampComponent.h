/**
 * @file VehicleLampComponent.h
 * @brief 램프 하나입니다. 차(`VehicleLampControlComponent`)의 자식 오브젝트에 달고, 그 차의 깃발에 맞춰 자기 오브젝트의 메시(인스턴스 사용자 값 0)와 빛을 켜고 끕니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLamp.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VehicleLampComponent
     * @brief 램프 오브젝트의 표시입니다. 메시는 `instance_custom_color` 머티리얼처럼 사용자 값 0 을 색으로 읽는 것을 쓴다(켜짐 `_onColor`, 꺼짐 그 어두운 값).
     * @details 깨진 램프(`setBroken`)는 늘 꺼져 있다. 방향지시등은 `_blinkPeriod` 로 깜빡인다. 다른 오브젝트(차)를 읽어 틱 뒤에 적용한다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Vehicle Lamp", Tooltip = "Lights this child object of a vehicle according to the vehicle's lamp flags" )
    class SW_GAME_API VehicleLampComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit VehicleLampComponent( GameObject& owner );
        ~VehicleLampComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 지금 켜져 있으면 true 입니다(방향지시등의 깜빡임은 켜진 것으로 친다). */
        FUNCTION( Watch = "Vehicle.LampLit", Tooltip = "The lamp on target is lit" )
        bool isLit() const { return _bLit == SW_TRUE; }
        /** @brief 램프를 깨거나 고칩니다. */
        void setBroken( bool bBroken ) { _bBroken = bBroken ? SW_TRUE : SW_FALSE; }
        bool isBroken() const { return _bBroken == SW_TRUE; }

    private:
        /** @brief 부모 차의 깃발을 읽어 자기 오브젝트의 메시 · 빛에 적용합니다(틱 뒤). */
        void apply();

    private:
        PROPERTY( Category = "Lamp", DisplayName = "Lamp" )
        VehicleLamp _lamp{ VehicleLamp::Headlight };
        PROPERTY( Category = "Lamp", DisplayName = "On Color", Tooltip = "Instance custom value 0 of the lamp mesh when lit" )
        float4 _onColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Category = "Lamp", DisplayName = "Off Brightness", Min = 0.0, Max = 1.0 )
        float32 _offBrightness{ 0.2f };
        PROPERTY( Category = "Lamp", DisplayName = "Light Intensity", Min = 0.0, Tooltip = "Intensity of a light on this object while lit" )
        float32 _lightIntensity{ 4.0f };
        PROPERTY( Category = "Lamp", DisplayName = "Blink Period", Min = 0.1, Tooltip = "Turn signals only", Units = s )
        float32 _blinkPeriod{ 0.7f };

        PROPERTY( RuntimeState, Min = 0 )
        float32 _blinkTime{ 0.0f };
        PROPERTY( RuntimeState )
        uint8 _bBroken : 1;
        PROPERTY( Transient )
        uint8                  _bLit     : 1;
        [[maybe_unused]] uint8 _reserved : 6;
    };
} // namespace sw
