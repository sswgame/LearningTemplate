#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Ability/AbilityTask.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Runtime/Gameplay/Ability/Ability.h"
#include "GameFramework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

namespace sw
{
    AbilityTask::AbilityTask()
        : _pAbility{ nullptr }
        , _bFinished{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void AbilityTask::onActivate()
    {
    }

    void AbilityTask::onTick( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        (void)deltaTime;
    }

    void AbilityTask::onDestroy( bool bAbilityEnded )
    {
        (void)bAbilityEnded;
    }

    void AbilityTask::serializeState( StateIO& io )
    {
        (void)io;
    }

    void AbilityTask::endTask()
    {
        finish( false );
    }

    void AbilityTask::finish( bool bAbilityEnded )
    {
        if ( _bFinished == SW_TRUE )
            return;
        _bFinished = SW_TRUE;
        onDestroy( bAbilityEnded );
    }

    AbilityTaskWaitDelay::AbilityTaskWaitDelay( Duration delay, const Delegate<void()>& onFinished )
        : _onFinished{ onFinished }
        , _delay{ delay }
    {
    }

    void AbilityTaskWaitDelay::onActivate()
    {
        // 0 이하의 지연은 다음 틱이 아니라 지금 끝낸다. "바로" 를 뜻하는 호출이 한 프레임 늦어지지 않게 하기 위해서다.
        if ( _delay.isActive() == false )
            onTick( GameSeconds{} );
    }

    void AbilityTaskWaitDelay::onTick( GameSeconds frameTime )
    {
        if ( isFinished() )
            return;
        _delay.update( frameTime );
        if ( _delay.isActive() )
            return;

        // 끝났다고 먼저 기록한 뒤에 콜백을 부른다. 콜백이 어빌리티를 끝내서 작업이 정리되어도 이 작업이 다시 불리지 않는다.
        const Delegate<void()> callback = _onFinished;
        endTask();
        if ( callback.isBound() )
            callback();
    }

    void AbilityTaskWaitDelay::serializeState( StateIO& io )
    {
        io.value( _delay );
    }

    AbilityTaskWaitEvent::AbilityTaskWaitEvent( TagID eventTag, const Delegate<void( const AbilityEventData& )>& onEvent, bool bOnlyTriggerOnce )
        : _onEvent{ onEvent }
        , _eventTag{ eventTag }
        , _subscription{}
        , _receivedCount{ 0 }
        , _bOnlyTriggerOnce{ static_cast<uint8>( bOnlyTriggerOnce ? SW_TRUE : SW_FALSE ) }
        , _reserved{ 0 }
    {
    }

    void AbilityTaskWaitEvent::onActivate()
    {
        Ability*                pAbility       = getAbility();
        AbilitySystemComponent* pAbilitySystem = pAbility != nullptr ? pAbility->getAbilitySystem() : nullptr;
        if ( pAbilitySystem == nullptr )
        {
            endTask();
            return;
        }
        _subscription = pAbilitySystem->registerGameplayEvent(
            _eventTag, SW_DELEGATE_METHOD( AbilitySystemComponent::AbilityEventDelegate, &AbilityTaskWaitEvent::handleEvent, this ) );
    }

    void AbilityTaskWaitEvent::onDestroy( bool bAbilityEnded )
    {
        (void)bAbilityEnded;
        _subscription.reset();
    }

    void AbilityTaskWaitEvent::serializeState( StateIO& io )
    {
        io.value( _receivedCount );
    }

    void AbilityTaskWaitEvent::handleEvent( const AbilityEventData& payload )
    {
        if ( isFinished() )
            return;
        ++_receivedCount;

        const Delegate<void( const AbilityEventData& )> callback = _onEvent;
        if ( _bOnlyTriggerOnce == SW_TRUE )
            endTask();
        if ( callback.isBound() )
            callback( payload );
    }
} // namespace sw
