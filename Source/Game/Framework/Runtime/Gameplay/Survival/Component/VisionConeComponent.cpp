#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/VisionConeComponent.h"

#include "Core/Math/Math.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/ThreatComponent.h"

namespace sw
{
    VisionConeComponent::VisionConeComponent( GameObject& owner )
        : Component{ owner }
        , _listScratch{}
    {
    }

    bool VisionConeComponent::isVisible( const float3& eye, const float3& forward, const float3& target, float32 range, float32 halfAngleDegrees, float32 nearRadius )
    {
        const float32 distance = float3{ target._x - eye._x, 0.0f, target._z - eye._z }.getLength();
        if ( distance <= nearRadius )
            return true;
        return distance <= range && ThreatComponent::isFacing( eye, forward, target, Radians::fromDegrees( halfAngleDegrees ) );
    }

    void VisionConeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( VisionConeComponent& self, GameObjectManager& manager )
        { self.applyVisibility( manager ); } );
    }

    void VisionConeComponent::applyVisibility( GameObjectManager& manager )
    {
        const SceneComponent* const pEye = getOwner().getPrimarySceneComponent();
        if ( pEye == nullptr )
            return;
        const float3 eye     = pEye->getWorldPosition();
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pEye->getWorldMatrix() );
        int32        hidden  = 0;
        manager.forEachActiveRegistered<ThreatComponent>( _listScratch, [this, &eye, &forward, &hidden]( ThreatComponent& threat )
        {
            if ( threat.isDead() )
                return; // 죽은 몸의 모습은 위협이 정한다
            const SceneComponent* const pRoot = threat.getOwner().getPrimarySceneComponent();
            if ( pRoot == nullptr )
                return;
            const bool bVisible = isVisible( eye, forward, pRoot->getWorldPosition(), _range, _halfAngle, _nearRadius );
            if ( bVisible == false )
                ++hidden;
            threat.getOwner().forEachComponentOfType<MeshComponent>( [bVisible]( MeshComponent* pMesh )
            { pMesh->setVisible( bVisible ); } );
        } );
        _hiddenCount = hidden;
    }
} // namespace sw
