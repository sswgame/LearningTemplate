#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/StompTargetComponent.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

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
        // 캐릭터는 떨어지는 속도를 묻는 창구가 없어 볼륨(머리 위)에 들어온 것을 밟기로 친다.
        const bool bFalling = pBody != nullptr ? pBody->getLinearVelocity()._y < 0.0f : pCharacter != nullptr;
        if ( bFalling == false )
            return false;
        const float3 up{ 0.0f, 1.0f, 0.0f };
        if ( pBody != nullptr )
            pBody->setLinearVelocity( GelSurfaceComponent::computeVelocity( GelKind::Repulsion, pBody->getLinearVelocity(), up, _bounceSpeed ) );
        else
            pCharacter->launch( up * _bounceSpeed );
        MeshComponent* const pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setActive( false );
        ++_stompCount;
        return true;
    }
} // namespace sw
