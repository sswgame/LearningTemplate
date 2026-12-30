#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterBodyMovementField{};
        template <>
        constexpr PrivateField<&ShooterBodyMovementComponent::_verticalSpeed> kShooterBodyMovementField<struct VerticalSpeed>{};
    } // namespace

    /**
     * @struct ShooterBodyMovementDevEntries
     * @brief `ShooterBodyMovementComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterBodyMovementDevEntries final : DevEntryExtension<ShooterBodyMovementDevEntries, ShooterBodyMovementComponent>
    {
        REFLECT_BODY();

        /** @brief 몸 속도(수평 걸음 + 수직, m/s)입니다. 슈터 몸은 물리 바디 없이 운동학으로 걸어 엔진 감시 값 `Object.Speed`(강체 · 캐릭터 컨트롤러)가 보지 못한다. */
        FUNCTION( Watch = "Shooter.BodySpeed", Tooltip = "Speed of the shooter body on target (walk plus vertical, m/s)" )
        float32 computeBodySpeed() const { return float3{ getTarget().getMoveVelocity()._x, kShooterBodyMovementField<VerticalSpeed>.read( getTarget() ), getTarget().getMoveVelocity()._z }.getLength(); }
    };
} // namespace sw

#include "ShooterBodyMovementDevEntries.cpp.gen.inl"
