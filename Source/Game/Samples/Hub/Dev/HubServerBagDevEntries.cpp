#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Samples/Hub/Online/HubServerBagComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct HubServerBagDevEntries
     * @brief `HubServerBagComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HubServerBagDevEntries final : DevEntryExtension<HubServerBagDevEntries, HubServerBagComponent>
    {
        REFLECT_BODY();

        /** @brief 가방에 든 정의 @p itemID 의 서버 장비 개체 수입니다. */
        FUNCTION( Watch = "Hub.OnlineBag", Tooltip = "Server equipment of the item key held in the bag" )
        int32 countServerItems( const hashed_string& itemID ) const
        {
            const Inventory* const pBag = getTarget().findBag();
            if ( pBag == nullptr )
                return 0;
            int32 count = 0;
            for ( int32 slot = 0; slot < pBag->getSlotCount(); ++slot )
            {
                const InventorySlot& held = pBag->getSlot( slot );
                count += held.isServerItem() && held._itemID == itemID ? 1 : 0;
            }
            return count;
        }
    };
} // namespace sw

#include "HubServerBagDevEntries.cpp.gen.inl"
