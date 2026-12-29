#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/InfectedComponent.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dismemberment/SkeletalDismembermentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/BarricadeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/BodyPartAimComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/CheckpointRetryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/PowerArmorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/TrapComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"
#include "Game/Framework/Runtime/World/Query/SpatialLayerUtil.h"

namespace sw
{
    /**
     * @brief 씬의 위협을 게임 스레드에서 한 번 도는 프레임 시스템입니다(감각 · 남의 욕구 · 바리케이드를 만진다).
     * @details 수백 마리가 저마다 틱 뒤 일을 넣지 않게 한곳에서 돈다. 걸음 시간은 지난 틱이 재 둔 값이다.
     */
    class InfectedSystem final : public ComponentFrameSystem<InfectedSystem, InfectedComponent, &InfectedComponent::update>
    {
    public:
        static constexpr const utf8* kFrameSystemKey = "InfectedSystem";
    };

    namespace
    {
        const StatefulComponentAutoRegister<InfectedComponent> s_threatStateRegistration{ "InfectedComponent" };

        const SpatialGridLayerDesc kInfectedLayer{ "Infected", WorldPlane::XZ, 0 };

        struct InfectedComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "THRT" };
            static constexpr float32         kLandingMargin   = 0.2f;  ///< 벽 너머에 내릴 때 벽 반경에 더하는 여유(m)
            static constexpr float32         kPoolPulsePeriod = 1.0f;  ///< 웅덩이가 행동을 거는 간격(초)
            static constexpr uint32          kPoolEffectCount = 4;     ///< 한꺼번에 트는 웅덩이 효과 수
            static constexpr float32         kSeverImpulse    = 2.0f;  ///< 떨어지는 부위를 위로 튕기는 충격(N s)
            static constexpr size_t          kInlineLampCount = 16;    ///< 눈 둘레의 켜진 등(넘치면 힙으로 간다)
            static constexpr float32         kGoalSlack       = 0.25f; ///< 쫓는 자리가 이보다 적게 움직이면 길을 다시 찾지 않는다(m)

            /** @brief 눈 둘레의 켜진 등 하나입니다. */
            struct LampCandidate
            {
                float3  _position{};
                uint64  _objectID{ 0 };
                float32 _distance{ 0.0f };
                int32   _index{ 0 }; ///< 모은 차례
            };
            /** @brief 가까운 순이고, 같은 거리면 나중에 모은 것이 먼저입니다. */
            using LampOrder = Lexicographic<Ascending<&LampCandidate::_distance>, Descending<&LampCandidate::_index>>;

            /** @brief 잡혀 재시도 연출 중인 몸이면 true 입니다. 쫓거나 뱉는 대상이 아니다 — 아니면 되돌린 추격자가 붙들린 몸을 다시 쫓아 제자리를 떠난다. */
            static bool isCaught( const GameObject& object )
            {
                const CheckpointRetryComponent* pRetry = object.getComponent<CheckpointRetryComponent>();
                return pRetry != nullptr && pRetry->isDying();
            }

