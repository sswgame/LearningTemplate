#include "pch.h"

#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    ScenePhysicsRaycastQuery::ScenePhysicsRaycastQuery( const GameObjectManager& manager )
        : _manager{ manager }
    {
    }

    bool ScenePhysicsRaycastQuery::raycast( const float3& from, const float3& to, uint64 ignoreObjectID, WorldRayHit& outHit ) const
    {
        return raycastLayers( from, to, ignoreObjectID, CharacterHitResult::kAllLayers, outHit );
    }

    bool ScenePhysicsRaycastQuery::raycastLayers( const float3& from, const float3& to, uint64 ignoreObjectID, uint32 layerMask, WorldRayHit& outHit ) const
    {
        outHit               = WorldRayHit{};
        const float3  delta  = to - from;
        const float32 length = delta.getLength();
        if ( length <= MathUtil::kEpsilon )
            return false;
        bool               bHit = false;
        CharacterHitResult hit;
        if ( CharacterHitResult::raycast3D( _manager, from, delta, length, layerMask, ignoreObjectID, hit ) )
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
        if ( planarLength > MathUtil::kEpsilon && CharacterHitResult::raycast2D( _manager, from, delta, planarLength, layerMask, ignoreObjectID, hit ) )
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
        const ScenePhysicsSubsystem& physics = _manager.getSubsystem<ScenePhysicsSubsystem>();
        if ( physics.findScene3D() == nullptr && physics.findScene2D() == nullptr )
            return true; // 물리 씬이 없으면 막는 것도 없다
        static const hashed_string         s_visibilityChannel( "Visibility" );
        const optional<PhysicsQueryFilter> filter = physics.makeTraceFilter( s_visibilityChannel );
        if ( filter.has_value() == false )
            return false; // 오류는 `makeTraceFilter` 가 남겼다
        // 땅에 선 대상의 자리는 바닥 면 위라 끝까지 쏘면 그 바닥에 막힌다 — 바로 앞에서 멈춘다.
        static constexpr float32 kTargetSkin = 0.05f;
        const float3             path        = to - from;
        const float32            length      = path.getLength();
        if ( length <= kTargetSkin )
            return true;
        WorldRayHit hit;
        if ( raycastLayers( from, to - path * ( kTargetSkin / length ), viewerObjectID, filter->_layerMask, hit ) == false )
            return true;
        return targetObjectID != 0 && hit._objectID == targetObjectID;
    }
} // namespace sw
