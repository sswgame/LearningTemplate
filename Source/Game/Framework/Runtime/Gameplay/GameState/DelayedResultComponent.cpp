#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/GameState/DelayedResultComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    DelayedResultComponent::DelayedResultComponent( GameObject& owner )
        : Component{ owner }
        , _calls{}
    {
    }

    ResultStep DelayedResultComponent::decide( int32 trigger, int32 state, int32 day )
    {
        if ( state == 0 )
            return trigger != 0 ? ResultStep::Schedule : ResultStep::Wait;
        // 잡은 날은 day + 1 로 적는다(0 일에도 플래그가 선다). 음수는 이미 전달한 것이다.
        return state > 0 && day >= state - 1 ? ResultStep::Deliver : ResultStep::Wait;
    }

    void DelayedResultComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _calls.clear();
        _calls.resize( _results.size() );
        StringBuilder<constant::buffer::kMax256> sourceName;
        sourceName.appendFormat( "delayed result '%#'", getOwner().getName().c_str() );
        for ( size_t index = 0; index < _results.size(); ++index )
        {
            PlayerConditions::compileCalls( _results[index]._actions, sourceName.view(), _calls[index] );
        }
    }

    void DelayedResultComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( getOwner().getManager() );
        if ( pWorld == nullptr )
            return;
        const GameFlags& flags = pWorld->getFlags();
        for ( const DelayedResultEntry& entry : _results )
        {
            if ( decide( flags.getFlag( entry._trigger ), flags.getFlag( entry._state ), pWorld->getClock().getDay() ) == ResultStep::Wait )
                continue;
            context.deferPostTickOnComponent( *this, []( DelayedResultComponent& self, GameObjectManager& manager )
            { self.advanceResults( manager ); } );
            return;
        }
    }

    void DelayedResultComponent::advanceResults( const GameObjectManager& manager )
    {
        GameStateComponent* const pWorld = GameStateComponent::findOpen( &manager );
        if ( pWorld == nullptr || _calls.size() != _results.size() )
            return;
        GameFlags&  flags = pWorld->getFlags();
        const int32 day   = pWorld->getClock().getDay();
        for ( size_t index = 0; index < _results.size(); ++index )
        {
            const DelayedResultEntry& entry = _results[index];
            const ResultStep          step  = decide( flags.getFlag( entry._trigger ), flags.getFlag( entry._state ), day );
            if ( step == ResultStep::Schedule )
            {
                flags.setFlag( entry._state, day + entry._delayDays + 1 );
            }
            else if ( step == ResultStep::Deliver )
            {
                flags.setFlag( entry._state, kDeliveredState ); // 동작이 선택 플래그를 고쳐도 두 번 부르지 않는다
                PlayerConditions::invokeForPlayer( getOwner(), &manager, _calls[index] );
            }
        }
    }
} // namespace sw
