#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TelekinesisComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TagProximityUtil.h"

namespace sw
{
    TelekinesisComponent::TelekinesisComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    optional<float3> TelekinesisComponent::computePushVelocity( const float3& origin, const float3& forward, const float3& target, float32 range, float32 cosHalf, float32 speed )
    {
        float3 offset              = target - origin;
        offset._y                  = 0.0f;
        const float32 distance     = offset.getLength();
        const bool    bOutOfRange  = distance > range;
        const bool    bAtTheCenter = distance <= MathUtil::kCoarseEpsilon;
        if ( bOutOfRange || bAtTheCenter )
            return nullopt;
        const float3 direction = offset * ( 1.0f / distance );
        if ( direction.dot( forward ) < cosHalf )
            return nullopt;
        return direction * speed;
    }

    bool TelekinesisComponent::apply( float32 sign )
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        const SceneComponent* const    pScene   = getOwner().getPrimarySceneComponent();
        if ( pManager == nullptr || pScene == nullptr )
            return false;
        const float3  origin  = pScene->getWorldPosition();
        const float3  forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() ).normalized();
        const float32 cosHalf = MathUtil::cos( _halfAngle.radians() );
        TagProximityUtil::collectWithin( *pManager, _targetTags, getOwner(), _range, _listTagged );
        int32 moved = 0;
        for ( GameObject* const pObject : _listTagged )
        {
            const SceneComponent* const pOther = pObject->getPrimarySceneComponent();
            if ( pOther == nullptr )
                continue;
            const optional<float3> velocity = computePushVelocity( origin, forward, pOther->getWorldPosition(), _range, cosHalf, _speed );
            if ( velocity.has_value() == false )
                continue;
            GimmickUtil::launchBody( *pObject, *velocity * sign );
            ++moved;
        }
        _movedCount += moved;
        return moved > 0;
    }
} // namespace sw
