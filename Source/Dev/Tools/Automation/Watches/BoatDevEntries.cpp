#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Environment/Water/BoatComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kBoatEntryField{};
        template <>
        constexpr PrivateField<&BoatComponent::_arrRollPeak> kBoatEntryField<struct BoatRollPeak>{};
        template <>
        constexpr PrivateField<&BoatComponent::_arrPitchPeak> kBoatEntryField<struct BoatPitchPeak>{};
    } // namespace

    /** @struct BoatDevEntries @brief 배의 감시 값입니다. 기울기 최댓값은 최근 `kPeakWindowSeconds` ~ 그 두 배 동안의 것이다. */
    REFLECT()
    struct BoatDevEntries final : DevEntryExtension<BoatDevEntries, BoatComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Boat.SailForce", Tooltip = "Forward force (N) the sail of the boat on target gave in the last physics step" )
        float32 getSailForce() const { return getTarget().getState()._sailForce; }
        FUNCTION( Watch = "Boat.RollPeak", Tooltip = "Largest roll (rad) of the boat on target over the last 4-8 seconds" )
        float32 getRollPeak() const
        {
            const auto& arrPeak = kBoatEntryField<BoatRollPeak>.read( getTarget() );
            return MathUtil::max( arrPeak[0], arrPeak[1] );
        }
        FUNCTION( Watch = "Boat.PitchPeak", Tooltip = "Largest pitch (rad) of the boat on target over the last 4-8 seconds" )
        float32 getPitchPeak() const
        {
            const auto& arrPeak = kBoatEntryField<BoatPitchPeak>.read( getTarget() );
            return MathUtil::max( arrPeak[0], arrPeak[1] );
        }
    };
} // namespace sw

#include "BoatDevEntries.cpp.gen.inl"
