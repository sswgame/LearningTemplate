#include "pch.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

namespace sw
{
    namespace
    {
        struct CharacterHitResultInternal
        {
            static constexpr float32 kMinDirectionSquared = 1.0e-12f;

            static PhysicsQueryFilter makeFilter( PhysicsLayerMask layerMask, uint64 ignoreObjectID )
            {
                PhysicsQueryFilter filter{ layerMask };
                filter._ignoreUserData = ignoreObjectID;
                return filter;
            }

            /** @brief 3D 씬 질의의 형식 묶음입니다. 2D 판(`Planar`)과 같은 이름을 두어 질의 몸통(`tryCast` · `castAll`)을 하나로 쓴다. */
            struct Spatial
            {
                using Scene = IPhysicsScene3D;
                using Hit   = PhysicsCastHit3D;
                using Shape = PhysicsShapeDesc3D;
                using Point = float3;

                static const Scene* findScene( const GameObjectManager& manager ) { return manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene3D(); }
                static Point        toScene( const float3& value ) { return value; }
                static quaternion   getNoRotation() { return quaternion::Identity; }

                static vector<Hit>& selectCastList( CharacterSweepScratch& inoutScratch ) { return inoutScratch._listCast3D; }

                static Shape makeRound( float32 radius )
                {
                    Shape sphere;
                    sphere._type   = PhysicsShapeType3D::Sphere;
                    sphere._radius = radius;
                    return sphere;
                }
            };

            /** @brief 2D 씬(XY 평면) 질의의 형식 묶음입니다. Z 는 버리고, 맞은 자리 · 법선은 Z 0 으로 돌려준다. */
            struct Planar
            {
                using Scene = IPhysicsScene2D;
                using Hit   = PhysicsCastHit2D;
                using Shape = PhysicsShapeDesc2D;
                using Point = float2;

                static const Scene* findScene( const GameObjectManager& manager ) { return manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D(); }
                static Point        toScene( const float3& value ) { return float2{ value._x, value._y }; }
                static float32      getNoRotation() { return 0.0f; }

                static vector<Hit>& selectCastList( CharacterSweepScratch& inoutScratch ) { return inoutScratch._listCast2D; }

                static Shape makeRound( float32 radius )
                {
                    Shape circle;
                    circle._type   = PhysicsShapeType2D::Circle;
                    circle._radius = radius;
                    return circle;
                }
            };

            template <typename TDim>
            static void fillHit( const GameObjectManager& manager, const typename TDim::Hit& hit, CharacterHitResult& outHit )
            {
                outHit._pObject  = hit._userData != 0 ? manager.findGameObjectByID( hit._userData ) : nullptr;
                outHit._body     = hit._body;
                outHit._point    = float3::fromPlanar( hit._point ); // 2D 는 Z 0
                outHit._normal   = float3::fromPlanar( hit._normal );
                outHit._material = hit._material;
                outHit._distance = hit._distance;
                outHit._bIs2D    = std::is_same_v<TDim, Planar>;
            }

            /** @brief 씬 공간의 단위 방향입니다. 길이가 거의 0 이면 없음입니다. */
            template <typename TDim>
            static optional<typename TDim::Point> findDirection( const float3& direction )
            {
                const typename TDim::Point scene  = TDim::toScene( direction );
                const float32              length = scene.getLength();
                if ( length <= MathUtil::kEpsilon )
                    return nullopt;
                return scene * ( 1.0f / length );
            }

            /** @brief 반지름이 0 이하면 광선, 아니면 구(2D 는 원)로 쏘아 가장 가까운 맞음을 채웁니다. */
            template <typename TDim>
            static bool tryCast( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, float32 radius,
                                 const PhysicsQueryFilter& filter, CharacterHitResult& outHit )
            {
                const typename TDim::Scene*          pScene = TDim::findScene( manager );
                const optional<typename TDim::Point> unit   = findDirection<TDim>( direction );
                const bool                           bValid = pScene != nullptr && maxDistance > 0.0f;
                if ( bValid == false || unit.has_value() == false )
                    return false;
                typename TDim::Hit hit;
                const bool         bHit = radius <= 0.0f ? pScene->raycast( TDim::toScene( origin ), *unit, maxDistance, filter, hit )
                                                         : pScene->shapeCast( TDim::makeRound( radius ), TDim::toScene( origin ), TDim::getNoRotation(), *unit, maxDistance, filter, hit );
                if ( bHit == false )
                    return false;
                fillHit<TDim>( manager, hit, outHit );
                return true;
            }

