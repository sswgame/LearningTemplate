#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct TamingRosterDevEntries
     * @brief `TamingRosterComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct TamingRosterDevEntries final : DevEntryExtension<TamingRosterDevEntries, TamingRosterComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령 — 이름의 생물을 `store` 합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.store", Tooltip = "Store the named tamed creature of this owner" )
        bool storeByName( const hashed_string& creatureName )
        {
            GameObjectManager* const pManager  = getTarget().findMutableManager();
            GameObject* const        pCreature = pManager != nullptr ? pManager->findGameObjectByName( creatureName ) : nullptr;
            return pCreature != nullptr && getTarget().store( *pCreature );
        }
    };
} // namespace sw

#include "TamingRosterDevEntries.cpp.gen.inl"
