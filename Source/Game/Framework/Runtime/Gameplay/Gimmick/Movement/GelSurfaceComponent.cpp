#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/GelSurfaceComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw
{
    GelSurfaceComponent::GelSurfaceComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
    {
        setOnce( false ); // 젤은 들어올 때마다 듣는다
    }

    float3 GelSurfaceComponent::computeVelocity( GelKind kind, const float3& velocity, const float3& normal, float32 speed )
    {
        const float32 normalSpeed = velocity.dot( normal );
        const float3  tangent     = velocity - normal * normalSpeed;
        if ( kind == GelKind::Repulsion )
            return tangent + normal * MathUtil::max( speed, MathUtil::abs( normalSpeed ) );
        const float32 tangentSpeed = tangent.getLength();
        if ( tangentSpeed <= MathUtil::kEpsilon || tangentSpeed >= speed )
            return velocity;
        return tangent * ( speed / tangentSpeed ) + normal * normalSpeed;
    }

    bool GelSurfaceComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObjectManager* const  pManager = findMutableManager();
        GameObject* const         pTarget  = pManager != nullptr ? pManager->resolveGameObject( activator.getHandle() ) : nullptr;
        RigidBodyComponent* const pBody    = pTarget != nullptr ? pTarget->getComponent<RigidBodyComponent>() : nullptr;
        // shortcut: 캐릭터(플레이어 몸)는 반발만 듣는다. 가속 젤은 안에 있는 동안 걸음마다 면 속도를 줘야 해서, 안에 있는 캐릭터를 세는 일이 붙을 때 더한다.
        CharacterControllerComponent* const pCharacter = pTarget != nullptr && _kind == GelKind::Repulsion ? pTarget->getComponent<CharacterControllerComponent>() : nullptr;
        if ( pBody == nullptr && pCharacter == nullptr )
            return false;
        const float3 incoming = pBody != nullptr ? pBody->getLinearVelocity() : pCharacter->getVelocity();
        const float3 velocity = computeVelocity( _kind, incoming, float3{ _normal }.normalize(), _speed );
        if ( pBody != nullptr )
            pBody->setLinearVelocity( velocity );
        else
            pCharacter->launch( velocity - pCharacter->getRequestedMoveVelocity() ); // 발사는 걷는 속도에 더해진다
        _exitSpeed = velocity.getLength();
        ++_applyCount;
        return true;
    }
} // namespace sw
