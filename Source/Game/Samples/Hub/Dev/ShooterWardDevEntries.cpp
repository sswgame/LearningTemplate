#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterWardComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterWardField{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_allyHealth> kShooterWardField<struct AllyHealth>{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_guardianHealth> kShooterWardField<struct GuardianHealth>{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_finisherCount> kShooterWardField<struct FinisherCount>{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_power> kShooterWardField<struct Power>{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_charges> kShooterWardField<struct Charges>{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_hack> kShooterWardField<struct Hack>{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_spineLit> kShooterWardField<struct SpineLit>{};
        template <>
        constexpr PrivateField<&ShooterWardComponent::_fate> kShooterWardField<struct Fate>{};
    } // namespace

    /**
     * @struct ShooterWardDevEntries
     * @brief `ShooterWardComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterWardDevEntries final : DevEntryExtension<ShooterWardDevEntries, ShooterWardComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Ward.AllyState", Tooltip = "LifeState name of the downed ally" )
        LifeState getAllyState() const { return kShooterWardField<AllyHealth>.read( getTarget() ).getState(); }
        FUNCTION( Watch = "Ward.GuardianState", Tooltip = "LifeState name of the guardian" )
        LifeState getGuardianState() const { return kShooterWardField<GuardianHealth>.read( getTarget() ).getState(); }
        FUNCTION( Watch = "Ward.GuardianHealth", Tooltip = "Guardian health" )
        float32 getGuardianHealth() const { return kShooterWardField<GuardianHealth>.read( getTarget() ).getHealth(); }
        FUNCTION( Watch = "Ward.GuardianHostile", Tooltip = "1 once the guardian attacks" )
        bool isGuardianHostile() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bHostile" ); }
        FUNCTION( Watch = "Ward.FinisherReady", Tooltip = "1 while the guardian can be finished" )
        bool isFinisherReady() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bFinisherReady" ); }
        FUNCTION( Watch = "Ward.Finishers", Tooltip = "Finishers performed" )
        int32 getFinisherCount() const { return kShooterWardField<FinisherCount>.read( getTarget() ); }
        FUNCTION( Watch = "Ward.Power", Tooltip = "ShooterWardPower name of the selected power" )
        ShooterWardPower getPower() const { return kShooterWardField<Power>.read( getTarget() ); }
        FUNCTION( Watch = "Ward.Charges", Tooltip = "Power charges left" )
        int32 getCharges() const { return kShooterWardField<Charges>.read( getTarget() ); }
        FUNCTION( Watch = "Ward.HackState", Tooltip = "RunState name of the terminal puzzle" )
        RunState getHackState() const { return kShooterWardField<Hack>.read( getTarget() ).getState(); }
        FUNCTION( Watch = "Ward.DoorOpen", Tooltip = "1 once the hacked door has opened" )
        bool isDoorOpen() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bDoorOpen" ); }
        FUNCTION( Watch = "Ward.Otherworld", Tooltip = "1 while the otherworld is active" )
        bool isOtherworld() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bOtherworld" ); }
        FUNCTION( Watch = "Ward.SpineLit", Tooltip = "Lit health segments worn on the body" )
        int32 getSpineLit() const { return kShooterWardField<SpineLit>.read( getTarget() ); }
        FUNCTION( Watch = "Ward.Fate", Tooltip = "0 undecided, 1 the child was rescued, 2 harvested" )
        int32 getFate() const { return kShooterWardField<Fate>.read( getTarget() ); }
    };
} // namespace sw

#include "ShooterWardDevEntries.cpp.gen.inl"
