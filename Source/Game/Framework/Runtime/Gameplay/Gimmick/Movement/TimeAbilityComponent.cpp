#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TimeAbilityComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    TimeAbilityComponent::TimeAbilityComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TimeAbilityComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 트랜스폼 · 강체는 자기 틱의 다른 컴포넌트도 쓰므로 틱 뒤 게임 스레드에서 읽고 쓴다.
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( TimeAbilityComponent& ability, GameObjectManager& )
        {
            const float32 seconds   = ability._pendingSeconds;
            ability._pendingSeconds = 0.0f;
            ability.advance( seconds );
        } );
    }

    bool TimeAbilityComponent::freeze( float32 seconds )
    {
        return begin( TimeAbilityMode::Frozen, seconds );
    }

    bool TimeAbilityComponent::strike( const float3& impulse )
    {
        if ( _mode != TimeAbilityMode::Frozen )
            return false;
        _charge.add( impulse, _maxStoredImpulse );
        return true;
    }

    bool TimeAbilityComponent::recall( float32 seconds )
    {
        return _history.isEmpty() == false && begin( TimeAbilityMode::Rewinding, seconds );
    }

    bool TimeAbilityComponent::begin( TimeAbilityMode mode, float32 seconds )
    {
        RigidBodyComponent* pBody    = getOwner().getComponent<RigidBodyComponent>();
        const bool          bCanHold = _mode == TimeAbilityMode::Idle && seconds > 0.0f && pBody != nullptr && pBody->getBodyType() == PhysicsBodyType::Dynamic;
        if ( bCanHold == false )
            return false;
        _savedBodyType     = pBody->getBodyType();
        _mode              = mode;
        _remainingDuration = Duration::fromSeconds( seconds );
        pBody->setBodyType( PhysicsBodyType::Kinematic );
        pBody->setLinearVelocity( float3{} ); // 키네마틱도 속도가 있으면 흐른다
        pBody->setAngularVelocity( float3{} );
        return true;
    }

    void TimeAbilityComponent::advance( float32 seconds )
    {
        RigidBodyComponent* pBody = getOwner().getComponent<RigidBodyComponent>();
        if ( pBody == nullptr || seconds <= 0.0f )
            return;
        const Duration step = Duration::fromSeconds( seconds );
        _history.setCapacity( _historyDuration );
        if ( _mode == TimeAbilityMode::Idle )
        {
            if ( pBody->getBodyType() == PhysicsBodyType::Dynamic )
                _history.record( pBody->getWorldPosition(), pBody->getLocalRotation(), step );
            return;
        }
        _remainingDuration -= step;
        if ( _mode == TimeAbilityMode::Rewinding )
        {
            TransformHistory::Sample sample{};
            if ( _history.rewind( step, sample ) )
            {
                pBody->setWorldPosition( sample._position );
                pBody->setLocalRotation( sample._rotation );
            }
            else
            {
                _remainingDuration = Duration::zero();
            }
        }
        if ( _remainingDuration <= Duration::zero() )
            finish( *pBody );
    }

    void TimeAbilityComponent::finish( RigidBodyComponent& body )
    {
        body.setBodyType( _savedBodyType );
        body.setLinearVelocity( float3{} );
        if ( _mode == TimeAbilityMode::Frozen )
            body.addImpulse( _charge.take() ); // 같은 물리 프레임에서 종류 → 속도 → 충격 순으로 든다(`RigidBodyMotion::beginFrame`)
        _mode              = TimeAbilityMode::Idle;
        _remainingDuration = Duration::zero();
    }
} // namespace sw
