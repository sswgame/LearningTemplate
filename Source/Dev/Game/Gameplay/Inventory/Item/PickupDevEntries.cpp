#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct PickupDevEntries
     * @brief `PickupComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PickupDevEntries final : DevEntryExtension<PickupDevEntries, PickupComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령 `pickup.give <object> <target>` — 이름 @p targetName 의 오브젝트가 이 조각을 줍습니다(`giveTo`). 시나리오가 입력 없이 줍기를 만든다. */
        FUNCTION( DevCommand = "pickup.give", Tooltip = "Make the named object pick this world item up" )
        bool giveToNamed( const hashed_string& targetName )
        {
            GameObjectManager* const pManager = getTarget().findMutableManager();
            const GameObject* const  pTarget  = pManager != nullptr ? pManager->findGameObjectByName( targetName ) : nullptr;
            return pTarget != nullptr && ReflectedMethod<bool( const GameObject& )>::call( getTarget(), "giveTo", *pTarget );
        }
    };
} // namespace sw

#include "PickupDevEntries.cpp.gen.inl"
