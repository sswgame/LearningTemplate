#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

namespace sw
{
    const GameObject* IItemCollector::findBagObject( const GameObject& target )
    {
        if ( target.findInterface<IItemCollector>() != nullptr )
            return &target;
        const GameObjectManager* pManager = target.getManager();
        if ( pManager == nullptr )
            return nullptr;
        // 폰이면 쥔 조종자, 조종자(퀘스트 보상 · 보관함의 주인)면 쥔 폰을 본다
        const GameObject* pOther = PawnComponent::findControllerObject( *pManager, target );
        if ( pOther == nullptr )
        {
            const ControllerComponent* const pController = target.getComponent<ControllerComponent>();
            const PawnComponent* const       pPawn       = pController != nullptr ? pController->findPawn() : nullptr;
            pOther                                       = pPawn != nullptr ? &pPawn->getOwner() : nullptr;
        }
        return pOther != nullptr && pOther->findInterface<IItemCollector>() != nullptr ? pOther : nullptr;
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
