/**
 * @file VehicleDamageSummary.h
 * @brief 차의 부위 손상 규칙입니다. 부위마다 누적 피해가 단계(온전 → 찌그러짐 → 부서짐)를 정하고, 엔진 · 조향 · 바퀴 부위의 단계가 주행 성능을 낮춘다.
 * @details 연속 변형(연체)은 비용 때문에 두지 않는다. 상용 차 에셋처럼 부위별 단계와 메시 교체 · 분리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct VehicleDriveModifier;

    /** @brief 부위 종류입니다. 엔진 · 조향 · 바퀴만 주행에 영향을 줍니다. */
    ENUM()
    enum class VehiclePartType : uint8
    {
        Body = 0, ///< 범퍼 · 문 · 유리 같은 겉 부위
        Lamp,
        Engine,
        Steering,
        Wheel,
    };

    /** @brief 부위의 손상 단계입니다. */
    ENUM()
    enum class VehiclePartCondition : uint8
    {
        Intact = 0,
        Dented, ///< 찌그러짐(메시 교체, 램프는 꺼진다)
        Broken, ///< 부서짐(떼어지는 부위는 강체로 떨어진다)
    };

    /** @struct VehicleDamageSummary @brief 차 한 대의 주행에 영향을 주는 손상 모음입니다. */
    struct VehicleDamageSummary
    {
        VehiclePartCondition _engineStage{ VehiclePartCondition::Intact };
        VehiclePartCondition _steeringStage{ VehiclePartCondition::Intact };
        int32                _brokenLeftWheels{ 0 };
        int32                _brokenRightWheels{ 0 };

        /** @brief 이 손상이 운전 입력에 먹이는 값입니다. */
        [[nodiscard]] SW_GAME_API VehicleDriveModifier computeDriveModifier() const;

        /** @brief 누적 피해가 정하는 단계입니다. 부서짐 문턱이 먼저입니다. */
        [[nodiscard]] static constexpr VehiclePartCondition computeVehiclePartStage( float32 damage, float32 dentDamage, float32 breakDamage )
        {
            if ( damage >= breakDamage )
                return VehiclePartCondition::Broken;
            return damage >= dentDamage ? VehiclePartCondition::Dented : VehiclePartCondition::Intact;
        }
    };
} // namespace sw
