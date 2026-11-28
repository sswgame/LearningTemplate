#include "pch.h"

#include "Engine/Character/Hit/CharacterRayHit.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Character/Hit/IHitReceiver.h"
#include "Engine/Character/Hit/RagdollComponent.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Component/RigidBody2DComponent.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct CharacterHitInternal
        {
            static PhysicsQueryFilter makeFilter( uint32 layerMask, uint64 ignoreObjectID )
            {
                PhysicsQueryFilter filter;
                filter._layerMask      = layerMask;
                filter._ignoreUserData = ignoreObjectID;
                return filter;
            }

            static void fillHit3D( const GameObjectManager& manager, const PhysicsCastHit3D& hit, CharacterRayHit& outHit )
            {
                outHit._pObject  = hit._userData != 0 ? manager.findGameObjectByID( hit._userData ) : nullptr;
                outHit._body     = hit._body;
                outHit._point    = hit._point;
                outHit._normal   = hit._normal;
                outHit._material = hit._material;
                outHit._distance = hit._distance;
                outHit._bIs2D    = false;
            }

            static void fillHit2D( const GameObjectManager& manager, const PhysicsCastHit2D& hit, CharacterRayHit& outHit )
            {
                outHit._pObject  = hit._userData != 0 ? manager.findGameObjectByID( hit._userData ) : nullptr;
                outHit._body     = hit._body;
                outHit._point    = float3{ hit._point._x, hit._point._y, 0.0f };
                outHit._normal   = float3{ hit._normal._x, hit._normal._y, 0.0f };
                outHit._material = hit._material;
                outHit._distance = hit._distance;
                outHit._bIs2D    = true;
            }

            /** @brief XY 방향을 단위로 만듭니다. 길이가 거의 0 이면 false 입니다. */
            static bool makePlanarDirection( const float3& direction, float2& outDirection )
            {
                const float2  planar{ direction._x, direction._y };
                const float32 length = planar.getLength();
                if ( length <= MathUtil::kEpsilon )
                    return false;
                outDirection = planar * ( 1.0f / length );
                return true;
            }

            /** @brief 히트 존 정의(이름, 피해 배율)를 맞음에 옮깁니다. */
            static void applyHitZone( const PhysicsHitZoneDef& zone, HitInfo& inoutHit )
            {
                inoutHit._zone             = zone._name;
                inoutHit._damageMultiplier = zone._damageMultiplier;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool CharacterRayHit::raycast3D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, uint32 layerMask,
                                     uint64 ignoreObjectID, CharacterRayHit& outHit )
    {
        const IPhysicsScene3D* pScene            = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene3D();
        const bool             bInvalidRaycast3D = pScene == nullptr || maxDistance <= 0.0f || direction.getLengthSquared() <= 1.0e-12f;
        if ( bInvalidRaycast3D )
            return false;
        PhysicsCastHit3D hit;
        if ( pScene->raycast( origin, direction.normalize(), maxDistance, CharacterHitInternal::makeFilter( layerMask, ignoreObjectID ), hit ) == false )
            return false;
        CharacterHitInternal::fillHit3D( manager, hit, outHit );
        return true;
    }

    bool CharacterRayHit::raycast2D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, uint32 layerMask,
                                     uint64 ignoreObjectID, CharacterRayHit& outHit )
    {
        const IPhysicsScene2D* pScene = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D();
        float2                 planar{};
        const bool             bInvalidRaycast2D = pScene == nullptr || maxDistance <= 0.0f || CharacterHitInternal::makePlanarDirection( direction, planar ) == false;
        if ( bInvalidRaycast2D )
            return false;
        PhysicsCastHit2D hit;
        if ( pScene->raycast( float2{ origin._x, origin._y }, planar, maxDistance, CharacterHitInternal::makeFilter( layerMask, ignoreObjectID ), hit ) == false )
            return false;
        CharacterHitInternal::fillHit2D( manager, hit, outHit );
        return true;
    }

    bool CharacterRayHit::sphereCast3D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, float32 radius,
                                        uint32 layerMask, uint64 ignoreObjectID, CharacterRayHit& outHit )
    {
        if ( radius <= 0.0f )
            return raycast3D( manager, origin, direction, maxDistance, layerMask, ignoreObjectID, outHit );
        const IPhysicsScene3D* pScene              = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene3D();
        const bool             bInvalidSphereSweep = pScene == nullptr || maxDistance <= 0.0f || direction.getLengthSquared() <= 1.0e-12f;
        if ( bInvalidSphereSweep )
            return false;
        PhysicsShapeDesc3D sphere;
        sphere._type   = PhysicsShapeType3D::Sphere;
        sphere._radius = radius;
        PhysicsCastHit3D hit;
        if ( pScene->shapeCast( sphere, origin, quaternion::Identity, direction.normalize(), maxDistance, CharacterHitInternal::makeFilter( layerMask, ignoreObjectID ),
                                hit ) == false )
            return false;
        CharacterHitInternal::fillHit3D( manager, hit, outHit );
        return true;
    }

    bool CharacterRayHit::circleCast2D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, float32 radius,
                                        uint32 layerMask, uint64 ignoreObjectID, CharacterRayHit& outHit )
    {
        if ( radius <= 0.0f )
            return raycast2D( manager, origin, direction, maxDistance, layerMask, ignoreObjectID, outHit );
        const IPhysicsScene2D* pScene = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D();
        float2                 planar{};
        const bool             bInvalidCircleSweep = pScene == nullptr || maxDistance <= 0.0f || CharacterHitInternal::makePlanarDirection( direction, planar ) == false;
        if ( bInvalidCircleSweep )
            return false;
        PhysicsShapeDesc2D circle;
        circle._type   = PhysicsShapeType2D::Circle;
        circle._radius = radius;
        PhysicsCastHit2D hit;
        if ( pScene->shapeCast( circle, float2{ origin._x, origin._y }, 0.0f, planar, maxDistance, CharacterHitInternal::makeFilter( layerMask, ignoreObjectID ),
                                hit ) == false )
            return false;
        CharacterHitInternal::fillHit2D( manager, hit, outHit );
        return true;
    }

    uint32 CharacterRayHit::sweepAll( const GameObjectManager& manager, const float3& from, const float3& to, float32 radius, uint32 layerMask, uint64 ignoreObjectID,
                                      bool bIs2D, vector<CharacterRayHit>& outListHit )
    {
        const float3             delta  = to - from;
        const PhysicsQueryFilter filter = CharacterHitInternal::makeFilter( layerMask, ignoreObjectID );
        const size_t             first  = outListHit.size();
        if ( bIs2D )
        {
            const IPhysicsScene2D* pScene = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D();
            const float32          length = float2{ delta._x, delta._y }.getLength();
            float2                 planar{};
            if ( pScene == nullptr || CharacterHitInternal::makePlanarDirection( delta, planar ) == false )
                return 0;
            vector<PhysicsCastHit2D> listHit;
            const float2             origin{ from._x, from._y };
            if ( radius <= 0.0f )
            {
                (void)pScene->raycastAll( origin, planar, length, filter, listHit );
            }
            else
            {
                PhysicsShapeDesc2D circle;
                circle._type   = PhysicsShapeType2D::Circle;
                circle._radius = radius;
                (void)pScene->shapeCastAll( circle, origin, 0.0f, planar, length, filter, listHit );
            }
            for ( const PhysicsCastHit2D& hit : listHit )
            {
                CharacterHitInternal::fillHit2D( manager, hit, outListHit.emplace_back() );
            }
            return static_cast<uint32>( outListHit.size() - first );
        }
        const IPhysicsScene3D* pScene = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene3D();
        const float32          length = delta.getLength();
        if ( pScene == nullptr || length <= MathUtil::kEpsilon )
            return 0;
        const float3             direction = delta * ( 1.0f / length );
        vector<PhysicsCastHit3D> listHit;
        if ( radius <= 0.0f )
        {
            (void)pScene->raycastAll( from, direction, length, filter, listHit );
        }
        else
        {
            PhysicsShapeDesc3D sphere;
            sphere._type   = PhysicsShapeType3D::Sphere;
            sphere._radius = radius;
            (void)pScene->shapeCastAll( sphere, from, quaternion::Identity, direction, length, filter, listHit );
        }
        for ( const PhysicsCastHit3D& hit : listHit )
        {
            CharacterHitInternal::fillHit3D( manager, hit, outListHit.emplace_back() );
        }
        return static_cast<uint32>( outListHit.size() - first );
    }

    void CharacterRayHit::resolveHitZone( const GameObject& target, PhysicsBodyHandle body, HitInfo& inoutHit )
    {
        CharacterHitInternal::applyHitZone( PhysicsHitZoneDef{}, inoutHit );
        inoutHit._bodyIndex.reset();
        if ( body.isValid() == false )
            return;
        // 래그돌과 히트박스에서는 물리 에셋 바디의 히트 존을 먼저 본다.
        const RagdollComponent* pRagdoll = target.getComponent<RagdollComponent>();
        if ( pRagdoll != nullptr )
        {
            const optional<uint32> bodyIndex = pRagdoll->findBodyIndex( body );
            if ( bodyIndex.has_value() )
            {
                inoutHit._bodyIndex            = bodyIndex;
                const PhysicsHitZoneDef* pZone = pRagdoll->findHitZone( *bodyIndex );
                if ( pZone != nullptr )
                    CharacterHitInternal::applyHitZone( *pZone, inoutHit );
                return;
            }
        }
        for ( const Component* pComponent : target.getComponents() )
        {
            const RigidBodyComponent* pBody3D = castTo<RigidBodyComponent>( pComponent );
            if ( pBody3D != nullptr && pBody3D->getBodyHandle() == body )
            {
                CharacterHitInternal::applyHitZone( pBody3D->getHitZone(), inoutHit );
                return;
            }
            const RigidBody2DComponent* pBody2D = castTo<RigidBody2DComponent>( pComponent );
            if ( pBody2D != nullptr && pBody2D->getBodyHandle() == body )
            {
                CharacterHitInternal::applyHitZone( pBody2D->getHitZone(), inoutHit );
                return;
            }
        }
    }

    HitInfo CharacterRayHit::makeHitInfo( const CharacterRayHit& rayHit, GameObject* pInstigator, const float3& direction, float32 damage, float32 impulse )
    {
        HitInfo hit;
        hit._pInstigator = pInstigator;
        hit._body        = rayHit._body;
        hit._point       = rayHit._point;
        hit._normal      = rayHit._normal;
        hit._direction   = direction.getLengthSquared() > 1.0e-12f ? direction.normalize() : float3{};
        hit._damage      = damage;
        hit._impulse     = impulse;
        hit._bIs2D       = rayHit._bIs2D;
        if ( rayHit._pObject != nullptr )
            resolveHitZone( *rayHit._pObject, rayHit._body, hit );
        return hit;
    }

    void CharacterRayHit::deliverHit( GameObject& target, const HitInfo& hit )
    {
        if ( target.isPendingDestroy() || target.isActiveInHierarchy() == false )
            return;
        // 피해는 받는 쪽 하나가 먼저 정한다(쓰러지면 그 안에서 치명 사건을 낸다). 반응이 체력보다 먼저 돌지 않는다(언리얼 TakeDamage → OnTakeAnyDamage).
        if ( IHitReceiver* const pReceiver = target.findInterface<IHitReceiver>() )
            pReceiver->receiveHit( hit );
        GameObjectEvents::broadcast( target, &GameObjectEvents::_hitReceived, hit );
    }

    void CharacterRayHit::deliverFatalHit( const GameObject& target, const HitInfo& hit )
    {
        GameObjectEvents::broadcast( target, &GameObjectEvents::_fatalHitReceived, hit );
    }

    GameObject* CharacterRayHit::findMutableObject( GameObjectManager& manager ) const
    {
        return _pObject != nullptr ? manager.findGameObjectByID( _pObject->getObjectID() ) : nullptr;
    }

    bool CharacterRayHit::traceWeaponHit( GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, uint32 layerMask,
                                          GameObject* pInstigator, float32 damage, float32 impulse, bool bIs2D, HitInfo& outHit )
    {
        const uint64      ignoreID = pInstigator != nullptr ? pInstigator->getObjectID() : 0;
        CharacterRayHit   rayHit;
        const bool        bHit    = bIs2D ? raycast2D( manager, origin, direction, maxDistance, layerMask, ignoreID, rayHit )
                                          : raycast3D( manager, origin, direction, maxDistance, layerMask, ignoreID, rayHit );
        GameObject* const pTarget = bHit ? rayHit.findMutableObject( manager ) : nullptr;
        if ( pTarget == nullptr )
            return false;
        const HitInfo hit = makeHitInfo( rayHit, pInstigator, direction, damage, impulse );
        outHit            = hit;
        deliverHit( *pTarget, hit );
        return true;
    }
} // namespace sw
