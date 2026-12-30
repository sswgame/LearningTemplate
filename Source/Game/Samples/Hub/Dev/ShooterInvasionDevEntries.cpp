#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterInvasionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterInvasionField{};
        template <>
        constexpr PrivateField<&ShooterInvasionComponent::_warningCount> kShooterInvasionField<struct WarningCount>{};
        template <>
        constexpr PrivateField<&ShooterInvasionComponent::_invasion> kShooterInvasionField<struct Invasion>{};
        template <>
        constexpr PrivateField<&ShooterInvasionComponent::_shotCount> kShooterInvasionField<struct ShotCount>{};
    } // namespace

    /**
     * @struct ShooterInvasionDevEntries
     * @brief `ShooterInvasionComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterInvasionDevEntries final : DevEntryExtension<ShooterInvasionDevEntries, ShooterInvasionComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Shooter.InvasionWarnings", Tooltip = "Warnings given to the player this round" )
        int32 getWarningCount() const { return kShooterInvasionField<WarningCount>.read( getTarget() ); }
        FUNCTION( Watch = "Shooter.InvasionState", Tooltip = "0 dormant, 1 warning, 2 sniper in the round, 3 sniper down" )
        int32 getStateCode() const { return static_cast<int32>( kShooterInvasionField<Invasion>.read( getTarget() )._state ); }
        FUNCTION( Watch = "Shooter.InvaderShots", Tooltip = "Shots the invading sniper fired this round" )
        int32 getShotCount() const { return kShooterInvasionField<ShotCount>.read( getTarget() ); }
    };
} // namespace sw

#include "ShooterInvasionDevEntries.cpp.gen.inl"