            /** @brief `from` 에서 `to` 까지 쓸어 맞은 것을 모두 @p outListHit 끝에 더하고 더한 수를 돌려줍니다. */
            template <typename TDim>
            static uint32 castAll( const GameObjectManager& manager, const float3& from, const float3& to, float32 radius, const PhysicsQueryFilter& filter,
                                   CharacterSweepScratch& inoutScratch, vector<CharacterHitResult>& outListHit )
            {
                const typename TDim::Scene*          pScene = TDim::findScene( manager );
                const float3                         delta  = to - from;
                const optional<typename TDim::Point> unit   = findDirection<TDim>( delta );
                if ( pScene == nullptr || unit.has_value() == false )
                    return 0;
                const float32               length  = TDim::toScene( delta ).getLength();
                const typename TDim::Point  origin  = TDim::toScene( from );
                vector<typename TDim::Hit>& listHit = TDim::selectCastList( inoutScratch );
                listHit.clear();
                if ( radius <= 0.0f )
                    (void)pScene->raycastAll( origin, *unit, length, filter, listHit );
                else
                    (void)pScene->shapeCastAll( TDim::makeRound( radius ), origin, TDim::getNoRotation(), *unit, length, filter, listHit );
                for ( const typename TDim::Hit& hit : listHit )
                {
                    fillHit<TDim>( manager, hit, outListHit.emplace_back() );
                }
                return static_cast<uint32>( listHit.size() );
            }

            /** @brief 히트 존 정의(이름, 피해 배율)를 맞음에 옮깁니다. */
            static void applyHitZone( const PhysicsHitZoneDef& zone, HitInfo& inoutHit )
            {
                inoutHit._zone             = zone._name;
                inoutHit._damageMultiplier = zone._damageMultiplier;
            }
        };
    } // namespace

