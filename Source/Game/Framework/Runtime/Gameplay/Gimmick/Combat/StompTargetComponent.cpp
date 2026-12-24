#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/StompTargetComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/GelSurfaceComponent.h"

namespace sw
{
    StompTargetComponent::StompTargetComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
    {
    }

    bool StompTargetComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObjectManager* const            pManager   = findMutableManager();
        GameObject* const                   pTarget    = pManager != nullptr ? pManager->resolveGameObject( activator.getHandle() ) : nullptr;
        RigidBodyComponent* const           pBody      = pTarget != nullptr ? pTarget->getComponent<RigidBodyComponent>() : nullptr;
        CharacterControllerComponent* const pCharacter = pTarget != nullptr ? pTarget->getComponent<CharacterControllerComponent>() : nullptr;
        if ( pBody == nullptr && pCharacter == nullptr )
            return false;
        const float3 incoming = pBody != nullptr ? pBody->getLinearVelocity() : pCharacter->getVelocity();
        if ( incoming._y >= 0.0f )
            return false;
        const float3 up{ 0.0f, 1.0f, 0.0f };
        if ( pBody != nullptr )
            pBody->setLinearVelocity( GelSurfaceComponent::computeVelocity( GelKind::Repulsion, incoming, up, _bounceSpeed ) );
        else
            pCharacter->launch( up * _bounceSpeed );
        GimmickUtil::setBodyActive( getOwner(), false, this );
        ++_stompCount;
        return true;
    }
} // namespace sw
