#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedStationComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"

namespace sw
{
    void NeedStationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::registerCompleted<&NeedStationComponent::handleUsed>( *this );
    }

    bool NeedStationComponent::applyTo( GameObject& target )
    {
        NeedsComponent* pNeeds = target.getComponent<NeedsComponent>();
        if ( pNeeds == nullptr )
        {
            SW_LOG_WARNING_ID( "NeedStation.NoNeeds", "'%#' 는 욕구가 없어 '%#' 를 쓸 수 없다", target.getName().c_str(), getOwnerName().c_str() );
            return false;
        }
        if ( InventoryComponent::payFromUser( target, _material, _materialCount ) == false )
        {
            SW_LOG_WARNING_ID( "NeedStation.NoMaterial", "'%#' cannot use '%#': it needs %# x%# in its bag", target.getName().c_str(), getOwnerName().c_str(), _material.c_str(), _materialCount );
            return false;
        }
        return pNeeds->applyAction( _action );
    }

    void NeedStationComponent::handleUsed( const GameObject& user )
    {
        GameObjectManager* pManager = findMutableManager();
        GameObject*        pUser    = pManager != nullptr ? pManager->resolveGameObject( user.getHandle() ) : nullptr;
        if ( pUser != nullptr )
            (void)applyTo( *pUser );
    }
} // namespace sw
