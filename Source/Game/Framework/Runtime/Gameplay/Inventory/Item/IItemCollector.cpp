#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

namespace sw
{
    const GameObject* IItemCollector::findBagObject( const GameObject& target )
    {
        if ( target.findInterface<IItemCollector>() != nullptr )
            return &target;
        const GameObjectManager* pManager          = target.getManager();
        const GameObject*        pControllerObject = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, target ) : nullptr;
        return pControllerObject != nullptr && pControllerObject->findInterface<IItemCollector>() != nullptr ? pControllerObject : nullptr;
    }

    IItemCollector* IItemCollector::findForTarget( const GameObject& target )
    {
        const GameObject* const pBagObject = findBagObject( target );
        return pBagObject != nullptr ? pBagObject->findInterface<IItemCollector>() : nullptr;
    }

    ItemGrantResult IItemCollector::addItemToBag( Inventory* pBag, const hashed_string& item, int32 count )
    {
        if ( pBag == nullptr || pBag->tryAddItem( item, count ) == false )
            return ItemGrantResult::NoRoom;
        return ItemGrantResult::Granted;
    }

    ItemGrantResult IItemCollector::addStackToBag( Inventory* pBag, const InventorySlot& stack )
    {
        return pBag != nullptr && pBag->addStack( stack ) ? ItemGrantResult::Granted : ItemGrantResult::NoRoom;
    }

    ItemGrantResult IItemCollector::addStacksToBag( Inventory* pBag, const vector<InventorySlot>& listStack )
    {
        return pBag != nullptr && pBag->addStacks( listStack ) ? ItemGrantResult::Granted : ItemGrantResult::NoRoom;
    }
} // namespace sw
