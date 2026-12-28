#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/LightBridgeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    LightBridgeComponent::LightBridgeComponent( GameObject& owner )
        : Component{ owner }
        , _targetLength{ 0.0f }
    {
    }

    void LightBridgeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr )
            return;
        const float3  origin    = pRoot->getWorldPosition();
        const float3  direction = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pRoot->getWorldMatrix() ).normalized();
        WorldRayHit   hit;
        const bool    bHit   = ScenePhysicsRaycastQuery{ context.getManager() }.raycast( origin, origin + direction * _maxLength, PhysicsLayerMask::makeAll(), getOwnerObjectID(), hit );
        const float32 length = bHit ? _maxLength * hit._fraction : _maxLength;
        if ( MathUtil::abs( length - _length ) <= kResizeTolerance )
            return;
        _targetLength = length; // 틱 뒤 일은 캡처할 수 없다
        context.deferPostTickOnComponent( *this, []( LightBridgeComponent& bridge )
        { bridge.resize( bridge._targetLength ); } );
    }

    void LightBridgeComponent::computeSlab( float32 length, float32 width, float32 thickness, float3& outHalfExtents, float3& outCenter )
    {
        outHalfExtents = float3{ width * 0.5f, thickness * 0.5f, length * 0.5f };
        outCenter      = float3{ 0.0f, 0.0f, length * 0.5f };
    }

    void LightBridgeComponent::resize( float32 length )
    {
        float3 halfExtents{};
        float3 center{};
        computeSlab( length, _width, _thickness, halfExtents, center );
        if ( RigidBodyComponent* const pBody = getOwner().getComponent<RigidBodyComponent>() )
        {
            PhysicsShapeDesc3D shape;
            shape._halfExtents   = halfExtents;
            shape._localPosition = center;
            pBody->setShape( shape );
        }
        if ( MeshComponent* const pMesh = getOwner().getComponent<MeshComponent>() )
        {
            pMesh->setLocalPosition( center );
            pMesh->setLocalScale( halfExtents * 2.0f );
        }
        _length = length;
    }
} // namespace sw
