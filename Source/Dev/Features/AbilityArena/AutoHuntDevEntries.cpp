#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/AutoHuntComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAutoHuntField{};
        template <>
        constexpr PrivateField<&AutoHuntComponent::_stopReason> kAutoHuntField<struct StopReason>{};
    } // namespace

    /**
     * @struct AutoHuntDevEntries
     * @brief `AutoHuntComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AutoHuntDevEntries final : DevEntryExtension<AutoHuntDevEntries, AutoHuntComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "AutoHunt.StopReason", Tooltip = "Why the last auto hunt ended" )
        AutoHuntStopReason getStopReason() const { return kAutoHuntField<StopReason>.read( getTarget() ); }
    };
} // namespace sw

#include "AutoHuntDevEntries.cpp.gen.inl"
