#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterEffectComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"

namespace sw
{
    ShooterEffectComponent::ShooterEffectComponent( GameObject& owner )
        : Component{ owner }
        , _remaining{}
        , _bShowing{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    MeshComponent* ShooterEffectComponent::spawnFromPool( GameObjectManager& manager, PrefabPool& inoutPool, uint32 maxBusyCount, const utf8* pName, Duration lifetimeSeconds )
    {
        inoutPool.releaseIf( manager, []( const GameObject& object )
        {
            const ShooterEffectComponent* pEffect = object.getComponent<ShooterEffectComponent>();
            return pEffect != nullptr && pEffect->isIdle();
        } );
        GameObject*             pObject = inoutPool.acquireRecycling( manager, maxBusyCount, pName );
        ShooterEffectComponent* pEffect = pObject != nullptr ? pObject->getComponent<ShooterEffectComponent>() : nullptr;
        MeshComponent*          pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pEffect == nullptr || pMesh == nullptr )
            return nullptr;
        pEffect->activate( lifetimeSeconds );
        return pMesh;
    }

    bool ShooterEffectComponent::placeSegment( MeshComponent& mesh, const float3& from, const float3& to, float32 width )
    {
        const float3  span   = to - from;
        const float32 length = span.getLength();
        if ( length < MathUtil::kCoarseEpsilon )
            return false;
        const float3  direction = span * ( 1.0f / length );
        const float32 yaw       = OrientationUtil::computeYaw( direction );
        const float32 pitch     = -MathUtil::asin( MathUtil::clamp( direction._y, -1.0f, 1.0f ) );
        mesh.setLocalPosition( from + span * 0.5f );
        mesh.setLocalRotation( float3{ pitch, yaw, 0.0f } );
        mesh.setLocalScale( float3{ width, width, length } );
        return true;
    }

    void ShooterEffectComponent::activate( Duration lifetimeSeconds )
    {
        _remaining.start( lifetimeSeconds );
        _bShowing = SW_TRUE;
    }

    void ShooterEffectComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bShowing == SW_FALSE )
            return;
        (void)_remaining.update( context.getDeltaTime() );
        if ( _remaining.isActive() )
            return;
        hide();
    }

    SpawnStateReset ShooterEffectComponent::resetToSpawnState()
    {
        if ( _bShowing == SW_TRUE )
            hide();
        _remaining.clear();
        return SpawnStateReset::Reset;
    }

    void ShooterEffectComponent::hide()
    {
        _bShowing            = SW_FALSE;
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setVisible( false );
    }
} // namespace sw
