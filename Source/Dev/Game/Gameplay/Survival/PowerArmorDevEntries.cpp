#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Survival/PowerArmorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kPowerArmorField{};
        template <>
        constexpr PrivateField<&PowerArmorComponent::_charge> kPowerArmorField<struct Charge>{};
    } // namespace

    /**
     * @struct PowerArmorDevEntries
     * @brief `PowerArmorComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PowerArmorDevEntries final : DevEntryExtension<PowerArmorDevEntries, PowerArmorComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Suit.Charge", Tooltip = "Power left in the suit in seconds" )
        float32 getCharge() const { return kPowerArmorField<Charge>.read( getTarget() ); }
    };
} // namespace sw

#include "PowerArmorDevEntries.cpp.gen.inl"
