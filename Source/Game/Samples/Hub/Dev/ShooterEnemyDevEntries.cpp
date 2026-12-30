#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterEnemyField{};
        template <>
        constexpr PrivateField<&ShooterEnemyComponent::_healthStateMachine> kShooterEnemyField<struct HealthStateMachineValue>{};
    } // namespace

    /**
     * @struct ShooterEnemyDevEntries
     * @brief `ShooterEnemyComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterEnemyDevEntries final : DevEntryExtension<ShooterEnemyDevEntries, ShooterEnemyComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Shooter.EnemyHealth", Tooltip = "Health of the shooter enemy on target" )
        float32 getHealth() const { return kShooterEnemyField<HealthStateMachineValue>.read( getTarget() ).getHealth(); }
    };
} // namespace sw

#include "ShooterEnemyDevEntries.cpp.gen.inl"
