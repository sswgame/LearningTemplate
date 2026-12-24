#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/HordeSpawnerComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/ThreatComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        struct HordeSpawnerInternal
        {
            static constexpr float32 kGoldenAngle  = 2.399963f; ///< 후보 각 — 이어지는 번호가 고리에 고르게 퍼진다
            static constexpr int32   kAttemptCount = 16;        ///< 한 마리에 살펴보는 후보 수

            /** @brief 살아 있는 사람(변하지 않은 몸) 누군가가 @p point 를 보고 있으면 true 입니다. */
            static bool isSeen( const GameObjectManager& manager, const float3& point, Radians halfAngle )
            {
                for ( const NeedsComponent* pNeeds : manager.getComponentRegistry().getAll<NeedsComponent>() )
                {
                    const GameObject&      owner   = pNeeds->getOwner();
                    const ThreatComponent* pThreat = owner.getComponent<ThreatComponent>();
                    const SceneComponent*  pScene  = owner.getPrimarySceneComponent();
                    const bool             bTurned = pThreat != nullptr && pThreat->isDormant() == false;
                    if ( pScene == nullptr || bTurned )
                        continue;
                    const float3 position = pScene->getWorldPosition();
                    const float3 forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
                    const bool   bFacing  = ThreatComponent::isFacing( position, forward, point, halfAngle );
                    if ( bFacing && ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( position, point, owner.getObjectID(), 0 ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    HordeSpawnerComponent::HordeSpawnerComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void HordeSpawnerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameTime = context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( HordeSpawnerComponent& self, GameObjectManager& manager )
        { self.update( manager ); } );
    }

    optional<float3> HordeSpawnerComponent::findSpawnPoint( const GameObjectManager& manager, int32 index ) const
    {
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return nullopt;
        const float3 center = pScene->getWorldPosition();
        for ( int32 attempt = 0; attempt < HordeSpawnerInternal::kAttemptCount; ++attempt )
        {
            const float32 angle = static_cast<float32>( index + attempt ) * HordeSpawnerInternal::kGoldenAngle;
            const float3  point = center + float3{ MathUtil::sin( angle ), 0.0f, MathUtil::cos( angle ) } * _spawnRadius;
            if ( HordeSpawnerInternal::isSeen( manager, point, _viewHalfAngle ) == false )
                return point;
        }
        return nullopt;
    }

    void HordeSpawnerComponent::update( GameObjectManager& manager )
    {
        if ( _bNightOnly == SW_TRUE )
        {
            const GameStateComponent* pState = manager.getComponentRegistry().findUniqueActive<GameStateComponent>();
            const bool                bNight = pState != nullptr && pState->getClock().isInitialized() && pState->getClock().getDayPhase() == DayPhase::Night;
            if ( bNight == false )
            {
                _spawnedCount = 0;
                _waitLeft     = 0.0f;
                return;
            }
        }
        _waitLeft                  = MathUtil::max( 0.0f, _waitLeft - _frameTime );
        const bool bNothingToSpawn = _spawnedCount >= _count || _prefab.empty();
        if ( _waitLeft > 0.0f || bNothingToSpawn )
            return;
        _waitLeft                    = _interval.toSecondsFloat32();
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        for ( int32 spawned = 0; spawned < _batch && _spawnedCount < _count; ++spawned )
        {
            const optional<float3> point = findSpawnPoint( manager, _spawnedCount );
            if ( point.has_value() == false )
                return; // 둘레가 다 보인다 — 다음 간격에 다시 본다
            GameObject*     pObject = PrefabCache::spawnInScene( manager, _prefab.path(), SpawnLifetime::Persistent );
            SceneComponent* pBody   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pBody == nullptr )
                return; // 까닭은 스폰이 남겼다
            pBody->setWorldPosition( *point );
            ThreatComponent* pThreat = pObject->getComponent<ThreatComponent>();
            if ( pThreat != nullptr && pScene != nullptr )
                pThreat->setGoal( pScene->getWorldPosition() );
            ++_spawnedCount;
        }
    }
} // namespace sw
