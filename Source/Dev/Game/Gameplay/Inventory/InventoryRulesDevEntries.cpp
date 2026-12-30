#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryRulesComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kInventoryRulesField{};
        template <>
        constexpr PrivateField<&InventoryRulesComponent::_tier> kInventoryRulesField<struct Tier>{};
    } // namespace

    /**
     * @struct InventoryRulesDevEntries
     * @brief `InventoryRulesComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct InventoryRulesDevEntries final : DevEntryExtension<InventoryRulesDevEntries, InventoryRulesComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 과적 단계입니다(0 은 과적 아님). */
        FUNCTION( Watch = "Inventory.EncumbranceTier", Tooltip = "Current encumbrance tier of the bag on target (0: not encumbered)" )
        int32 getEncumbranceTier() const { return kInventoryRulesField<Tier>.read( getTarget() ); }
        /** @brief 가방의 지금 칸 수입니다. 가방이 없으면 0 입니다. */
        FUNCTION( Watch = "Inventory.SlotCount", Tooltip = "Slot count of the bag on target" )
        int32 countSlots() const
        {
            const Inventory* const pBag = findBag();
            return pBag != nullptr ? pBag->getSlotCount() : 0;
        }
        /** @brief 자리가 없어 넘친 아이템 칸 수입니다. */
        FUNCTION( Watch = "Inventory.OverflowCount", Tooltip = "Item stacks of the bag on target that did not fit into a slot" )
        int32 countOverflow() const
        {
            const Inventory* const pBag = findBag();
            return pBag != nullptr ? static_cast<int32>( pBag->getOverflow().size() ) : 0;
        }

    private:
        const Inventory* findBag() const { return ReflectedMethod<const Inventory*()>::call( getTarget(), "findBag" ); }
    };
} // namespace sw

#include "InventoryRulesDevEntries.cpp.gen.inl"