    bool CharacterHitResult::raycast3D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, PhysicsLayerMask layerMask,
                                        uint64 ignoreObjectID, CharacterHitResult& outHit )
    {
        return CharacterHitResultInternal::tryCast<CharacterHitResultInternal::Spatial>( manager, origin, direction, maxDistance, 0.0f, CharacterHitResultInternal::makeFilter( layerMask, ignoreObjectID ),
                                                                                         outHit );
    }

    bool CharacterHitResult::raycast2D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, PhysicsLayerMask layerMask,
                                        uint64 ignoreObjectID, CharacterHitResult& outHit )
    {
        return CharacterHitResultInternal::tryCast<CharacterHitResultInternal::Planar>( manager, origin, direction, maxDistance, 0.0f, CharacterHitResultInternal::makeFilter( layerMask, ignoreObjectID ),
                                                                                        outHit );
    }

    bool CharacterHitResult::sphereCast3D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, float32 radius,
                                           PhysicsLayerMask layerMask, uint64 ignoreObjectID, CharacterHitResult& outHit )
    {
        return CharacterHitResultInternal::tryCast<CharacterHitResultInternal::Spatial>( manager, origin, direction, maxDistance, radius, CharacterHitResultInternal::makeFilter( layerMask, ignoreObjectID ),
                                                                                         outHit );
    }

    bool CharacterHitResult::circleCast2D( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, float32 radius,
                                           PhysicsLayerMask layerMask, uint64 ignoreObjectID, CharacterHitResult& outHit )
    {
        return CharacterHitResultInternal::tryCast<CharacterHitResultInternal::Planar>( manager, origin, direction, maxDistance, radius, CharacterHitResultInternal::makeFilter( layerMask, ignoreObjectID ),
                                                                                        outHit );
    }

    uint32 CharacterHitResult::sweepAll( const GameObjectManager& manager, const float3& from, const float3& to, float32 radius, PhysicsLayerMask layerMask, uint64 ignoreObjectID,
                                         bool bIs2D, CharacterSweepScratch& inoutScratch, vector<CharacterHitResult>& outListHit )
    {
        const PhysicsQueryFilter filter = CharacterHitResultInternal::makeFilter( layerMask, ignoreObjectID );
        if ( bIs2D )
            return CharacterHitResultInternal::castAll<CharacterHitResultInternal::Planar>( manager, from, to, radius, filter, inoutScratch, outListHit );
        return CharacterHitResultInternal::castAll<CharacterHitResultInternal::Spatial>( manager, from, to, radius, filter, inoutScratch, outListHit );
    }

    void CharacterHitResult::resolveHitZone( const GameObject& target, PhysicsBodyHandle body, HitInfo& inoutHit )
    {
        CharacterHitResultInternal::applyHitZone( PhysicsHitZoneDef{}, inoutHit );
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
                    CharacterHitResultInternal::applyHitZone( *pZone, inoutHit );
                return;
            }
        }
        for ( const Component* pComponent : target.getComponents() )
        {
            const RigidBodyComponent* pBody3D = TypeCastUtil::castTo<RigidBodyComponent>( pComponent );
            if ( pBody3D != nullptr && pBody3D->getBodyHandle() == body )
            {
                CharacterHitResultInternal::applyHitZone( pBody3D->getHitZone(), inoutHit );
                return;
            }
            const RigidBody2DComponent* pBody2D = TypeCastUtil::castTo<RigidBody2DComponent>( pComponent );
            if ( pBody2D != nullptr && pBody2D->getBodyHandle() == body )
            {
                CharacterHitResultInternal::applyHitZone( pBody2D->getHitZone(), inoutHit );
                return;
            }
        }
    }

    HitInfo CharacterHitResult::makeHitInfo( const CharacterHitResult& rayHit, GameObject* pInstigator, const float3& direction, float32 damage, float32 impulse )
    {
        HitInfo hit;
        hit._pInstigator = pInstigator;
        hit._body        = rayHit._body;
        hit._point       = rayHit._point;
        hit._normal      = rayHit._normal;
        hit._direction   = direction.getLengthSquared() > CharacterHitResultInternal::kMinDirectionSquared ? direction.normalized() : float3{};
        hit._damage      = damage;
        hit._impulse     = impulse;
        hit._bIs2D       = rayHit._bIs2D;
        if ( rayHit._pObject != nullptr )
            resolveHitZone( *rayHit._pObject, rayHit._body, hit );
        return hit;
    }

    void CharacterHitResult::deliverHit( GameObject& target, const HitInfo& hit )
    {
        if ( target.isPendingDestroy() || target.isActiveInHierarchy() == false )
            return;
        // 피해는 받는 쪽 하나가 먼저 정한다(쓰러지면 그 안에서 치명 사건을 낸다). 반응이 체력보다 먼저 돌지 않는다(언리얼 TakeDamage → OnTakeAnyDamage).
        if ( IHittable* const pReceiver = target.findInterface<IHittable>() )
            pReceiver->receiveHit( hit );
        GameObjectEvents::broadcast( target, &GameObjectEvents::_hitReceived, hit );
    }

    void CharacterHitResult::deliverFatalHit( const GameObject& target, const HitInfo& hit )
    {
        GameObjectEvents::broadcast( target, &GameObjectEvents::_fatalHitReceived, hit );
    }

    GameObject* CharacterHitResult::findMutableObject( GameObjectManager& manager ) const
    {
        return _pObject != nullptr ? manager.findGameObjectByID( _pObject->getObjectID() ) : nullptr;
    }

    bool CharacterHitResult::traceWeaponHit( GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, PhysicsLayerMask layerMask,
                                             GameObject* pInstigator, float32 damage, float32 impulse, bool bIs2D, HitInfo& outHit )
    {
        const uint64       ignoreID = pInstigator != nullptr ? pInstigator->getObjectID() : 0;
        CharacterHitResult rayHit;
        const bool         bHit    = bIs2D ? raycast2D( manager, origin, direction, maxDistance, layerMask, ignoreID, rayHit )
                                           : raycast3D( manager, origin, direction, maxDistance, layerMask, ignoreID, rayHit );
        GameObject* const  pTarget = bHit ? rayHit.findMutableObject( manager ) : nullptr;
        if ( bIs2D == false ) // 맞지 않은 광선도 연막을 걷고 지나간다
        {
            const float3 end = bHit ? rayHit._point : origin + direction.normalized() * maxDistance;
            SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeTracer( origin, end ) );
        }
        if ( pTarget == nullptr )
            return false;
        const HitInfo hit = makeHitInfo( rayHit, pInstigator, direction, damage, impulse );
        outHit            = hit;
        deliverHit( *pTarget, hit );
        return true;
    }
} // namespace sw
