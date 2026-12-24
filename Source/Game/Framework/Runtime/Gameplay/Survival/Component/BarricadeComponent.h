/**
 * @file BarricadeComponent.h
 * @brief 문 · 창 바리케이드와 방벽입니다. 위협(`ThreatComponent`)이 막히면 부수고, 사람이 수리합니다.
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
     * @class BarricadeComponent
     * @brief 반경 `_radius` 를 막는 내구도 벽입니다. 내구도가 0 이면 지나갈 수 있고 메시를 숨깁니다. 수리하면 다시 막습니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Barricade", Tooltip = "A breakable wall or door that blocks threats until its health runs out" )
    class SW_GAME_API BarricadeComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( BarricadeComponent );

        explicit BarricadeComponent( GameObject& owner );
        ~BarricadeComponent() override = default;

        void onBeginPlay() override;

        /** @brief 내구도를 @p amount 만큼 깎습니다(0 아래로 가지 않는다). */
        void damage( float32 amount );
        /** @brief 내구도를 @p amount 만큼 고칩니다(최대까지). */
        void    repair( float32 amount );
        bool    isStanding() const { return _damageTaken < _maxHealth; }
        float32 getRadius() const { return _radius; }

    private:
        /** @brief 서 있는지에 맞춰 메시를 보이거나 숨깁니다. */
        void showState();

    private:
        PROPERTY( Category = "Barricade", DisplayName = "Max Health", Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Category = "Barricade", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 1.0f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _damageTaken{ 0.0f }; ///< 내구도는 `_maxHealth - _damageTaken` 이라 시작 값을 따로 맞추지 않는다
    };
} // namespace sw
