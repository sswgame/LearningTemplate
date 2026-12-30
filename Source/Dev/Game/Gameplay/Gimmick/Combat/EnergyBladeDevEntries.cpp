#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/EnergyBladeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kEnergyBladeField{};
        template <>
        constexpr PrivateField<&EnergyBladeComponent::_health> kEnergyBladeField<struct Health>{};
    } // namespace

    /**
     * @struct EnergyBladeDevEntries
     * @brief `EnergyBladeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct EnergyBladeDevEntries final : DevEntryExtension<EnergyBladeDevEntries, EnergyBladeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Blade.Health", Tooltip = "Health of the blade wielder" )
        float32 getHealth() const { return kEnergyBladeField<Health>.read( getTarget() ).getHealth(); }
    };
} // namespace sw

#include "EnergyBladeDevEntries.cpp.gen.inl"
