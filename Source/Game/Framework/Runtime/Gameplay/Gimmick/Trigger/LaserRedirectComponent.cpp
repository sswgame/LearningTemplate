#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/LaserRedirectComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"

#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    LaserRedirectComponent::LaserRedirectComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    bool LaserRedirectComponent::traceBlocked( const IRaycastQuery& query, const GameObjectManager& manager, const float3& origin, const float3& direction, float32 range,
                                               uint64 ignoreObjectID )
    {
        float3  from      = origin;
        float3  heading   = direction;
        float32 remaining = range;
        uint64  ignore    = ignoreObjectID;
        for ( uint32 bounce = 0; bounce <= kMaxBounce; ++bounce )
        {
            WorldRayHit hit;
            if ( query.raycast( from, from + heading * remaining, PhysicsLayerMask::makeAll(), ignore, hit ) == false )
                return false;
            const GameObject* const     pHit   = manager.findGameObjectByID( hit._objectID );
            const bool                  bCube  = pHit != nullptr && pHit->getComponent<LaserRedirectComponent>() != nullptr;
            const SceneComponent* const pScene = bCube ? pHit->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                return true;
            remaining -= remaining * hit._fraction;
            from    = pScene->getWorldPosition();
            heading = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() ).normalized();
            ignore  = hit._objectID;
        }
        return false;
    }
} // namespace sw
