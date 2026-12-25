#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/SurfaceModifierComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw
{
    SurfaceModifierComponent::SurfaceModifierComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
        , _listRider{}
    {
        setOnce( false ); // 젤은 들어올 때마다 듣는다
    }

    float3 SurfaceModifierComponent::computeVelocity( GelKind kind, const float3& velocity, const float3& normal, float32 speed )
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

    bool SurfaceModifierComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObjectManager* const            pManager   = findMutableManager();
        GameObject* const                   pTarget    = pManager != nullptr ? pManager->resolveGameObject( activator.getHandle() ) : nullptr;
        RigidBodyComponent* const           pBody      = pTarget != nullptr ? pTarget->getComponent<RigidBodyComponent>() : nullptr;
        CharacterControllerComponent* const pCharacter = pTarget != nullptr ? pTarget->getComponent<CharacterControllerComponent>() : nullptr;
        if ( pBody == nullptr && pCharacter == nullptr )
            return false;
        // 가속 젤의 캐릭터는 한 번 밀지 않고 안에 있는 동안 틱마다 면 속도를 받는다(걷기가 속도를 다시 정한다).
        if ( pBody == nullptr && _kind == GelKind::Speed )
        {
            (void)VectorUtil::addUnique( _listRider, pTarget->getHandle() );
            ++_applyCount;
            return true;
        }
        const float3 incoming = pBody != nullptr ? pBody->getLinearVelocity() : pCharacter->getVelocity();
        const float3 velocity = computeVelocity( _kind, incoming, float3{ _normal }.normalized(), _speed );
        if ( pBody != nullptr )
            pBody->setLinearVelocity( velocity );
        else
            pCharacter->launch( velocity - pCharacter->getRequestedMoveVelocity() ); // 발사는 걷는 속도에 더해진다
        _exitSpeed = velocity.getLength();
        ++_applyCount;
        return true;
    }

    void SurfaceModifierComponent::onBodyExited( const GameObject& other )
    {
        (void)VectorUtil::removeSingleSwap( _listRider, other.getHandle() );
    }

    void SurfaceModifierComponent::onOwnerActiveInHierarchyChanged()
    {
        TriggerComponent::onOwnerActiveInHierarchyChanged();
        _listRider.clear();
    }

    void SurfaceModifierComponent::onTick( TickContext& context )
    {
        TriggerComponent::onTick( context );
        if ( _listRider.empty() )
            return;
        context.deferPostTickOnComponent( *this, []( SurfaceModifierComponent& gel )
        { gel.boostRiders(); } );
    }

    void SurfaceModifierComponent::boostRiders()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const float3 normal = float3{ _normal }.normalized();
        for ( const GameObjectHandle& rider : _listRider )
        {
            GameObject* const                   pRider     = pManager->resolveGameObject( rider );
            CharacterControllerComponent* const pCharacter = pRider != nullptr ? pRider->getComponent<CharacterControllerComponent>() : nullptr;
            if ( pCharacter == nullptr )
                continue;
            // 걷는 의도에서 늘린 몫만 더한다. 지난 면 속도가 든 현재 속도에서 셈하면 몫이 틱마다 흔들린다.
            const float3 walking = pCharacter->getRequestedMoveVelocity();
            const float3 boosted = computeVelocity( GelKind::Speed, walking, normal, _speed );
            pCharacter->addSurfaceVelocity( boosted - walking );
            _exitSpeed = boosted.getLength();
        }
    }
} // namespace sw
