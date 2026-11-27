#include "pch.h"

#include "GameFramework/Runtime/Character/Combat/HitDecalComponent.h"

#include "Core/Foundation/BuildInfo.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Character/Hit/CharacterHit.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Physics/Component/CharacterControllerComponent.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/Scene/ScenePhysics.h"
#include "Engine/Visual/Component/DecalComponent.h"

namespace sw
{
    namespace
    {
        struct HitDecalComponentInternal
        {
            /** @brief 움직이는 것(캐릭터 · 손에 든 무기 · 키네마틱)을 뚫고 처음 닿는 움직이지 않는 면입니다(언리얼 WorldStatic 광선). 강체가 없는 지형 · 타일은 움직이지 않는다. */
            static bool castToStatic( const GameObjectManager& manager, const float3& origin, const float3& direction, float32 reach, uint64 ignoreObjectID, CharacterRayHit& outSurface )
            {
                const IPhysicsQueryScene3D* pScene = manager.getSubsystem<ScenePhysics>().findScene3D();
                if ( pScene == nullptr )
                    return false;
                PhysicsQueryFilter filter;
                filter._ignoreUserData = ignoreObjectID;
                vector<PhysicsCastHit3D> listHit;
                (void)pScene->raycastAll( origin, float3{ direction }.normalize(), reach, filter, listHit ); // 가까운 순서다
                for ( const PhysicsCastHit3D& hit : listHit )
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
} // namespace sw

namespace sw
{
    HitDecalComponent::HitDecalComponent()
        : _decalPrefab{}
        , _reach{ 2.5f }
        , _sizeMin{ 0.5f }
        , _sizeMax{ 1.0f }
        , _depth{ 0.4f }
        , _minDamage{ 1.0f }
        , _maxDecals{ 16 }
        , _seed{ DeterministicRandom32::kDefaultSeed }
        , _random{}
        , _listDecal{}
        , _spawnedCount{ 0 }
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

    bool HitDecalComponent::findSurface( const GameObjectManager& manager, const HitInfo& hit, float32 reach, uint64 ignoreObjectID, CharacterRayHit& outSurface )
    {
        if ( hit._bIs2D )
            return false;
        const bool bDirected = hit._direction.getLengthSquared() > MathUtil::kEpsilon;
        if ( bDirected && HitDecalComponentInternal::castToStatic( manager, hit._point, hit._direction, reach, ignoreObjectID, outSurface ) )
            return true;
        return HitDecalComponentInternal::castToStatic( manager, hit._point, float3{ 0.0f, -1.0f, 0.0f }, reach, ignoreObjectID, outSurface );
    }

    void HitDecalComponent::handleHit( const HitInfo& hit )
    {
        // 전용 서버는 그리지 않는다. 치명 사본은 같은 맞음이 두 번 온 것이다.
        const bool bIgnored = build::kWithClientCode == false || hit._bFatal || hit._damage * hit._damageMultiplier < _minDamage;
        if ( bIgnored )
            return;
        GameObject* const        pOwner   = getOwner();
        GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        CharacterRayHit          surface;
        if ( pManager == nullptr || findSurface( *pManager, hit, _reach, pOwner->getObjectID(), surface ) == false )
            return; // 튈 면이 닿지 않는다(허공 · 움직이는 것)
        const float32     angle  = _random.nextRange( 0.0f, MathUtil::kTwoPi );
        const float32     size   = _random.nextRange( _sizeMin, MathUtil::max( _sizeMin, _sizeMax ) );
        GameObject* const pDecal = DecalComponent::spawnOnSurface( *pManager, _decalPrefab.path(), DecalComponent::computeSurfaceWorld( surface._point, surface._normal, angle, size, _depth ) );
        if ( pDecal == nullptr )
            return; // 까닭은 spawnOnSurface 가 남겼다
        ++_spawnedCount;

        // 스스로 사라진(수명 · 비) 것을 빼고, 넘으면 가장 오래된 것부터 지운다.
        size_t keptCount = 0;
        for ( const GameObjectHandle& handle : _listDecal )
        {
            if ( pManager->resolveGameObject( handle ) != nullptr )
                _listDecal[keptCount++] = handle;
        }
        _listDecal.resize( keptCount );
        while ( _listDecal.size() >= _maxDecals )
        {
            if ( GameObject* const pOldest = pManager->resolveGameObject( _listDecal.front() ); pOldest != nullptr )
                pManager->destroyGameObject( pOldest );
            _listDecal.erase( _listDecal.begin() );
        }
        _listDecal.push_back( pDecal->getHandle() );
    }
} // namespace sw
