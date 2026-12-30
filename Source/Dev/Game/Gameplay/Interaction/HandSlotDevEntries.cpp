#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HandSlotComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHandSlotField{};
        template <>
        constexpr PrivateField<&HandSlotComponent::_bHoldingFlashlight> kHandSlotField<struct HoldingFlashlight>{};
    } // namespace

    /**
     * @struct HandSlotDevEntries
     * @brief `HandSlotComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HandSlotDevEntries final : DevEntryExtension<HandSlotDevEntries, HandSlotComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Hands.Flashlight", Tooltip = "1 while the target holds the flashlight, 0 while it holds the weapon" )
        bool isHoldingFlashlight() const { return kHandSlotField<HoldingFlashlight>.read( getTarget() ); }
    };
} // namespace sw

#include "HandSlotDevEntries.cpp.gen.inl"
