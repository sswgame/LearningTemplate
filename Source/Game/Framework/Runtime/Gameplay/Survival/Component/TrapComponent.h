/**
 * @file TrapComponent.h
 * @brief 바닥 함정(덫 · 가시 · 지뢰)입니다. 위협(`ThreatComponent`)이 반경 안으로 들어서면 체력 · 다리를 깎고 한 번씩 닳습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class TrapComponent
     * @brief `_charges` 번 발동하는 함정입니다. 다 쓰면 메시를 숨깁니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Trap", Tooltip = "A floor trap that hurts threats walking into it until its charges run out" )
    class SW_GAME_API TrapComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrapComponent );

        explicit TrapComponent( GameObject& owner );
        ~TrapComponent() override = default;

        void onBeginPlay() override;

        /** @brief 한 번 발동합니다. 남은 횟수가 없으면 false 입니다. */
        [[nodiscard]] bool trigger();
        bool               isArmed() const { return _usedCount < _charges; }
        float32            getRadius() const { return _radius; }
        float32            getDamage() const { return _damage; }
        float32            getLegDamage() const { return _legDamage; }

    private:
        /** @brief 남은 횟수에 맞춰 메시를 보이거나 숨깁니다. */
        void showState();

    private:
        PROPERTY( Category = "Trap", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 0.6f };
        PROPERTY( Category = "Trap", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 0.0f };
        PROPERTY( Category = "Trap", DisplayName = "Leg Damage", Min = 0.0 )
        float32 _legDamage{ 50.0f };
        PROPERTY( Category = "Trap", DisplayName = "Charges", Min = 1 )
        int32 _charges{ 3 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _usedCount{ 0 };
    };
} // namespace sw
