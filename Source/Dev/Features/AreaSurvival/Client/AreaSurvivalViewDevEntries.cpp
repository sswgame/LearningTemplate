#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/Client/AreaSurvivalViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAreaSurvivalViewField{};
        template <>
        constexpr PrivateField<&GameModeViewComponent::_hudViewModel> kAreaSurvivalViewField<struct HUDViewModel>{};
    } // namespace

    /**
     * @struct AreaSurvivalViewDevEntries
     * @brief `AreaSurvivalViewComponent` 의 감시 값입니다. 읽는 것은 개발 도구뿐이다.
     */
    REFLECT()
    struct AreaSurvivalViewDevEntries final : DevEntryExtension<AreaSurvivalViewDevEntries, AreaSurvivalViewComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "AreaSurvival.HUD", Tooltip = "1 once the HUD lines are written" )
        int32 getHUDShown() const { return kAreaSurvivalViewField<HUDViewModel>.read( getTarget() ) != nullptr ? 1 : 0; }
    };
} // namespace sw

#include "AreaSurvivalViewDevEntries.cpp.gen.inl"
