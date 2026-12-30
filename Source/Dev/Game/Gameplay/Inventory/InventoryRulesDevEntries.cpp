#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryRulesComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct InventoryRulesDevEntries
     * @brief `InventoryRulesComponent` 의 감시 값입니다. 값은 그 형식의 공개 함수가 낸다.
     */
    REFLECT()
    struct InventoryRulesDevEntries final : DevEntryExtension<InventoryRulesDevEntries, InventoryRulesComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Inventory.EncumbranceTier", Tooltip = "Current encumbrance tier of the bag on target (0: not encumbered)" )
        int32 getEncumbranceTier() const { return getTarget().getEncumbranceTier(); }
        FUNCTION( Watch = "Inventory.SlotCount", Tooltip = "Slot count of the bag on target" )
        int32 countSlots() const { return getTarget().countSlots(); }
        FUNCTION( Watch = "Inventory.OverflowCount", Tooltip = "Item stacks of the bag on target that did not fit into a slot" )
        int32 countOverflow() const { return getTarget().countOverflow(); }
    };
} // namespace sw

#include "InventoryRulesDevEntries.cpp.gen.inl"
