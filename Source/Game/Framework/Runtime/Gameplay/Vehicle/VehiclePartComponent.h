/**
 * @file VehiclePartComponent.h
 * @brief 차의 부위 하나입니다. 차(`VehicleDamageComponent`)의 자식 오브젝트에 달고, 누적 피해에 따라 메시를 바꾸고 램프를 끄고 떼어 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageSummary.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VehiclePartComponent
     * @brief 부위의 피해 누적과 겉모습입니다. 떼어지는 부위(`_bDetachable`)는 꺼 둔 강체(`RigidBodyComponent`, 비활성)를 두고, 부서지면 차에서 떼어 켭니다.
     * @details 유리 · 범퍼의 조각 파괴는 같은 오브젝트에 `DestructibleComponent` · `FractureComponent` 를 달아 쓴다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Vehicle Part", Tooltip = "Damage stages of a vehicle part (this child object)" )
    class SW_GAME_API VehiclePartComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit VehiclePartComponent( GameObject& owner );
        ~VehiclePartComponent() override = default;

        /** @brief 복원한 피해에 맞춰 메시 · 램프를 다시 세웁니다. */
        void onStateApplied( bool bRestored ) override;

        /** @brief 피해를 더하고 겉모습을 맞춥니다(게임 스레드, 틱 밖). 음수는 무시합니다. 단계가 바뀌었으면 true 입니다. */
        bool addDamage( float32 amount );

        VehiclePartType getType() const { return _type; }
        /** @brief 지금 단계입니다. */
        VehiclePartCondition getStage() const { return VehicleDamageSummary::computeVehiclePartStage( _damage, _dentDamage, _breakDamage ); }
        FUNCTION( Watch = "Vehicle.PartStage", Tooltip = "Damage stage of the vehicle part on target: 0 intact, 1 dented, 2 broken" )
        int32 getStageNumber() const { return static_cast<int32>( getStage() ); }

    private:
        /** @brief 지금 단계에 맞는 메시 · 램프로 맞춥니다. */
        void applyStageVisuals();
        /** @brief 떼어지는 부위를 차에서 떼고 강체를 켭니다. */
        void detach();

    private:
        PROPERTY( Category = "Part", DisplayName = "Type" )
        VehiclePartType _type{ VehiclePartType::Body };
        PROPERTY( Category = "Part", DisplayName = "Dent Damage", Min = 0.0 )
        float32 _dentDamage{ 30.0f };
        PROPERTY( Category = "Part", DisplayName = "Break Damage", Min = 0.0 )
        float32 _breakDamage{ 80.0f };
        PROPERTY( Category = "Part", DisplayName = "Dented Mesh", Tooltip = "Mesh id used from the dented stage on (empty: keep the mesh)" )
        string _dentedMeshID{};

        PROPERTY( RuntimeState, Min = 0 )
        float32 _damage{ 0.0f };
        PROPERTY( Category = "Part", DisplayName = "Detachable" )
        uint8                  _bDetachable : 1;
        [[maybe_unused]] uint8 _reserved    : 7;
    };
} // namespace sw