            /** @brief @p center 에서 수평 거리 @p radius 안의 몸 모두에 @p action 을 겁니다(폭발 · 산성 웅덩이). */
            static void applyInRadius( GameObjectManager& manager, const float3& center, float32 radius, const hashed_string& action )
            {
                for ( NeedsComponent* pNeeds : manager.getComponentRegistry().getAll<NeedsComponent>() )
                {
                    const SceneComponent* pVictim = pNeeds->getOwner().getPrimarySceneComponent();
                    if ( pVictim == nullptr )
                        continue;
                    if ( float3::getHorizontalDistance( center, pVictim->getWorldPosition() ) <= radius )
                        (void)pNeeds->applyAction( action ); // 실패는 컴포넌트가 알린다
                }
            }
        };
    } // namespace

    InfectedComponent::InfectedComponent( GameObject& owner )
        : Component{ owner }
        , _perception{}
    {
    }

    void InfectedComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        float3 goal       = pManager->getWorldOrigin().toAbsolute( _goal );
        float3 climbTo    = pManager->getWorldOrigin().toAbsolute( _climbTo );
        float3 poolCenter = pManager->getWorldOrigin().toAbsolute( _poolCenter );
        io.header( InfectedComponentInternal::kStateFormat );
        io.value( goal );
        io.value( climbTo );
        io.value( poolCenter );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
        {
            _goal       = pManager->getWorldOrigin().toLocal( goal );
            _climbTo    = pManager->getWorldOrigin().toLocal( climbTo );
            _poolCenter = pManager->getWorldOrigin().toLocal( poolCenter );
        }
    }

    void InfectedComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        manager.acquireFrameSystem<InfectedSystem>();
        SpatialLayerUtil::syncEntry( *this, kInfectedLayer, 0.0f, _spatialEntry );
    }

    void InfectedComponent::onPostLoad()
    {
        Component::onPostLoad();
        SpatialLayerUtil::syncEntry( *this, kInfectedLayer, 0.0f, _spatialEntry ); // 씬 컴포넌트가 뒤에 붙는 프리팹은 등록 때 자리가 없다
    }

    void InfectedComponent::onUnregister( GameObjectManager& manager )
    {
        SpatialLayerUtil::removeEntry( manager, _spatialEntry );
        manager.releaseFrameSystem<InfectedSystem>();
        Component::onUnregister( manager );
    }

    void InfectedComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameTime = context.getDeltaTime().count();
    }

    bool InfectedComponent::isFacing( const float3& watcher, const float3& watcherForward, const float3& target, Radians halfAngle )
    {
        const float3  toTarget{ target._x - watcher._x, 0.0f, target._z - watcher._z };
        const float3  forward{ watcherForward._x, 0.0f, watcherForward._z };
        const float32 lengths = toTarget.getLength() * forward.getLength();
        if ( lengths <= MathUtil::kLooseEpsilon )
            return false;
        const float32 dot = toTarget._x * forward._x + toTarget._z * forward._z;
        return dot >= MathUtil::cos( halfAngle.radians() ) * lengths;
    }

    void InfectedComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        showState();
    }

    void InfectedComponent::showState()
    {
        MeshComponent::setVisibleOnObject( getOwner(), isDead() == false );
        if ( NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>() )
            pAgent->setActive( isDead() == false );
    }

    void InfectedComponent::damage( GameObjectManager& manager, float32 amount, float32 legAmount )
    {
        if ( isDead() )
            return;
        const bool bWasCrawling = isCrawling();
        _damageTaken            = MathUtil::min( _maxHealth, _damageTaken + amount );
        _legDamageTaken         = MathUtil::min( _legHealth, _legDamageTaken + legAmount );
        if ( bWasCrawling == false && isCrawling() )
            severRegion( _legRegion );
        if ( isDead() == false )
            return;
        severRegion( _deathRegion );
        showState();
        const SceneComponent* pScene    = getOwner().getPrimarySceneComponent();
        const bool            bHasBlast = _blastRadius > 0.0f && _blastAction.empty() == false;
        if ( pScene == nullptr || bHasBlast == false )
            return;
        InfectedComponentInternal::applyInRadius( manager, pScene->getWorldPosition(), _blastRadius, _blastAction );
    }

    void InfectedComponent::severRegion( const hashed_string& region )
    {
        if ( region.empty() )
            return;
        SkeletalDismembermentComponent* pBody = getOwner().getComponent<SkeletalDismembermentComponent>();
        if ( pBody == nullptr )
        {
            SW_LOG_ERROR_ID( "Threat.NoDismemberment", "'%#': region '%#' needs a SkeletalDismembermentComponent on the same object", getOwnerName().c_str(), region.c_str() );
            return;
        }
        // false 는 연령 설정 · 이미 잘림 · 몸 메시 전이다. 없는 영역은 절단 컴포넌트가 알린다.
        (void)pBody->severRegion( region, float3{ 0.0f, InfectedComponentInternal::kSeverImpulse, 0.0f } );
    }

    void InfectedComponent::stepOnTrap( GameObjectManager& manager, const float3& from, const float3& to )
    {
        for ( TrapComponent* pTrap : manager.getComponentRegistry().getAll<TrapComponent>() )
        {
            const SceneComponent* pScene = pTrap->getOwner().getPrimarySceneComponent();
            if ( pScene == nullptr || pTrap->isArmed() == false )
                continue;
            const float4x4 world = pScene->getWorldMatrix();
            // 들어서는 걸음만 밟은 것이다 — 안에 서 있는 동안 횟수를 다 쓰지 않는다.
            const bool bEntered = pTrap->isTouching( world, to ) && pTrap->isTouching( world, from ) == false; // 거의 모든 함정이 앞 판정에서 빠진다
            if ( bEntered && pTrap->trigger() )
                damage( manager, pTrap->getDamage(), pTrap->getLegDamage() );
        }
    }

    void InfectedComponent::update( GameObjectManager& manager )
    {
        if ( getOwner().getPrimarySceneComponent() == nullptr || _frameTime <= 0.0f )
            return;
        updatePool( manager );
        if ( advance( manager ) )
            return;
        NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>();
        if ( pAgent != nullptr && pAgent->hasDestination() )
            pAgent->stop();
    }

    bool InfectedComponent::advance( GameObjectManager& manager )
    {
        SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( isDead() || updateTurn() == false )
            return false;
        if ( BodyPartAimComponent::isAnyAiming( manager ) )
            return false; // 겨누는 동안은 멈춘다(움직이지도 물지도 않고, 대기 시간도 흐르지 않는다)
        const float3 eye     = pScene->getWorldPosition();
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
        _cooldownLeft        = MathUtil::max( 0.0f, _cooldownLeft - _frameTime );
        if ( updateClimb( *pScene ) )
            return false;

        _perception.setSettings( _senses );
        _perception.sense( manager, _team, eye, forward, nullptr, _frameTime );
        GameObject* pVictim = pickGoal( manager, eye );

        const bool bLit     = _freezeLight > 0.0f && LightExposure::computeExposure( manager, eye, true, getOwner().getObjectID() ) >= _freezeLight;
        const bool bWatched = _bFreezeWhenWatched == SW_TRUE && isWatched( manager, eye );
        _bFrozen            = bLit || bWatched ? SW_TRUE : SW_FALSE;
        if ( _bFrozen == SW_TRUE )
            return false;

        if ( pVictim != nullptr )
        {
            if ( _cooldownLeft <= 0.0f )
                bite( *pVictim );
            return false;
        }
        if ( trySpit( manager, *pScene, eye ) )
            return false;
        float3 goal = _goal;
        if ( _bHasGoal == SW_FALSE )
        {
            const optional<float3> light = findLight( manager, eye ); // 기억하지 않는다 — 끄면 그 자리에 선다
            if ( light.has_value() == false )
                return false;
            goal = *light;
        }
        const float3  toGoal{ goal._x - eye._x, 0.0f, goal._z - eye._z };
        const float32 distance = toGoal.getLength();
        // 돌아갈 줄 아는 몸은 벽 너머의 자리에 닿은 것으로 치지 않는다.
        const bool bBehindWall = getOwner().getComponent<NavMeshAgentComponent>() != nullptr &&
                                 ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, goal, getOwner().getObjectID(), 0 ) == false;
        if ( distance <= _attackRange && bBehindWall == false )
        {
            _bHasGoal = SW_FALSE; // 소리 난 자리에 와 봤으니 다음 자극을 기다린다
            return false;
        }
        if ( _moveSpeed <= 0.0f )
            return false;
        float32 speed = _moveSpeed;
        if ( isCrawling() )
            speed *= _crawlSpeedRatio;
        else if ( distance <= _chargeRange )
            speed *= _chargeSpeedScale;
        const float3 step = updateStep( eye, goal, speed );
        if ( step.getLength() <= MathUtil::kLooseEpsilon )
            return true; // 길을 찾는 중이거나 갈 수 없는 자리다
        const float3 next = applySpacing( manager, eye + step );
        pScene->setLocalRotation( float3{ 0.0f, OrientationUtil::computeYaw( step ), 0.0f } );
        // shortcut: 바리케이드는 내비메시의 장애물이 아니다 — 무리는 길을 막은 것을 돌아가지 않고 부순다. 돌아갈 길이 있을 때 고르게 하려면 영역 비용으로 넣는다.
        if ( attackBarrier( manager, eye, next ) )
            return true;
        pScene->setWorldPosition( next );
        stepOnTrap( manager, eye, next );
        return true;
    }

    float3 InfectedComponent::updateStep( const float3& eye, const float3& goal, float32 speed )
    {
        NavMeshAgentComponent* pAgent = getOwner().getComponent<NavMeshAgentComponent>();
        if ( pAgent == nullptr )
        {
            const float3 toGoal{ goal._x - eye._x, 0.0f, goal._z - eye._z };
            return toGoal.clampedToLength( speed * _frameTime );
        }
        if ( pAgent->getDriveMode() != NavAgentDriveMode::SteerOnly )
        {
            SW_LOG_ERROR_ONCE_ID( "Threat.AgentDrivesItself", "'%#': the navmesh agent of a threat must be SteerOnly - it does not move", getOwnerName().c_str() );
            return float3{};
        }
        if ( pAgent->getMaxSpeed() != speed )
            pAgent->setMaxSpeed( speed );
        const bool bSameGoal = pAgent->hasDestination() && float3::getHorizontalDistance( pAgent->getDestination(), goal ) <= InfectedComponentInternal::kGoalSlack;
        if ( bSameGoal == false )
        {
            pAgent->setDestination( goal ); // 걷던 중이면 새 길이 나올 때까지 지금 속도로 잇는다
        }
        else if ( pAgent->getMoveStatus() != NavMoveStatus::Moving )
        {
            _bHasGoal = SW_FALSE; // 갈 수 있는 데까지 갔다 — 아직 느끼면 다음 걸음이 다시 정한다
            return float3{};
        }
        const float3 velocity = pAgent->getVelocity();
        return float3{ velocity._x, 0.0f, velocity._z } * _frameTime;
    }

    GameObject* InfectedComponent::pickSmell( GameObjectManager& manager, const float3& eye )
    {
        if ( _smellNeed.empty() || _smellRange <= 0.0f )
            return nullptr;
        GameObject* pNearest = nullptr;
        float32     nearest  = _smellRange;
        for ( NeedsComponent* pNeeds : manager.getComponentRegistry().getAll<NeedsComponent>() )
        {
            const SceneComponent* pScene = pNeeds->getOwner().getPrimarySceneComponent();
            if ( pScene == nullptr )
                continue;
            // 거리를 먼저 본다 — 먼 몸마다 수치와 컴포넌트를 찾지 않는다.
            const float3  position = pScene->getWorldPosition();
            const float32 distance = float3::getHorizontalDistance( eye, position );
            const bool    bNoSmell = distance > nearest || pNeeds->getRatio( _smellNeed ) >= 1.0f;
            if ( bNoSmell || InfectedComponentInternal::isCaught( pNeeds->getOwner() ) )
                continue;
            const InfectedComponent* pOther = pNeeds->getOwner().getComponent<InfectedComponent>();
            if ( pOther != nullptr && pOther->isDormant() == false )
                continue; // 이미 감염체인 몸의 피 냄새는 좇지 않는다
            pNearest  = &pNeeds->getOwner();
            nearest   = distance;
            _goal     = position;
            _bHasGoal = SW_TRUE;
        }
        const bool bReachable = pNearest != nullptr && nearest <= _attackRange &&
                                ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, _goal, getOwner().getObjectID(), pNearest->getObjectID() );
        return bReachable ? pNearest : nullptr;
    }

    GameObject* InfectedComponent::pickGoal( GameObjectManager& manager, const float3& eye )
    {
        const AIPerceivedTarget* pBest   = nullptr;
        float32                  nearest = 0.0f;
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            const bool bSeen = target._bSeen != SW_FALSE;
            if ( bSeen == false && target._bHeard == SW_FALSE )
                continue;
            const GameObject* pCandidate = manager.resolveGameObject( GameObjectHandle::fromValue( target._id ) );
            if ( pCandidate != nullptr && InfectedComponentInternal::isCaught( *pCandidate ) )
                continue;
            const float32 distance = float3::getHorizontalDistance( eye, target._lastKnownPosition );
            // 본 것이 들은 것보다 앞서고, 같은 종류면 가까운 것
            const bool bBestSeen = pBest != nullptr && pBest->_bSeen != SW_FALSE;
            const bool bBetter   = pBest == nullptr || ( bSeen && bBestSeen == false ) || ( bSeen == bBestSeen && distance < nearest );
            if ( bBetter )
            {
                pBest   = &target;
                nearest = distance;
            }
        }
        if ( pBest == nullptr )
            return pickSmell( manager, eye );
        _goal     = pBest->_lastKnownPosition;
        _bHasGoal = SW_TRUE;
        if ( pBest->_bSeen == SW_FALSE || nearest > _attackRange )
            return nullptr;
        GameObject* pObject = manager.resolveGameObject( GameObjectHandle::fromValue( pBest->_id ) );
        const bool  bClear  = pObject != nullptr &&
                              ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, _goal, getOwner().getObjectID(), pObject->getObjectID() );
        return bClear ? pObject : nullptr;
    }

    void InfectedComponent::collectNear( const GameObjectManager& manager, const float3& center, float32 radius, vector<Component*>& outListKey )
    {
        SpatialLayerUtil::collectNear( manager, kInfectedLayer, center, radius, outListKey );
    }

    float3 InfectedComponent::applySpacing( const GameObjectManager& manager, const float3& next )
    {
        float3 pushed = next;
        if ( _spacing <= 0.0f )
            return pushed;
        // 밀린 자리에서 다음 상대를 재므로 처음 자리에서 `_spacing` 밖이던 몸도 밀린 뒤에는 닿을 수 있다 — 두 배로 고른다.
        collectNear( manager, next, _spacing * 2.0f, _listNearScratch );
        for ( const Component* pKey : _listNearScratch )
        {
            const InfectedComponent* pOther = static_cast<const InfectedComponent*>( pKey );
            const bool               bSkip  = pOther == this || pOther->isDead() || pOther->isPendingDestroy();
            const SceneComponent*    pScene = bSkip ? nullptr : pOther->getOwner().getPrimarySceneComponent();
            if ( pScene == nullptr )
                continue;
            const float3  away{ pushed._x - pScene->getWorldPosition()._x, 0.0f, pushed._z - pScene->getWorldPosition()._z };
            const float32 distance = away.getLength();
            if ( distance < _spacing && distance > MathUtil::kLooseEpsilon )
                pushed += away * ( ( _spacing - distance ) * 0.5f / distance ); // 상대도 제 몫만큼 물러선다
        }
        return pushed;
    }

    bool InfectedComponent::updateTurn()
    {
        if ( _turnNeed.empty() )
            return true;
        if ( _bTurned == SW_FALSE )
        {
            const NeedsComponent* pNeeds = getOwner().getComponent<NeedsComponent>();
            if ( pNeeds == nullptr || pNeeds->getRatio( _turnNeed ) > 0.0f )
                return false;
            _bTurned = SW_TRUE;
        }
        // 팀은 저장 상태가 아니라 되살린 뒤에도 다시 옮긴다(같으면 아무 일도 없다).
        if ( AIStimulusSourceComponent* pStimulus = getOwner().getComponent<AIStimulusSourceComponent>() )
            pStimulus->setTeam( _team );
        return true;
    }

    optional<float3> InfectedComponent::findLight( const GameObjectManager& manager, const float3& eye ) const
    {
        if ( _lightRange <= 0.0f )
            return nullopt;
        using Candidate = InfectedComponentInternal::LampCandidate;
        small_vector<Candidate, InfectedComponentInternal::kInlineLampCount> listLamp;
        const auto                                                           consider = [&]( const LightComponent& light, float32 radius )
        {
            const bool bLit = light.isPendingDestroy() == false && light.isActiveInHierarchy() && light.getIntensity() > 0.0f && radius > 0.0f;
            if ( bLit == false )
                return;
            const float3  position = light.getLightPosition();
            const float32 distance = float3::getHorizontalDistance( eye, position );
            if ( distance <= _lightRange )
                listLamp.push_back( Candidate{ position, light.getOwner().getObjectID(), distance, static_cast<int32>( listLamp.size() ) } );
        };
        const ComponentRegistry& registry = manager.getComponentRegistry();
        for ( const LightComponent* pLight : registry.getAll<LightComponent>( LightComponent::getRegistryIndex( LightType::Point ) ) )
        {
            consider( *pLight, static_cast<const PointLightComponent*>( pLight )->getRadius() );
        }
        for ( const LightComponent* pLight : registry.getAll<LightComponent>( LightComponent::getRegistryIndex( LightType::Spot ) ) )
        {
            consider( *pLight, static_cast<const SpotLightComponent*>( pLight )->getRadius() );
        }
        // 가까운 것부터 쏘아 처음 보이는 것이 답이다 — 광선은 가린 등의 수에 하나를 더한 만큼만 든다.
        VectorUtil::sort( listLamp, InfectedComponentInternal::LampOrder{} );
        for ( const Candidate& lamp : listLamp )
        {
            if ( ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, lamp._position, getOwner().getObjectID(), lamp._objectID ) )
                return lamp._position;
        }
        return nullopt;
    }

    bool InfectedComponent::isWatched( const GameObjectManager& manager, const float3& eye ) const
    {
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            const GameObject*     pObject = manager.resolveGameObject( GameObjectHandle::fromValue( target._id ) );
            const SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                continue;
            const float3 position = pScene->getWorldPosition();
            const float3 forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
            const bool   bFacing  = isFacing( position, forward, eye, _watchHalfAngle );
            if ( bFacing && ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( position, eye, pObject->getObjectID(), getOwner().getObjectID() ) )
                return true;
        }
        return false;
    }

    bool InfectedComponent::attackBarrier( GameObjectManager& manager, const float3& position, const float3& next )
    {
        for ( BarricadeComponent* pBarrier : manager.getComponentRegistry().getAll<BarricadeComponent>() )
        {
            const SceneComponent* pScene = pBarrier->getOwner().getPrimarySceneComponent();
            if ( pScene == nullptr || pBarrier->isStanding() == false )
                continue;
            const float3  center = pScene->getWorldPosition();
            const float32 before = float3::getHorizontalDistance( position, center );
            const float32 after  = float3::getHorizontalDistance( next, center );
            if ( after > pBarrier->getRadius() || after >= before ) // 멀어지는 걸음은 막지 않는다
                continue;
            if ( _climbReach > 0.0f && isCrawling() == false )
            {
                const bool bCanPile = _bOnPile == SW_FALSE && _pileStep > 0.0f;
                if ( bCanPile && pBarrier->allowsClimb( _climbReach ) == false )
                {
                    pBarrier->addPile( _pileStep );
                    _bOnPile = SW_TRUE;
                }
                if ( pBarrier->allowsClimb( _climbReach ) )
                {
                    const float3  step{ next._x - position._x, 0.0f, next._z - position._z };
                    const float32 length = step.getLength();
                    const float32 past   = pBarrier->getRadius() + InfectedComponentInternal::kLandingMargin;
                    _climbTo             = float3{ center._x, position._y, center._z } + step * ( past / length );
                    _climbLeft           = _climbDuration.toSecondsFloat32();
                    if ( SceneComponent* pBody = getOwner().getPrimarySceneComponent() )
                        pBody->setWorldPosition( float3{ position._x, position._y + pBarrier->getHeight(), position._z } );
                    return true;
                }
            }
            if ( _cooldownLeft <= 0.0f )
            {
                pBarrier->damage( _barrierDamage );
                _cooldownLeft = _attackCooldownDuration.toSecondsFloat32();
                ++_attackCount;
            }
            return true;
        }
        return false;
    }

    bool InfectedComponent::updateClimb( SceneComponent& scene )
    {
        if ( _climbLeft <= 0.0f )
            return false;
        _climbLeft = MathUtil::max( 0.0f, _climbLeft - _frameTime );
        if ( _climbLeft <= 0.0f )
        {
            scene.setWorldPosition( _climbTo );
            _bOnPile = SW_FALSE; // 다음 벽에서 다시 디딤대가 된다
        }
        return true;
    }

    bool InfectedComponent::trySpit( GameObjectManager& manager, SceneComponent& scene, const float3& eye )
    {
        if ( _spitRange <= 0.0f )
            return false;
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            const float3 toTarget{ target._lastKnownPosition._x - eye._x, 0.0f, target._lastKnownPosition._z - eye._z };
            if ( target._bSeen == SW_FALSE || toTarget.getLength() > _spitRange )
                continue;
            const GameObject* pObject = manager.resolveGameObject( GameObjectHandle::fromValue( target._id ) );
            const bool        bClear  = pObject != nullptr && InfectedComponentInternal::isCaught( *pObject ) == false &&
                                        ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, target._lastKnownPosition, getOwner().getObjectID(), pObject->getObjectID() );
            if ( bClear == false )
                continue;
            scene.setLocalRotation( float3{ 0.0f, OrientationUtil::computeYaw( toTarget ), 0.0f } );
            if ( _cooldownLeft <= 0.0f )
            {
                _poolCenter    = target._lastKnownPosition;
                _poolLeft      = _poolDuration.toSecondsFloat32();
                _poolPulseLeft = 0.0f;
                _cooldownLeft  = _attackCooldownDuration.toSecondsFloat32();
                ++_attackCount;
            }
            return true;
        }
        return false;
    }

    void InfectedComponent::updatePool( GameObjectManager& manager )
    {
        if ( _poolLeft <= 0.0f )
            return;
        if ( _poolPulseLeft <= 0.0f )
        {
            _poolPulseLeft += InfectedComponentInternal::kPoolPulsePeriod;
            if ( _poolAction.empty() == false )
                InfectedComponentInternal::applyInRadius( manager, _poolCenter, _poolRadius, _poolAction );
            if ( _poolEffect.empty() == false )
            {
                (void)manager.getSubsystem<VFXEffectPoolSubsystem>().play( hashed_string( _poolEffect.path().c_str() ), _poolCenter,
                                                                           InfectedComponentInternal::kPoolEffectCount ); // 전용 서버는 틀지 않는다
            }
        }
        _poolPulseLeft -= _frameTime;
        _poolLeft = MathUtil::max( 0.0f, _poolLeft - _frameTime );
    }

    void InfectedComponent::bite( GameObject& victim )
    {
        CheckpointRetryComponent* pRetry = _bSendsBack == SW_TRUE ? victim.getComponent<CheckpointRetryComponent>() : nullptr;
        if ( pRetry != nullptr && pRetry->isDying() )
            return; // 이미 잡힌 몸이다
        PowerArmorComponent* pArmor = victim.getComponent<PowerArmorComponent>();
        if ( pArmor != nullptr && pArmor->absorbBite() )
        {
            _cooldownLeft = _attackCooldownDuration.toSecondsFloat32(); // 강화복이 받았다
            ++_attackCount;
            return;
        }
        NeedsComponent* pNeeds = victim.getComponent<NeedsComponent>();
        if ( pNeeds != nullptr && _biteAction.empty() == false )
            (void)pNeeds->applyAction( _biteAction ); // 실패는 컴포넌트가 알린다
        if ( pRetry != nullptr )
        {
            pRetry->retry();
            _perception.clearAll();
            _bHasGoal = SW_FALSE;
            resetAfterCatch();
        }
        _cooldownLeft = _attackCooldownDuration.toSecondsFloat32();
        ++_attackCount;
    }

    void InfectedComponent::resetAfterCatch()
    {
        SceneComponent*                pScene   = getOwner().getPrimarySceneComponent();
        const GameObjectManager* const pManager = findManager();
        const bool                     bPlaced  = pScene != nullptr && pManager != nullptr;
        if ( _bResetsOnCatch == SW_FALSE || bPlaced == false )
            return;
        // 추격은 처음 자리에서 다시 시작한다 — 재시도 지점 옆에 남으면 되살아나자마자 잡힌다.
        pScene->teleportTo( pManager->getWorldOrigin().toLocal( _resetPosition ), TeleportType::ResetPhysics );
    }
} // namespace sw
