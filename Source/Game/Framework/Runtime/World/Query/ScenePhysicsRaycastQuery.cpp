#include "pch.h"

#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/CharacterRayHit.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    ScenePhysicsRaycastQuery::ScenePhysicsRaycastQuery( const GameObjectManager& manager )
        : _manager{ manager }
    {
    }

    bool ScenePhysicsRaycastQuery::raycast( const float3& from, const float3& to, uint64 ignoreObjectID, WorldRayHit& outHit ) const
    {
        outHit               = WorldRayHit{};
        const float3  delta  = to - from;
        const float32 length = delta.getLength();
        if ( length <= MathUtil::kEpsilon )
            return false;
        bool            bHit = false;
        CharacterRayHit hit;
        if ( CharacterRayHit::raycast3D( _manager, from, delta, length, CharacterRayHit::kAllLayers, ignoreObjectID, hit ) )
        {
            bHit             = true;
            outHit._fraction = hit._distance / length;
            outHit._point    = hit._point;
            outHit._normal   = hit._normal;
            outHit._objectID = hit._pObject != nullptr ? hit._pObject->getObjectID() : 0;
            outHit._material = hit._material;
        }
        // 2D 씬은 XY 평면 — 같은 선분의 평면 길이로 측정한다. 2D 콜라이더(`BoxCollider2DComponent`)도 이 씬의 바디다.
        const float32 planarLength = float2{ delta._x, delta._y }.getLength();
        if ( planarLength > MathUtil::kEpsilon && CharacterRayHit::raycast2D( _manager, from, delta, planarLength, CharacterRayHit::kAllLayers, ignoreObjectID, hit ) )
        {
            const float32 fraction = hit._distance / planarLength;
            if ( bHit == false || fraction < outHit._fraction )
            {
                bHit             = true;
                outHit._fraction = fraction;
                outHit._point    = from + delta * fraction;
                outHit._normal   = hit._normal;
                outHit._objectID = hit._pObject != nullptr ? hit._pObject->getObjectID() : 0;
                outHit._material = hit._material;
            }
        }
        return bHit;
    }

    bool ScenePhysicsRaycastQuery::hasLineOfSight( const float3& from, const float3& to, uint64 viewerObjectID, uint64 targetObjectID ) const
    {
        WorldRayHit hit;
        if ( raycast( from, to, viewerObjectID, hit ) == false )
            return true;
        return targetObjectID != 0 && hit._objectID == targetObjectID;
    }
} // namespace sw
