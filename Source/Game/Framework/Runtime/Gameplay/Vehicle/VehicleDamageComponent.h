/**
 * @file VehicleDamageComponent.h
 * @brief 차 한 대의 손상입니다. 차 몸에 맞은 피해를 맞은 점에 가까운 부위(자식 오브젝트의 `VehiclePartComponent`)에 주고, 엔진 · 조향 · 바퀴 손상을 주행에 먹입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageSummary.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class VehiclePartComponent;

    /**
     * @class VehicleDamageComponent
     * @brief 차 몸의 맞음 받는 쪽(`IHittable`)입니다. 부위에는 콜라이더가 없어 총알 · 폭발은 차 몸에 맞고, 여기서 가장 가까운 부위로 나눕니다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Vehicle Damage", Tooltip = "Routes hits to the vehicle's parts and lowers driving performance" )
    class SW_GAME_API VehicleDamageComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit VehicleDamageComponent( GameObject& owner );
        ~VehicleDamageComponent() override = default;

        /** @brief 복원한 손상을 차에 다시 먹입니다. */
        void onStateApplied( bool bRestored ) override;

        /** @brief 맞은 점에서 가장 가까운 부위에 피해를 줍니다(`HitReceiverPort`). */
        void receiveHit( const HitInfo& hit );
        /** @brief 이름이 @p partName 인 자식 부위에 피해를 줍니다. 그런 부위가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "vehicle.damage", Tooltip = "Damage the named part of the vehicle on the object" )
        bool damagePart( const hashed_string& partName, float32 amount );

    private:
        /** @brief 부위 하나에 피해를 주고, 단계가 바뀌면 주행 손상에 더해 차에 먹입니다. */
        void damage( VehiclePartComponent& part, float32 amount );
        /** @brief 지금 손상을 같은 오브젝트의 차 · 램프에 먹입니다. */
        void applyToVehicle();

    private:
        PROPERTY( RuntimeState )
        VehiclePartCondition _engineStage{ VehiclePartCondition::Intact };
        PROPERTY( RuntimeState )
        VehiclePartCondition _steeringStage{ VehiclePartCondition::Intact };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _brokenLeftWheels{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _brokenRightWheels{ 0 };

        PROPERTY( Interface = IHittable )
        HitReceiverPort<VehicleDamageComponent> _hitReceiverPort{ *this };
    };
} // namespace sw
