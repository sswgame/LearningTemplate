#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kInteractableField{};
        template <>
        constexpr PrivateField<&InteractableComponent::_cooldownLeft> kInteractableField<struct CooldownLeft>{};
    } // namespace

    /**
     * @struct InteractableDevEntries
     * @brief `InteractableComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct InteractableDevEntries final : DevEntryExtension<InteractableDevEntries, InteractableComponent>
    {
        REFLECT_BODY();

        /** @brief 쥔 정의의 사거리(m)입니다. 정의가 없으면 값이 없다(사거리 0 과 가른다). */
        FUNCTION( Watch = "Interaction.HeldMaxDistance", Tooltip = "Max distance (m) of the interaction definition the interactable on target holds" )
        optional<float32> findHeldMaxDistance() const
        {
            const InteractionDef* const pDef = getTarget().getDefinition();
            if ( pDef == nullptr )
                return nullopt;
            return pDef->_maxDistance;
        }
        FUNCTION( Watch = "Interaction.CooldownRemaining", Tooltip = "Seconds left before the interactable on target can be used again" )
        float32 getCooldownRemaining() const { return kInteractableField<CooldownLeft>.read( getTarget() ).getRemaining(); }
    };
} // namespace sw

#include "InteractableDevEntries.cpp.gen.inl"
