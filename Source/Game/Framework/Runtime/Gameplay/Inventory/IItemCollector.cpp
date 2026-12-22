#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/IItemCollector.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

namespace sw
{
    IItemCollector* IItemCollector::findForTarget( const GameObject& target )
    {
        IItemCollector* pOwn = target.findInterface<IItemCollector>();
        if ( pOwn != nullptr )
            return pOwn;
        const GameObjectManager* pManager          = target.getManager();
        const GameObject*        pControllerObject = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, target ) : nullptr;
        return pControllerObject != nullptr ? pControllerObject->findInterface<IItemCollector>() : nullptr;
    }

    ItemGrantResult IItemCollector::addItemToBag( Inventory* pBag, const hashed_string& item, int32 count )
    {
        if ( pBag == nullptr || pBag->hasRoomFor( item, count ) == false )
            return ItemGrantResult::NoRoom;
        (void)pBag->addItem( item, count ); // 자리를 먼저 봤으므로 모두 들어간다
        return ItemGrantResult::Granted;
    }

    ItemGrantResult IItemCollector::addStackToBag( Inventory* pBag, const InventorySlot& stack )
    {
        return pBag != nullptr && pBag->addStack( stack ) ? ItemGrantResult::Granted : ItemGrantResult::NoRoom;
    }
} // namespace sw
