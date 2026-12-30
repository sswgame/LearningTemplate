#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HeistTargetComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHeistTargetField{};
        template <>
        constexpr PrivateField<&HeistTargetComponent::_attemptCount> kHeistTargetField<struct AttemptCount>{};
    } // namespace

    /**
     * @struct HeistTargetDevEntries
     * @brief `HeistTargetComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HeistTargetDevEntries final : DevEntryExtension<HeistTargetDevEntries, HeistTargetComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Heist.Attempts", Tooltip = "Heists tried on this target" )
        int32 getAttemptCount() const { return kHeistTargetField<AttemptCount>.read( getTarget() ); }
    };
} // namespace sw

#include "HeistTargetDevEntries.cpp.gen.inl"
