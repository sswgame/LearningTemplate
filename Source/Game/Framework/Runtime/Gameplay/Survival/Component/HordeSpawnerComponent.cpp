#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/HordeSpawnerComponent.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/CheckpointRetryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/InfectedComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<HordeSpawnerComponent> s_hordeStateRegistration{ "HordeSpawnerComponent" };

        struct HordeSpawnerComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "HRDE" };
            static constexpr float32         kGoldenAngle  = 2.399963f; ///< 후보 각 — 이어지는 번호가 고리에 고르게 퍼진다
            static constexpr int32           kAttemptCount = 16;        ///< 한 마리에 살펴보는 후보 수

            /** @brief 쓰러지지 않고 깨어 있는 감염체가 하나라도 있으면 true 입니다. */
            static bool hasLivingInfected( const GameObjectManager& manager )
            {
                for ( const InfectedComponent* pThreat : manager.getComponentRegistry().getAll<InfectedComponent>() )
                {
                    if ( pThreat->isHarmless() == false )
                        return true;
                }
                return false;
            }

            /** @brief 살아 있는 사람(변하지 않은 몸) 누군가가 @p point 를 보고 있으면 true 입니다. */
            static bool isSeen( const GameObjectManager& manager, const float3& point, Radians halfAngle )
            {
                for ( const NeedsComponent* pNeeds : manager.getComponentRegistry().getAll<NeedsComponent>() )
                {
                    const GameObject&        owner   = pNeeds->getOwner();
                    const InfectedComponent* pThreat = owner.getComponent<InfectedComponent>();
                    const SceneComponent*    pScene  = owner.getPrimarySceneComponent();
                    const bool               bTurned = pThreat != nullptr && pThreat->isDormant() == false;
                    if ( pScene == nullptr || bTurned )
                        continue;
                    const float3 position = pScene->getWorldPosition();
                    const float3 forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
                    const bool   bFacing  = InfectedComponent::isFacing( position, forward, point, halfAngle );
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

    void HordeSpawnerComponent::bindPacing()
    {
        if ( _pProfile == nullptr && _pacing.empty() == false )
            _pProfile = _pacing.acquire().snapshot(); // 읽기 실패는 캐시가 알린다
        if ( _pProfile != nullptr && _director.getProfile() != _pProfile.get() )
            _director.initialize( _pProfile.get(), nullptr, DeterministicRandom32::kDefaultSeed ); // 풀은 쓰지 않아 씨앗은 상관없다
    }

    void HordeSpawnerComponent::serializeState( StateIO& io )
    {
        bindPacing();
        io.header( HordeSpawnerComponentInternal::kStateFormat );
        if ( _pProfile != nullptr )
            io.value( _director );
    }

    void HordeSpawnerComponent::advancePacing( const GameObjectManager& manager )
    {
        bindPacing();
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( _pProfile == nullptr || pScene == nullptr )
            return;
        const float3 center = pScene->getWorldPosition();
        int32        near   = 0;
        InfectedComponent::collectNear( manager, center, _spawnRadius, _listNearScratch );
        for ( const Component* pKey : _listNearScratch )
        {
            const InfectedComponent* pThreat = static_cast<const InfectedComponent*>( pKey );
            const SceneComponent*    pOther  = pThreat->getOwner().getPrimarySceneComponent();
            const bool               bCounts = pThreat->isHarmless() == false && pThreat->isPendingDestroy() == false;
            if ( pOther == nullptr || bCounts == false )
                continue;
            if ( float3::getHorizontalDistance( center, pOther->getWorldPosition() ) <= _spawnRadius )
                ++near;
        }
        (void)_director.getBuiltinIntensityModel().setSignal( hashed_string( AIDirectorIntensityModel::kEnemiesNearSignal ), static_cast<float32>( near ) );
        _director.update( _frameTime );
        _listEventScratch.clear();
        _director.pollEvents( _listEventScratch ); // 단계 알림은 쓰지 않는다 — 쌓이지 않게 비운다
    }

    int32 HordeSpawnerComponent::computeBatch() const
    {
        if ( _pProfile == nullptr )
            return _batch;
        return static_cast<int32>( MathUtil::ceil( static_cast<float32>( _batch ) * _director.getSpawnScale() ) );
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
        for ( int32 attempt = 0; attempt < HordeSpawnerComponentInternal::kAttemptCount; ++attempt )
        {
            const float32 angle = static_cast<float32>( index + attempt ) * HordeSpawnerComponentInternal::kGoldenAngle;
            const float3  point = center + float3{ MathUtil::sin( angle ), 0.0f, MathUtil::cos( angle ) } * _spawnRadius;
            if ( HordeSpawnerComponentInternal::isSeen( manager, point, _viewHalfAngle ) == false )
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
                _wave         = 1;
                _bCleared     = SW_FALSE;
                if ( _director.getTime() > 0.0f )
                    _director.restart(); // 다음 밤은 처음 단계부터
                return;
            }
        }
        if ( restartIfDown( manager ) )
            return;
        advancePacing( manager );
        _waitLeft = MathUtil::max( 0.0f, _waitLeft - _frameTime );
        if ( _bCleared == SW_TRUE )
            return;
        const int32 waveSize     = _count + ( _wave - 1 ) * _waveGrowth;
        const bool  bWaveSpawned = _spawnedCount >= waveSize;
        if ( bWaveSpawned && HordeSpawnerComponentInternal::hasLivingInfected( manager ) == false )
        {
            if ( _wave >= _waveCount )
            {
                _bCleared = SW_TRUE;
                return;
            }
            ++_wave;
            _spawnedCount = 0;
            _waitLeft     = _restDuration.toSecondsFloat32();
            return;
        }
        const bool bNothingDue = _waitLeft > 0.0f || bWaveSpawned;
        if ( bNothingDue || _prefab.empty() )
            return;
        _waitLeft                    = _interval.toSecondsFloat32();
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        const int32           batch  = computeBatch();
        for ( int32 spawned = 0; spawned < batch && _spawnedCount < waveSize; ++spawned )
        {
            const optional<float3> point = findSpawnPoint( manager, _spawnedCount );
            if ( point.has_value() == false )
                return; // 둘레가 다 보인다 — 다음 간격에 다시 본다
            GameObject*     pObject = PrefabCache::spawnInScene( manager, _prefab.path(), SpawnLifetime::Persistent );
            SceneComponent* pBody   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pBody == nullptr )
                return; // 까닭은 스폰이 남겼다
            pBody->setWorldPosition( *point );
            InfectedComponent* pThreat = pObject->getComponent<InfectedComponent>();
            if ( pThreat != nullptr && pScene != nullptr )
                pThreat->setGoal( pScene->getWorldPosition() );
            ++_spawnedCount;
        }
    }

    bool HordeSpawnerComponent::restartIfDown( GameObjectManager& manager )
    {
        if ( _downNeed.empty() )
            return false;
        NeedsComponent* pDown = nullptr;
        for ( NeedsComponent* pNeeds : manager.getComponentRegistry().getAll<NeedsComponent>() )
        {
            // 감염체가 된 몸(과 감염 중인 사람)은 생존자로 세지 않는다.
            if ( pNeeds->getOwner().getComponent<InfectedComponent>() == nullptr && pNeeds->getRatio( _downNeed ) <= 0.0f )
                pDown = pNeeds;
        }
        if ( pDown == nullptr )
            return false;
        vector<GameObject*> listThreat;
        for ( InfectedComponent* pThreat : manager.getComponentRegistry().getAll<InfectedComponent>() )
        {
            if ( pThreat->isDormant() == false )
                listThreat.push_back( &pThreat->getOwner() );
        }
        for ( GameObject* pObject : listThreat )
        {
            manager.destroyGameObject( pObject );
        }
        if ( _recoverAction.empty() == false )
            (void)pDown->applyAction( _recoverAction ); // 실패는 컴포넌트가 알린다
        if ( CheckpointRetryComponent* pRetry = pDown->getOwner().getComponent<CheckpointRetryComponent>() )
            pRetry->retry();
        ++_lossCount;
        _wave         = 1;
        _spawnedCount = 0;
        _bCleared     = SW_FALSE;
        _waitLeft     = _restDuration.toSecondsFloat32();
        return true;
    }
} // namespace sw
