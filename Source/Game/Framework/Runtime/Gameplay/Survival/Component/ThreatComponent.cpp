#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/ThreatComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/BarricadeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/RetryPointComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    /**
     * @brief 씬의 위협을 게임 스레드에서 한 번 도는 프레임 시스템입니다(감각 · 남의 욕구 · 바리케이드를 만진다).
     * @details 수백 마리가 저마다 틱 뒤 일을 넣지 않게 한곳에서 돈다. 걸음 시간은 지난 틱이 재 둔 값이다.
     */
    class ThreatSystem final : public ComponentFrameSystem<ThreatSystem, ThreatComponent, &ThreatComponent::update>
    {
    public:
        static constexpr const utf8* kFrameSystemKey = "ThreatSystem";
    };
} // namespace sw

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<ThreatComponent> s_threatStateRegistration{ "ThreatComponent" };

        struct ThreatComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "THRT" };
        };
    } // namespace

    ThreatComponent::ThreatComponent( GameObject& owner )
        : Component{ owner }
        , _perception{}
    {
    }

    void ThreatComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        float3 goal = pManager->getWorldOrigin().toAbsolute( _goal );
        io.header( ThreatComponentInternal::kStateFormat );
        io.value( goal );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            _goal = pManager->getWorldOrigin().toLocal( goal );
    }

    void ThreatComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)ThreatSystem::getOrCreate( manager );
    }

    void ThreatComponent::onUnregister( GameObjectManager& manager )
    {
        ThreatSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void ThreatComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _frameTime = context.getDeltaTime().count();
    }

    bool ThreatComponent::isFacing( const float3& watcher, const float3& watcherForward, const float3& target, Radians halfAngle )
    {
        const float3  toTarget{ target._x - watcher._x, 0.0f, target._z - watcher._z };
        const float3  forward{ watcherForward._x, 0.0f, watcherForward._z };
        const float32 lengths = toTarget.getLength() * forward.getLength();
        if ( lengths <= MathUtil::kLooseEpsilon )
            return false;
        const float32 dot = toTarget._x * forward._x + toTarget._z * forward._z;
        return dot >= MathUtil::cos( halfAngle.radians() ) * lengths;
    }

    void ThreatComponent::update( GameObjectManager& manager )
    {
        SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr || _frameTime <= 0.0f )
            return;
        const float3 eye     = pScene->getWorldPosition();
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
        _cooldownLeft        = MathUtil::max( 0.0f, _cooldownLeft - _frameTime );

        _perception.setSettings( _senses );
        _perception.sense( manager, _team, eye, forward, nullptr, _frameTime );
        GameObject* pVictim = pickGoal( manager, eye );

        const bool bLit     = _freezeLight > 0.0f && LightExposure::computeExposure( manager, eye, true, getOwner().getObjectID() ) >= _freezeLight;
        const bool bWatched = _bFreezeWhenWatched == SW_TRUE && isWatched( manager, eye );
        _bFrozen            = bLit || bWatched ? SW_TRUE : SW_FALSE;
        if ( _bFrozen == SW_TRUE || _bHasGoal == SW_FALSE )
            return;

        if ( pVictim != nullptr )
        {
            if ( _cooldownLeft <= 0.0f )
                bite( *pVictim );
            return;
        }
        const float3  toGoal{ _goal._x - eye._x, 0.0f, _goal._z - eye._z };
        const float32 distance = toGoal.getLength();
        if ( distance <= _attackRange )
        {
            _bHasGoal = SW_FALSE; // 소리 난 자리에 와 봤으니 다음 자극을 기다린다
            return;
        }
        if ( _moveSpeed <= 0.0f )
            return;
        // shortcut: 직선으로 간다. 벽을 돌아가야 하는 무대가 생기면 NavAgent 로 옮긴다.
        const float3 next = eye + toGoal * ( MathUtil::min( distance, _moveSpeed * _frameTime ) / distance );
        pScene->setLocalRotation( float3{ 0.0f, MathUtil::atan2( toGoal._x, toGoal._z ), 0.0f } );
        if ( attackBarrier( manager, eye, next ) == false )
            pScene->setWorldPosition( next );
    }

    GameObject* ThreatComponent::pickGoal( GameObjectManager& manager, const float3& eye )
    {
        const AIPerceivedTarget* pBest   = nullptr;
        float32                  nearest = 0.0f;
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            const bool bSeen = target._bSeen != SW_FALSE;
            if ( bSeen == false && target._bHeard == SW_FALSE )
                continue;
            const float32 distance = float3{ target._lastKnownPosition._x - eye._x, 0.0f, target._lastKnownPosition._z - eye._z }.getLength();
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
            return nullptr;
        _goal     = pBest->_lastKnownPosition;
        _bHasGoal = SW_TRUE;
        if ( pBest->_bSeen == SW_FALSE || nearest > _attackRange )
            return nullptr;
        GameObject* pObject = manager.resolveGameObject( GameObjectHandle::fromValue( pBest->_id ) );
        const bool  bClear  = pObject != nullptr &&
                            ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( eye, _goal, getOwner().getObjectID(), pObject->getObjectID() );
        return bClear ? pObject : nullptr;
    }

    bool ThreatComponent::isWatched( const GameObjectManager& manager, const float3& eye ) const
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

    bool ThreatComponent::attackBarrier( GameObjectManager& manager, const float3& position, const float3& next )
    {
        for ( BarricadeComponent* pBarrier : manager.getComponentRegistry().getAll<BarricadeComponent>() )
        {
            const SceneComponent* pScene = pBarrier->getOwner().getPrimarySceneComponent();
            if ( pScene == nullptr || pBarrier->isStanding() == false )
                continue;
            const float3  center = pScene->getWorldPosition();
            const float32 before = float3{ center._x - position._x, 0.0f, center._z - position._z }.getLength();
            const float32 after  = float3{ center._x - next._x, 0.0f, center._z - next._z }.getLength();
            if ( after > pBarrier->getRadius() || after >= before ) // 멀어지는 걸음은 막지 않는다
                continue;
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

    void ThreatComponent::bite( GameObject& victim )
    {
        NeedsComponent* pNeeds = victim.getComponent<NeedsComponent>();
        if ( pNeeds != nullptr && _biteAction.empty() == false )
            (void)pNeeds->applyAction( _biteAction ); // 실패는 컴포넌트가 알린다
        RetryPointComponent* pRetry = _bSendsBack == SW_TRUE ? victim.getComponent<RetryPointComponent>() : nullptr;
        if ( pRetry != nullptr )
        {
            pRetry->retry();
            _perception.clearAll();
            _bHasGoal = SW_FALSE;
        }
        _cooldownLeft = _attackCooldownDuration.toSecondsFloat32();
        ++_attackCount;
    }
} // namespace sw
