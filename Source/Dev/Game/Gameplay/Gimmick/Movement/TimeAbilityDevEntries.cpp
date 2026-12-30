#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TimeAbilityComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTimeAbilityField{};
        template <>
        constexpr PrivateField<&TimeAbilityComponent::_mode> kTimeAbilityField<struct Mode>{};
        template <>
        constexpr PrivateField<&TimeAbilityComponent::_charge> kTimeAbilityField<struct Charge>{};
    } // namespace

    /**
     * @struct TimeAbilityDevEntries
     * @brief `TimeAbilityComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct TimeAbilityDevEntries final : DevEntryExtension<TimeAbilityDevEntries, TimeAbilityComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "TimeAbility.Mode", Tooltip = "Idle, Frozen or Rewinding" )
        string describeMode() const { return string{ EnumNameCache::getEnumName( kTimeAbilityField<Mode>.read( getTarget() ) ) }; }
        FUNCTION( Watch = "TimeAbility.Charge", Tooltip = "Stored impulse magnitude while frozen (N s)" )
        float32 getChargeMagnitude() const { return kTimeAbilityField<Charge>.read( getTarget() ).getMagnitude(); }
    };
} // namespace sw

#include "TimeAbilityDevEntries.cpp.gen.inl"
