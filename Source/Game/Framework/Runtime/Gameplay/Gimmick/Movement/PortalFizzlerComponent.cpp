#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/PortalFizzlerComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/PortalGunComponent.h"

namespace sw
{
    PortalFizzlerComponent::PortalFizzlerComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
    {
        setOnce( false );
    }

    bool PortalFizzlerComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pTarget  = pManager != nullptr ? pManager->resolveGameObject( activator.getHandle() ) : nullptr;
        if ( pTarget == nullptr )
            return false;
        if ( PortalGunComponent* const pGun = pTarget->getComponent<PortalGunComponent>() )
        {
            pGun->close();
            return true;
        }
        const RigidBodyComponent* const pBody = pTarget->getComponent<RigidBodyComponent>();
        if ( pBody == nullptr || pBody->getBodyType() != PhysicsBodyType::Dynamic )
            return false;
        pTarget->setActive( false );
        ++_dissolvedCount;
        return true;
    }
} // namespace sw
