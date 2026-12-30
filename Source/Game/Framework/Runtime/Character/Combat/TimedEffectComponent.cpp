#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/TimedEffectComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"

namespace sw
{
    TimedEffectComponent::TimedEffectComponent( GameObject& owner )
        : Component{ owner }
        , _remaining{}
        , _bShowing{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    MeshComponent* TimedEffectComponent::spawnFromPool( GameObjectManager& manager, PrefabPool& inoutPool, uint32 maxBusyCount, const utf8* pName, Duration lifetimeSeconds )
    {
        inoutPool.releaseIf( manager, []( const GameObject& object )
        {
            const TimedEffectComponent* pEffect = object.getComponent<TimedEffectComponent>();
            return pEffect != nullptr && pEffect->isIdle();
        } );
        GameObject*           pObject = inoutPool.acquireRecycling( manager, maxBusyCount, pName );
        TimedEffectComponent* pEffect = pObject != nullptr ? pObject->getComponent<TimedEffectComponent>() : nullptr;
        MeshComponent*        pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pEffect == nullptr || pMesh == nullptr )
            return nullptr;
        pEffect->activate( lifetimeSeconds );
        return pMesh;
    }

    bool TimedEffectComponent::placeSegment( MeshComponent& mesh, const float3& from, const float3& to, float32 width )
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

    void TimedEffectComponent::activate( Duration lifetimeSeconds )
    {
        _remaining.start( lifetimeSeconds );
        _bShowing = SW_TRUE;
    }

    void TimedEffectComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bShowing == SW_FALSE )
            return;
        (void)_remaining.update( context.getDeltaTime() );
        if ( _remaining.isActive() )
            return;
        hide();
    }

    SpawnStateReset TimedEffectComponent::resetToSpawnState()
    {
        if ( _bShowing == SW_TRUE )
            hide();
        _remaining.clear();
        return SpawnStateReset::Reset;
    }

    void TimedEffectComponent::hide()
    {
        _bShowing            = SW_FALSE;
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setVisible( false );
    }
} // namespace sw
