#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/HitDecalComponent.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

namespace sw
{
    namespace
    {
        struct HitDecalComponentInternal
        {
            /** @brief 움직이는 것(캐릭터 · 손에 든 무기 · 키네마틱)을 뚫고 처음 닿는 움직이지 않는 면입니다(언리얼 WorldStatic 광선). 강체가 없는 지형 · 타일은 움직이지 않는다. */
            static bool traceStaticSurface( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 reach, uint64 ignoreObjectID, vector<PhysicsCastHit3D>& inoutListScratch,
                                            CharacterHitResult& outSurface )
            {
                const IPhysicsScene3D* pScene = manager.getSubsystem<ScenePhysicsSubsystem>().findScene3D();
                if ( pScene == nullptr )
                    return false;
                PhysicsQueryFilter filter{ PhysicsLayerMask::makeAll() }; // 움직이는 것은 아래에서 바디 종류로 거른다
                filter._ignoreUserData = ignoreObjectID;
                inoutListScratch.clear();
                (void)pScene->raycastAll( origin, float3{ direction }.normalized(), reach, filter, inoutListScratch ); // 가까운 순서다
                for ( const PhysicsCastHit3D& hit : inoutListScratch )
                {
                    const GameObject*         pObject = hit._userData != 0 ? manager.findGameObjectByID( hit._userData ) : nullptr;
                    const RigidBodyComponent* pBody   = pObject != nullptr ? pObject->getComponent<RigidBodyComponent>() : nullptr;
                    const bool                bMoving = ( pBody != nullptr && pBody->getBodyType() != PhysicsBodyType::Static ) || ( pObject != nullptr && pObject->getComponent<CharacterControllerComponent>() != nullptr );
                    if ( bMoving )
                        continue;
                    outSurface._pObject  = pObject;
                    outSurface._body     = hit._body;
                    outSurface._point    = hit._point;
                    outSurface._normal   = hit._normal;
                    outSurface._material = hit._material;
                    outSurface._distance = hit._distance;
                    outSurface._bIs2D    = false;
                    return true;
                }
                return false;
            }
        };
    } // namespace

    HitDecalComponent::HitDecalComponent( GameObject& owner )
        : Component{ owner }
        , _random{}
        , _spawnedCount{ 0 }
        , _listCastScratch{}
        , _hitSubscription{}
    {
        setCanEverTick( false );
    }

    void HitDecalComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _random.setSeed( _seed );
        _hitSubscription = GameObjectEvents::listen<&HitDecalComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
    }

    bool HitDecalComponent::tryGetSurface( const GameObjectManager& manager, const HitInfo& hit, float32 reach, uint64 ignoreObjectID, vector<PhysicsCastHit3D>& inoutListScratch,
                                           CharacterHitResult& outSurface )
    {
        if ( hit._bIs2D )
            return false;
        const bool bDirected = hit._direction.getLengthSquared() > MathUtil::kEpsilon;
        if ( bDirected && HitDecalComponentInternal::traceStaticSurface( manager, hit._point, hit._direction, reach, ignoreObjectID, inoutListScratch, outSurface ) )
            return true;
        return HitDecalComponentInternal::traceStaticSurface( manager, hit._point, float3{ 0.0f, -1.0f, 0.0f }, reach, ignoreObjectID, inoutListScratch, outSurface );
    }

    void HitDecalComponent::handleHit( const HitInfo& hit )
    {
        // 전용 서버는 그리지 않는다.
        const bool bIgnored = build::kWithClientCode == false || hit._damage * hit._damageMultiplier < _minDamage;
        if ( bIgnored )
            return;
        GameObject&              owner    = getOwner();
        GameObjectManager* const pManager = findMutableManager();
        CharacterHitResult       surface;
        const bool               bCanShow = pManager != nullptr && ContentRulesComponent::isBloodShown( pManager );
        if ( bCanShow == false || tryGetSurface( *pManager, hit, _reach, owner.getObjectID(), _listCastScratch, surface ) == false )
            return; // 튈 면이 닿지 않는다(허공 · 움직이는 것)
        const float32 angle = _random.nextRange( 0.0f, MathUtil::kTwoPi );
        const float32 size  = _random.nextRange( _sizeMin, MathUtil::max( _sizeMin, _sizeMax ) );
        // 상한 · 오래된 것 지우기는 씬의 반응 데칼과 한 목록이다(탄흔 · 충돌 자국과 같은 상한 — `SurfaceReactionSubsystem::spawnDecal`).
        const float4x4 world = DecalComponent::computeSurfaceWorld( surface._point, surface._normal, angle, size, _depth );
        if ( pManager->getSubsystem<SurfaceReactionSubsystem>().spawnDecal( _decalPrefab.path(), world ) == nullptr )
            return; // 까닭은 spawnDecal 이 남겼다
        ++_spawnedCount;
    }
} // namespace sw
