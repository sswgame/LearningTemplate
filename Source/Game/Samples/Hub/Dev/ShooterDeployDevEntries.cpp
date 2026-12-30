#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterDeployComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterDeployField{};
        template <>
        constexpr PrivateField<&ShooterDeployComponent::_foundCorpseCount> kShooterDeployField<struct FoundCorpseCount>{};
        template <>
        constexpr PrivateField<&ShooterDeployComponent::_mineUsed> kShooterDeployField<struct MineUsed>{};
        template <>
        constexpr PrivateField<&ShooterDeployComponent::_mineCapacity> kShooterDeployField<struct MineCapacity>{};
        template <>
        constexpr PrivateField<&ShooterDeployComponent::_tripwireUsed> kShooterDeployField<struct TripwireUsed>{};
        template <>
        constexpr PrivateField<&ShooterDeployComponent::_tripwireCapacity> kShooterDeployField<struct TripwireCapacity>{};
    } // namespace

    /**
     * @struct ShooterDeployDevEntries
     * @brief `ShooterDeployComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterDeployDevEntries final : DevEntryExtension<ShooterDeployDevEntries, ShooterDeployComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Shooter.CorpsesFound", Tooltip = "Corpses a living enemy has come across this round" )
        int32 getFoundCorpseCount() const { return kShooterDeployField<FoundCorpseCount>.read( getTarget() ); }
        FUNCTION( Watch = "Shooter.MineCount", Tooltip = "Mines the first shooter player can still place" )
        int32 getMineCount() const { return kShooterDeployField<MineCapacity>.read( getTarget() ) - kShooterDeployField<MineUsed>.read( getTarget() ); }
        FUNCTION( Watch = "Shooter.TripwireCount", Tooltip = "Tripwires the first shooter player can still place" )
        int32 getTripwireCount() const { return kShooterDeployField<TripwireCapacity>.read( getTarget() ) - kShooterDeployField<TripwireUsed>.read( getTarget() ); }
    };
} // namespace sw

#include "ShooterDeployDevEntries.cpp.gen.inl"
