#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Parallel/Component/ParallelSwitchComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    ParallelSwitchComponent::ParallelSwitchComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
    {
    }

    bool ParallelSwitchComponent::onVolumeActivated( const GameObject& /*activator*/ )
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pTarget  = pManager != nullptr ? pManager->resolveGameObject( _target ) : nullptr;
        if ( pTarget == nullptr )
            return false;
        pTarget->setActive( false );
        return true;
    }
} // namespace sw
